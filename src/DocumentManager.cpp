// Part of RevPad, derived from BowPad.
//
// Copyright (C) 2013-2018, 2020-2024 - Stefan Kueng
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// See <http://www.gnu.org/licenses/> for a copy of the full license text
//

#include "stdafx.h"
#include "RevPad.h"
#include "DocumentManager.h"
#include "SmartHandle.h"
#include "UnicodeUtils.h"
#include "TextEncoding.h"
#include "SysInfo.h"
#include "StringUtils.h"
#include "PathUtils.h"
#include "TempFile.h"
#include "AppUtils.h"
#include "OnOutOfScope.h"
#include "ILoader.h"
#include "ResString.h"
#include "compact_enc_det/compact_enc_det.h"
#include "util/encodings/encodings.pb.h"
#include "util/languages/languages.pb.h"

#include <stdexcept>
#include <Shobjidl.h>
#include <mlang.h>
#include <wrl/client.h>

namespace
{
struct ICaseComp
{
    bool operator()(const std::string& lhs, const std::string& rhs) const
    {
        return _stricmp(lhs.c_str(), rhs.c_str()) < 0;
    }
};
std::map<std::string, int, ICaseComp> encodings = {
    {"csISOLatin1 ", 28591},
    {"l1", 28591},
    {"latin3", 28593},
    {"csISOLatin3", 28593},
    {"iso-ir-109", 28593},
    {"l3", 28593},
    {"ISO-8859-13", 28603},
    {"ISO-8859-13", 28603},
    {"iso-celtic", 28604},
    {"latin8", 28604},
    {"ISO_8859-14", 28604},
    {"ISO-8859-14", 28604},
    {"18", 28604},
    {"iso-ir-199", 28604},
    {"Latin-9", 28605},
    {"ISO_8859-15", 28605},
    {"ISO-8859-15", 28605},
    {"IBM437", 437},
    {"cp437", 437},
    {"437", 437},
    {"csPC8CodePage437", 437},
    {"IBM720", 720},
    {"cp720", 720},
    {"oem720", 720},
    {"720", 720},
    {"IBM737", 737},
    {"cp737", 737},
    {"oem737", 737},
    {"737", 737},
    {"IBM775", 775},
    {"cp775", 775},
    {"oem775", 775},
    {"775", 775},
    {"IBM850", 850},
    {"cp850", 850},
    {"oem850", 850},
    {"850", 850},
    {"oem852", 852},
    {"852", 852},
    {"IBM855", 855},
    {"cp855", 855},
    {"oem855", 855},
    {"855", 855},
    {"csIBM855", 855},
    {"IBM857", 857},
    {"cp857", 857},
    {"oem857", 857},
    {"857", 857},
    {"IBM858", 858},
    {"cp858", 858},
    {"oem858", 858},
    {"858", 858},
    {"IBM860", 860},
    {"cp860", 860},
    {"oem860", 860},
    {"860", 860},
    {"IBM861", 861},
    {"cp861", 861},
    {"oem861", 861},
    {"861", 861},
    {"IBM862", 862},
    {"cp862", 862},
    {"oem862", 862},
    {"862", 862},
    {"IBM863", 863},
    {"cp863", 863},
    {"oem863", 863},
    {"863", 863},
    {"IBM865", 865},
    {"cp865", 865},
    {"oem865", 865},
    {"865", 865},
    {"oem866", 866},
    {"866", 866},
    {"IBM869", 869},
    {"cp869", 869},
    {"oem869", 869},
    {"869", 869},
    {"gb18030", 936},
    {"windows-949", 949},
    {"csEUCKR", 51949},
    {"tis-620", 874},
    {"x-mac-cyrillic", 10007},
    {"xmaccyrillic", 10007},
    {"koi8_u", 21866},
    {"koi8_r", 20866}};

CDocument g_emptyDoc;

class VectorLoader : public Scintilla::ILoader
{
public:
    VectorLoader(std::vector<char>& data)
        : m_data(data)
    {
    }
    virtual ~VectorLoader() = default;

    int SCI_METHOD AddData(const char* data, Sci_Position length) override
    {
        m_data.insert(m_data.end(), data, data + length);
        return static_cast<int>(m_data.size());
    }

    void* SCI_METHOD ConvertToDocument() override
    {
        return nullptr;
    }

    int SCI_METHOD Release() override
    {
        return 0;
    }

private:
    std::vector<char>& m_data;
};

EOLFormat SenseEOLFormat(const char* data, DWORD len)
{
    for (size_t i = 0; i < len; i++)
    {
        if (data[i] == '\r')
        {
            if (i + 1 < len && data[i + 1] == '\n')
                return EOLFormat::Win_Format;
            else
                return EOLFormat::Mac_Format;
        }
        if (data[i] == '\n')
            return EOLFormat::Unix_Format;
    }
    return EOLFormat::Unknown_Format;
}

void CheckForTabs(const char* data, DWORD len, TabSpace& tabSpace)
{
    if (tabSpace != TabSpace::Tabs)
    {
        for (DWORD i = 0; i < len; ++i)
        {
            if (data[i] == '\t')
            {
                tabSpace = TabSpace::Tabs;
                break;
            }
        }
    }
}

void AddText(Scintilla::ILoader& edit, const std::string& text, EOLFormat& eolFormat, TabSpace& tabSpace)
{
    const auto length = static_cast<DWORD>(text.size());
    if (eolFormat == EOLFormat::Unknown_Format)
        eolFormat = SenseEOLFormat(text.data(), length);
    if (tabSpace != TabSpace::Tabs)
        CheckForTabs(text.data(), length, tabSpace);
    edit.AddData(text.data(), length);
}

// Names the code page of text that is not UTF-8. Returns -1 if the detector has no usable answer.
int GuessCodepage(std::string_view bytes)
{
    if (CIniSettings::Instance().GetInt64(L"Defaults", L"useCED", 1) == 0)
        return -1;
    int  bytesConsumed = 0;
    bool isReliable    = false;
    auto enc           = CompactEncDet::DetectEncoding(bytes.data(), static_cast<int>(bytes.size()),
                                                       nullptr, nullptr, nullptr,
                                                       Encoding::UNKNOWN_ENCODING,
                                                       Language::UNKNOWN_LANGUAGE,
                                                       CompactEncDet::WEB_CORPUS,
                                                       true,
                                                       &bytesConsumed,
                                                       &isReliable);
    if (!isReliable && CIniSettings::Instance().GetInt64(L"Defaults", L"ignoreUnreliableEncDetection", 0) != 0)
        return -1;
    auto                                   charset = MimeEncodingName(enc);
    Microsoft::WRL::ComPtr<IMultiLanguage> ml;
    if (FAILED(CoCreateInstance(CLSID_CMultiLanguage, nullptr, CLSCTX_ALL, IID_IMultiLanguage, (void**)&ml)))
        return -1;
    MIMECSETINFO charsetInfo{};
    _bstr_t      wCs = CUnicodeUtils::StdGetUnicode(charset).c_str();
    if (SUCCEEDED(ml->GetCharsetInfo(wCs, &charsetInfo)))
        return charsetInfo.uiInternetEncoding;
    auto known = encodings.find(charset);
    return known != encodings.end() ? known->second : -1;
}

bool AskToElevatePrivilege(HWND hWnd, const std::wstring& path, PCWSTR sElevate, PCWSTR sDontElevate)
{
    // access to the file is denied, and we're not running with elevated privileges
    // offer to start BowPad with elevated privileges and open the file in that instance
    ResString         rTitle(g_hRes, IDS_ACCESS_ELEVATE);
    ResString         rQuestion(g_hRes, IDS_ACCESS_ASK_ELEVATE);
    std::wstring      sQuestion         = CStringUtils::Format(rQuestion, path.c_str());

    TASKDIALOGCONFIG  tdc               = {sizeof(TASKDIALOGCONFIG)};
    TASKDIALOG_BUTTON aCustomButtons[2] = {};
    aCustomButtons[0].nButtonID         = 101;
    aCustomButtons[0].pszButtonText     = sElevate;
    aCustomButtons[1].nButtonID         = 100;
    aCustomButtons[1].pszButtonText     = sDontElevate;
    tdc.pButtons                        = aCustomButtons;
    tdc.cButtons                        = _countof(aCustomButtons);
    tdc.nDefaultButton                  = 101;

    tdc.hwndParent                      = hWnd;
    tdc.hInstance                       = g_hRes;
    tdc.dwFlags                         = TDF_USE_COMMAND_LINKS | TDF_ENABLE_HYPERLINKS | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT | TDF_ALLOW_DIALOG_CANCELLATION;
    tdc.dwCommonButtons                 = TDCBF_CANCEL_BUTTON;

    tdc.pszWindowTitle                  = MAKEINTRESOURCE(IDS_APP_TITLE);
    tdc.pszMainIcon                     = TD_SHIELD_ICON;
    tdc.pszMainInstruction              = rTitle;
    tdc.pszContent                      = sQuestion.c_str();
    int     nClickedBtn                 = 0;
    HRESULT hr                          = TaskDialogIndirect(&tdc, &nClickedBtn, nullptr, nullptr);
    if (CAppUtils::FailedShowMessage(hr))
        return false;
    // We've used TDCBF_CANCEL_BUTTON so IDCANCEL can be returned,
    // map that to don't elevate.
    bool bElevate = (nClickedBtn == 101);
    return bElevate;
}

bool AskToElevatePrivilegeForOpening(HWND hWnd, const std::wstring& path)
{
    // access to the file is denied, and we're not running with elevated privileges
    // offer to start BowPad with elevated privileges and open the file in that instance
    ResString rElevate(g_hRes, IDS_ELEVATEOPEN);
    ResString rDontElevate(g_hRes, IDS_DONTELEVATEOPEN);
    return AskToElevatePrivilege(hWnd, path, rElevate, rDontElevate);
}

DWORD RunSelfElevated(HWND hWnd, const std::wstring& params, bool wait)
{
    std::wstring     modPath    = CPathUtils::GetModulePath();
    SHELLEXECUTEINFO shExecInfo = {sizeof(SHELLEXECUTEINFO)};

    shExecInfo.hwnd             = hWnd;
    shExecInfo.fMask            = SEE_MASK_NOCLOSEPROCESS;
    shExecInfo.lpVerb           = L"runas";
    shExecInfo.lpFile           = modPath.c_str();
    shExecInfo.lpParameters     = params.c_str();
    shExecInfo.nShow            = SW_NORMAL;
    OnOutOfScope(CloseHandle(shExecInfo.hProcess));
    if (!ShellExecuteEx(&shExecInfo))
        return ::GetLastError();

    if (wait && shExecInfo.hProcess)
        WaitForSingleObject(shExecInfo.hProcess, INFINITE);

    return 0;
}

void ShowFileLoadError(HWND hWnd, const std::wstring& fileName, LPCWSTR msg)
{
    ResString rTitle(g_hRes, IDS_APP_TITLE);
    ResString rLoadErr(g_hRes, IDS_FAILEDTOLOADFILE);
    MessageBox(hWnd, CStringUtils::Format(rLoadErr, fileName.c_str(), msg).c_str(), static_cast<LPCWSTR>(rTitle), MB_ICONERROR);
}

void ShowFileSaveError(HWND hWnd, const std::wstring& fileName, LPCWSTR msg)
{
    ResString rTitle(g_hRes, IDS_APP_TITLE);
    ResString rSaveErr(g_hRes, IDS_FAILEDTOSAVEFILE);
    MessageBox(hWnd, CStringUtils::Format(rSaveErr, fileName.c_str(), msg).c_str(), static_cast<LPCWSTR>(rTitle), MB_ICONERROR);
}

void SetEOLType(const CScintillaWnd& edit, const CDocument& doc)
{
    switch (doc.m_format)
    {
        case EOLFormat::Win_Format:
            edit.SetEOLType(Scintilla::EndOfLine::CrLf);
            break;
        case EOLFormat::Unix_Format:
            edit.SetEOLType(Scintilla::EndOfLine::Lf);
            break;
        case EOLFormat::Mac_Format:
            edit.SetEOLType(Scintilla::EndOfLine::Cr);
            break;
        default:
            break;
    }
}
} // namespace

CDocumentManager::CDocumentManager()
    : m_scratchScintilla(g_hRes)
    , m_data{}
{
    m_scratchScintilla.InitScratch(g_hRes);
}

CDocumentManager::~CDocumentManager()
{
}

bool CDocumentManager::HasDocumentID(DocID id) const
{
    // Allow searches of things with an invalid id, to simplify things for the caller.
    auto where = m_documents.find(id);
    if (where == m_documents.end())
        return false;

    // If we find something with an invalid id, something is very wrong.
    APPVERIFY(id.IsValid());

    return true;
}

const CDocument& CDocumentManager::GetDocumentFromID(DocID id) const
{
    auto pos = m_documents.find(id);
    if (pos == std::end(m_documents))
    {
        APPVERIFY(false);
        return g_emptyDoc;
    }
    return pos->second;
}

CDocument& CDocumentManager::GetModDocumentFromID(DocID id)
{
    auto pos = m_documents.find(id);
    if (pos == std::end(m_documents))
    {
        APPVERIFY(false);
        return g_emptyDoc;
    }
    return pos->second;
}

void CDocumentManager::AddDocumentAtEnd(const CDocument& doc, DocID id)
{
    // Catch attempts to id's that serve as null type values.
    APPVERIFY(id.IsValid());                              // Serious bug.
    APPVERIFY(m_documents.find(id) == m_documents.end()); // Should not already exist.
    m_documents[id] = doc;
}

CDocument CDocumentManager::LoadFile(HWND hWnd, const std::wstring& path, int encoding, bool createIfMissing)
{
    CDocument doc;
    doc.m_format    = EOLFormat::Unknown_Format;

    CAutoFile hFile = CreateFile(path.c_str(), GENERIC_READ, FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, createIfMissing ? CREATE_NEW : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!hFile.IsValid())
    {
        // Capture the access denied error, while it's valid.
        DWORD                 err = GetLastError();
        CFormatMessageWrapper errMsg(err);
        if ((err == ERROR_ACCESS_DENIED || err == ERROR_WRITE_PROTECT) && (!SysInfo::Instance().IsElevated()))
        {
            if (!PathIsDirectory(path.c_str()) && AskToElevatePrivilegeForOpening(hWnd, path))
            {
                // 1223 - operation canceled by user.
                std::wstring params = L"\"";
                params += path;
                params += L"\"";
                DWORD elevationError = RunSelfElevated(hWnd, params, false);
                // If we get no error attempting to running another instance elevated,
                // assume any further errors that might occur completing the operation
                // will be issued by that instance, so return now.
                if (elevationError == 0)
                    return doc;
                // If the user hasn't canceled explain why we
                // couldn't elevate. If they did cancel, they no that so no need
                // to tell them that!
                if (elevationError != ERROR_CANCELLED)
                {
                    CFormatMessageWrapper errMsgElev(elevationError);
                    ShowFileLoadError(hWnd, path, errMsgElev);
                }
                // Exhausted all operations to work around the problem,
                // fall through to inform that what the final outcome is
                // which is the original error thy got.
            }
            // else if canceled elevation via various means or got an error even asking.
            // just fall through and issue the error that failed.
        }
        ShowFileLoadError(hWnd, path, errMsg);
        return doc;
    }
    BY_HANDLE_FILE_INFORMATION fi;
    if (!GetFileInformationByHandle(hFile, &fi))
    {
        CFormatMessageWrapper errMsg; // Calls GetLastError itself.
        ShowFileLoadError(hWnd, path, errMsg);
        return doc;
    }
    doc.m_bIsReadonly                    = (fi.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM)) != 0;
    doc.m_lastWriteTime                  = fi.ftLastWriteTime;
    doc.m_path                           = path;
    unsigned __int64 fileSize            = static_cast<__int64>(fi.nFileSizeHigh) << 32 | fi.nFileSizeLow;
    // add more room for Scintilla (usually 1/6 more for editing)
    unsigned __int64 bufferSizeRequested = fileSize + min(1 << 20, fileSize / 6);

#ifdef _DEBUG
    ProfileTimer timer(L"LoadFile");
#endif

    // Setup our scratch scintilla control to load the data
    m_scratchScintilla.Scintilla().SetStatus(Scintilla::Status::Ok); // reset error status
    m_scratchScintilla.Scintilla().SetDocPointer(nullptr);
    bool ro = m_scratchScintilla.Scintilla().ReadOnly() != 0;
    if (ro)
        m_scratchScintilla.Scintilla().SetReadOnly(false); // we need write access
    m_scratchScintilla.Scintilla().SetUndoCollection(false);
    m_scratchScintilla.Scintilla().ClearAll();
    m_scratchScintilla.Scintilla().SetCodePage(CP_UTF8);
    Scintilla::DocumentOption docOptions = Scintilla::DocumentOption::TextLarge;
    if (bufferSizeRequested > INT_MAX)
        docOptions = docOptions | Scintilla::DocumentOption::StylesNone;
    Scintilla::ILoader* pdocLoad = static_cast<Scintilla::ILoader*>(m_scratchScintilla.Scintilla().CreateLoader(static_cast<uptr_t>(bufferSizeRequested), docOptions));
    if (pdocLoad == nullptr)
    {
        ShowFileLoadError(hWnd, path,
                          CLanguage::Instance().GetTranslatedString(ResString(g_hRes, IDS_ERR_FILETOOBIG)).c_str());
        return doc;
    }
    auto& edit                    = *pdocLoad;

    // Plain ASCII reads the same either way. The choice matters once other characters are typed.
    const bool           preferUtf8 = CIniSettings::Instance().GetInt64(L"Defaults", L"encodingutf8overansi", 1) != 0;
    TextEncoding::Reader reader     = encoding == -1 ? TextEncoding::Reader(preferUtf8 ? CP_UTF8 : static_cast<int>(GetACP()), GuessCodepage)
                                                     : TextEncoding::Reader(encoding);
    DWORD                lenFile    = 0;
    do
    {
        if (!ReadFile(hFile, m_data, ReadBlockSize, &lenFile, nullptr))
            lenFile = 0;
        AddText(edit, reader.Read({m_data, lenFile}, lenFile < ReadBlockSize), doc.m_format, doc.m_tabSpace);
    } while (lenFile == ReadBlockSize);
    doc.m_encoding = reader.Codepage();
    doc.m_bHasBOM  = reader.HasBom();

    if (doc.m_format == EOLFormat::Unknown_Format)
        doc.m_format = EOLFormat::Win_Format;

    auto loadedDoc = pdocLoad->ConvertToDocument();                                                      // loadedDoc has reference count 1
    m_scratchScintilla.Scintilla().SetDocPointer(static_cast<Scintilla::IDocumentEditable*>(loadedDoc)); // doc in scratch has reference count 2 (loadedDoc 1, added one)
    m_scratchScintilla.Scintilla().SetUndoCollection(true);
    m_scratchScintilla.Scintilla().EmptyUndoBuffer();
    m_scratchScintilla.Scintilla().SetSavePoint();
    m_scratchScintilla.EnableChangeHistory();
    SetEOLType(m_scratchScintilla, doc);
    if (ro || doc.m_bIsReadonly || doc.m_bIsWriteProtected)
        m_scratchScintilla.Scintilla().SetReadOnly(true);
    doc.m_document = m_scratchScintilla.Scintilla().DocPointer(); // doc.m_document has reference count of 2
    m_scratchScintilla.Scintilla().SetDocPointer(nullptr);        // now doc.m_document has reference count of 1, and the scratch does not hold any doc anymore

    doc.m_fileSize = fileSize;

    return doc;
}

static int SavingEncoding(const CDocument& doc)
{
    return doc.m_encodingSaving != -1 ? doc.m_encodingSaving : doc.m_encoding;
}

static bool AskToSaveAsUtf8(HWND hWnd, const CDocument& doc)
{
    ResString rTitle(g_hRes, IDS_APP_TITLE);
    CDocument target;
    target.m_encoding = SavingEncoding(doc);
    auto message      = L"This document contains characters that cannot be saved as " + target.GetEncodingString() +
                   L".\r\n\r\nSave it as UTF-8 instead?";
    return MessageBox(hWnd, message.c_str(), rTitle, MB_ICONWARNING | MB_OKCANCEL) == IDOK;
}

std::string_view CDocumentManager::GetText(const CDocument& doc) const
{
    // The view stays valid while the scratch editor holds the document.
    auto& scintilla = m_scratchScintilla.Scintilla();
    scintilla.SetDocPointer(doc.m_document);
    const auto length = static_cast<size_t>(scintilla.Length());
    return {static_cast<const char*>(scintilla.CharacterPointer()), length};
}

bool CDocumentManager::CanSaveEncoding(const CDocument& doc) const
{
    const bool result = TextEncoding::CanEncode(GetText(doc), SavingEncoding(doc));
    m_scratchScintilla.Scintilla().SetDocPointer(nullptr);
    return result;
}

bool CDocumentManager::SaveDoc(HWND hWnd, const std::wstring& path, const CDocument& doc) const
{
    if (path.empty())
        return false;
    CAutoFile hFile = CreateFile(path.c_str(), GENERIC_WRITE, FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!hFile.IsValid())
    {
        CFormatMessageWrapper errMsg;
        ShowFileSaveError(hWnd, path, errMsg);
        return false;
    }

    const bool bom    = doc.m_encodingSaving != -1 ? doc.m_bHasBOMSaving : doc.m_bHasBOM;
    DWORD      err    = ERROR_SUCCESS;
    const auto result = TextEncoding::Encode(GetText(doc), SavingEncoding(doc), bom, [&](std::string_view bytes) {
        DWORD written = 0;
        if (!WriteFile(hFile, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr))
            err = GetLastError();
        else if (written != bytes.size())
            err = ERROR_DISK_FULL;
        return err == ERROR_SUCCESS;
    });
    if (result == TextEncoding::Result::Ok)
        return true;
    // Callers check the encoding before they get here, so the file is not truncated for nothing.
    CFormatMessageWrapper errMsg(result == TextEncoding::Result::Unrepresentable ? ERROR_NO_UNICODE_TRANSLATION : err);
    ShowFileSaveError(hWnd, path, errMsg);
    return false;
}

bool CDocumentManager::SaveFile(HWND hWnd, CDocument& doc, bool& bTabMoved) const
{
    bTabMoved = false;
    if (doc.m_path.empty())
        return false;
    // Opening the file for writing empties it, so make sure that the text can be saved first.
    if (!CanSaveEncoding(doc))
    {
        if (!AskToSaveAsUtf8(hWnd, doc))
            return false;
        doc.m_encodingSaving = CP_UTF8;
        doc.m_bHasBOMSaving  = false;
    }
    DWORD     attributes = INVALID_FILE_ATTRIBUTES;
    DWORD     err        = 0;
    // when opening files, always 'share' as much as possible to reduce problems with virus scanners
    CAutoFile hFile      = CreateFile(doc.m_path.c_str(), GENERIC_WRITE, FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!hFile.IsValid())
        err = GetLastError();
    // If the file can't be created, check if the file attributes are the reason we can't open
    // the file for writing. If so, remove the offending ones, we'll re-apply them later.
    // If we can't get the attributes or they aren't the ones we thought were causing the
    // problem or we can't remove them; fall through and go with our original error.
    if (!hFile.IsValid() && err == ERROR_ACCESS_DENIED)
    {
        DWORD undesiredAttributes = FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM;
        attributes                = GetFileAttributes(doc.m_path.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & undesiredAttributes) != 0)
        {
            DWORD desiredAttributes = attributes & ~undesiredAttributes;
            if (SetFileAttributes(doc.m_path.c_str(), desiredAttributes))
            {
                hFile = CreateFile(doc.m_path.c_str(), GENERIC_WRITE, FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            }
        }
    }
    if (!hFile.IsValid())
    {
        CFormatMessageWrapper errMsg(err);
        if (((err == ERROR_ACCESS_DENIED) || (err == ERROR_WRITE_PROTECT)) && (!SysInfo::Instance().IsElevated()))
        {
            std::wstring tempPath = CTempFiles::Instance().GetTempFilePath(true);

            if (SaveDoc(hWnd, tempPath, doc))
            {
                std::wstring cmdline        = CStringUtils::Format(L"/elevate /savepath:\"%s\" /path:\"%s\"", doc.m_path.c_str(), tempPath.c_str());
                DWORD        elevationError = RunSelfElevated(hWnd, cmdline, true);
                // We don't know if saving worked or not.
                // So return false since this instance didn't do the saving.
                if (elevationError == 0)
                {
                    for (int i = 0; i < 20; ++i)
                    {
                        Sleep(100);
                        if (!PathFileExists(tempPath.c_str()))
                        {
                            bTabMoved = true;
                            return true;
                        }
                    }
                    return false; // Temp path "belongs" to other instance.
                }
                if (elevationError != ERROR_CANCELLED)
                {
                    // Can't elevate. Explain the error,
                    // don't refer to the temp path, that would be confusing.
                    CFormatMessageWrapper errMsgElev(elevationError);
                    ShowFileSaveError(hWnd, doc.m_path, errMsgElev);
                }
            }
        }
        ShowFileSaveError(hWnd, doc.m_path, errMsg);
        return false;
    }
    hFile.CloseHandle();
    const bool saved = SaveDoc(hWnd, doc.m_path, doc);
    if (saved)
    {
        m_scratchScintilla.Scintilla().SetSavePoint();
        m_scratchScintilla.EnableChangeHistory();
        if (doc.m_encodingSaving != -1)
        {
            doc.m_encoding       = doc.m_encodingSaving;
            doc.m_encodingSaving = -1;
            doc.m_bHasBOM        = doc.m_bHasBOMSaving;
            doc.m_bHasBOMSaving  = false;
        }
    }
    m_scratchScintilla.Scintilla().SetDocPointer(nullptr);
    if (attributes != INVALID_FILE_ATTRIBUTES)
    {
        // reset the file attributes after saving
        SetFileAttributes(doc.m_path.c_str(), attributes);
    }
    return saved;
}

bool CDocumentManager::SaveFile(HWND hWnd, CDocument& doc, const std::wstring& path) const
{
    if (CanSaveEncoding(doc))
        return SaveDoc(hWnd, path, doc);
    if (!AskToSaveAsUtf8(hWnd, doc))
        return false;
    // Only this copy changes encoding. The open document keeps its own.
    CDocument copy        = doc;
    copy.m_encodingSaving = CP_UTF8;
    copy.m_bHasBOMSaving  = false;
    return SaveDoc(hWnd, path, copy);
}

bool CDocumentManager::UpdateFileTime(CDocument& doc, bool bIncludeReadonly)
{
    if (doc.m_path.empty())
        return false;
    CAutoFile hFile = CreateFile(doc.m_path.c_str(), GENERIC_READ, FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!hFile.IsValid())
    {
        auto lastError = GetLastError();
        if ((lastError == ERROR_FILE_NOT_FOUND) || (lastError == ERROR_PATH_NOT_FOUND))
        {
            doc.m_lastWriteTime.dwLowDateTime  = 0;
            doc.m_lastWriteTime.dwHighDateTime = 0;
        }
        return false;
    }
    BY_HANDLE_FILE_INFORMATION fi;
    if (!GetFileInformationByHandle(hFile, &fi))
        return false;

    doc.m_lastWriteTime = fi.ftLastWriteTime;
    if (bIncludeReadonly)
        doc.m_bIsReadonly = (fi.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_SYSTEM)) != 0;
    return true;
}

DocModifiedState CDocumentManager::HasFileChanged(DocID id) const
{
    const auto& doc = GetDocumentFromID(id);
    if (doc.m_path.empty() || ((doc.m_lastWriteTime.dwLowDateTime == 0) && (doc.m_lastWriteTime.dwHighDateTime == 0)) || doc.m_bDoSaveAs)
        return DocModifiedState::Unmodified;

    // get the last write time of the base doc file
    CAutoFile hFile = CreateFile(doc.m_path.c_str(), GENERIC_READ, FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!hFile.IsValid())
    {
        auto lastError = GetLastError();
        if ((lastError == ERROR_FILE_NOT_FOUND) || (lastError == ERROR_PATH_NOT_FOUND))
            return DocModifiedState::Removed;
        return DocModifiedState::Unknown;
    }
    BY_HANDLE_FILE_INFORMATION fi;
    if (!GetFileInformationByHandle(hFile, &fi))
        return DocModifiedState::Unknown;

    if (CompareFileTime(&doc.m_lastWriteTime, &fi.ftLastWriteTime))
        return DocModifiedState::Modified;

    return DocModifiedState::Unmodified;
}

std::vector<char> CDocumentManager::ReadNewData(CDocument& doc)
{
    std::vector<char> outVec;
    if (doc.m_path.empty())
        return outVec;
    CAutoFile hFile = CreateFile(doc.m_path.c_str(), GENERIC_READ, FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!hFile.IsValid())
        return outVec;
    BY_HANDLE_FILE_INFORMATION fi;
    if (!GetFileInformationByHandle(hFile, &fi))
        return outVec;
    unsigned __int64 fileSize = static_cast<__int64>(fi.nFileSizeHigh) << 32 | fi.nFileSizeLow;
    if (doc.m_fileSize >= fileSize)
        return outVec;
    auto newDataLength = fileSize - doc.m_fileSize;
    outVec.reserve(newDataLength);

    LARGE_INTEGER li;
    li.QuadPart = doc.m_fileSize;
    if (!SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN))
        return outVec;

    TextEncoding::Reader reader(doc.m_encoding, TextEncoding::Reader::From::Middle);
    VectorLoader         edit(outVec);
    DWORD                lenData = 0;
    do
    {
        if (!ReadFile(hFile, m_data, ReadBlockSize, &lenData, nullptr))
            lenData = 0;
        AddText(edit, reader.Read({m_data, lenData}, lenData < ReadBlockSize), doc.m_format, doc.m_tabSpace);
    } while (lenData == ReadBlockSize);
    doc.m_fileSize = fileSize;
    return outVec;
}

DocID CDocumentManager::GetIdForPath(const std::wstring& path) const
{
    for (const auto& [docId, doc] : m_documents)
    {
        if (CPathUtils::PathCompare(doc.m_path, path) == 0)
            return docId;
    }
    return {};
}

void CDocumentManager::RegisterWaiter(DocID id, const std::wstring& name)
{
    if (!HasDocumentID(id) || !name.starts_with(L"BowPad_"))
        return;

    CAutoGeneralHandle mutex = OpenMutex(SYNCHRONIZE | MUTEX_MODIFY_STATE, FALSE, name.c_str());
    if (!mutex)
        return;
    // The launcher creates an unowned mutex. Never block the UI for a caller.
    const DWORD status = WaitForSingleObject(mutex, 0);
    if (status != WAIT_OBJECT_0 && status != WAIT_ABANDONED)
        return;
    m_waiters.emplace(id, Waiter(mutex.Detach()));
    CAutoGeneralHandle ready = OpenEvent(EVENT_MODIFY_STATE, FALSE, (name + L"_").c_str());
    if (ready)
        SetEvent(ready);
}

void CDocumentManager::RemoveDocument(DocID id)
{
    const auto& doc = GetDocumentFromID(id);
    m_scratchScintilla.Scintilla().ReleaseDocument(doc.m_document);
    m_documents.erase(id);
    m_waiters.erase(id);
}
