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
#include "WindowsEncoding.h"
#include "SmartHandle.h"
#include "UnicodeUtils.h"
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

    if (!wait) return ERROR_SUCCESS;
    DWORD result = 0;
    if (!shExecInfo.hProcess || WaitForSingleObject(shExecInfo.hProcess, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(shExecInfo.hProcess, &result))
        return ERROR_PROCESS_ABORTED;
    return result;
}

void ShowFileLoadError(HWND hWnd, const std::wstring& fileName, LPCWSTR msg)
{
    ResString rTitle(g_hRes, IDS_APP_TITLE);
    if (!hWnd) return; // Background searches skip unreadable files without UI.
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

LoadSettings LoadSettings::Read()
{
    const auto& settings = CIniSettings::Instance();
    return {settings.GetInt64(L"Defaults", L"encodingutf8overansi", 1) != 0,
            settings.GetInt64(L"Defaults", L"useCED", 1) != 0,
            settings.GetInt64(L"Defaults", L"ignoreUnreliableEncDetection", 0) != 0,
            settings.GetInt64(L"View", L"changeHistory", 1) != 0};
}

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

CDocument CDocumentManager::LoadFile(HWND hWnd, const std::wstring& path, int encoding, bool createIfMissing,
                                     const LoadSettings& settings)
{
    CDocument doc;
    doc.m_format    = EOLFormat::Unknown_Format;

    CAutoFile hFile = CreateFile(path.c_str(), GENERIC_READ, FILE_SHARE_DELETE | FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, createIfMissing ? CREATE_NEW : OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (!hFile.IsValid())
    {
        // Capture the access denied error, while it's valid.
        DWORD                 err = GetLastError();
        CFormatMessageWrapper errMsg(err);
        if (hWnd && (err == ERROR_ACCESS_DENIED || err == ERROR_WRITE_PROTECT) && (!SysInfo::Instance().IsElevated()))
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
    OnOutOfScope(if (pdocLoad) pdocLoad->Release());
    const auto failLoad = [&](DWORD error) {
        CFormatMessageWrapper message(error);
        ShowFileLoadError(hWnd, path, message);
        return CDocument{};
    };
    WindowsFile::Revision revision;
    unsigned long long remaining = fileSize;
    std::string text;

    DWORD lenFile                 = 0;
    size_t carry = 0;
    bool  bFirst                  = true;
    bool encodingSet = encoding != -1;
    do
    {
        const DWORD requested = static_cast<DWORD>((std::min)(remaining, ReadBlockSize - static_cast<unsigned long long>(carry)));
        if (!ReadFile(hFile, m_data + carry, requested, &lenFile, nullptr))
            return failLoad(GetLastError());
        if (lenFile != requested) return failLoad(ERROR_READ_FAULT);
        if (!revision.append(m_data + carry, lenFile)) return failLoad(ERROR_INVALID_DATA);
        remaining -= lenFile;
        lenFile += static_cast<DWORD>(carry);

        if (!encodingSet)
        {
            bool inconclusive = false;
            int missing = 0;
            encoding = GetCodepageFromBuf(m_data, static_cast<int>(lenFile), doc.m_bHasBOM, inconclusive, missing);
            if (!bFirst)
            {
                // A byte-order mark is special only at offset zero.
                doc.m_bHasBOM = false;
                if (encoding != CP_ACP) encoding = CP_UTF8;
            }
            // Do not settle on an encoding until a block contains non-ASCII text.
            const bool ascii = inconclusive && std::all_of(m_data, m_data + lenFile,
                [](unsigned char ch) { return ch < 0x80; });
            encodingSet = !ascii;
            if (ascii)
                encoding = settings.preferUtf8 ? CP_UTF8 : static_cast<int>(GetACP());
            else if (inconclusive && ((remaining && missing) ||
                     MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, m_data, static_cast<int>(lenFile), nullptr, 0)))
                encoding = CP_UTF8; // Split character or a short final block after an ASCII prefix.
            else if (encoding == CP_ACP)
            {
                if (settings.detectEncoding)
                {
                    int  bytesConsumed = 0;
                    bool isReliable    = false;
                    auto enc           = CompactEncDet::DetectEncoding(m_data, lenFile,
                                                                       nullptr, nullptr, nullptr,
                                                                       Encoding::UNKNOWN_ENCODING,
                                                                       Language::UNKNOWN_LANGUAGE,
                                                                       CompactEncDet::WEB_CORPUS,
                                                                       true,
                                                                       &bytesConsumed,
                                                                       &isReliable);
                    auto charset       = MimeEncodingName(enc);
                    if (isReliable || !settings.ignoreUnreliable)
                    {
                        Microsoft::WRL::ComPtr<IMultiLanguage> ml;
                        if (SUCCEEDED(CoCreateInstance(CLSID_CMultiLanguage, nullptr,
                                                       CLSCTX_ALL,
                                                       IID_IMultiLanguage, (void**)&ml)))
                        {
                            MIMECSETINFO charsetInfo{};
                            _bstr_t      wCs = CUnicodeUtils::StdGetUnicode(charset).c_str();
                            if (SUCCEEDED(ml->GetCharsetInfo(wCs, &charsetInfo)))
                            {
                                encoding = charsetInfo.uiInternetEncoding;
                            }
                            else if (encodings.contains(charset))
                            {
                                encoding = encodings.at(charset);
                            }
                        }
                    }
                }
            }
            if (encoding == 20127) encoding = CP_UTF8;
        }
        doc.m_encoding = encoding;
        std::string_view bytes(m_data, lenFile);
        const auto mark = WindowsEncoding::Bom(encoding);
        if (bFirst && !mark.empty() && bytes.starts_with(mark))
        {
            doc.m_bHasBOM = true;
            bytes.remove_prefix(mark.size());
        }
        if (!WindowsEncoding::Decode(encodingSet ? encoding : CP_UTF8, bytes, remaining == 0, text, carry))
            return failLoad(ERROR_NO_UNICODE_TRANSLATION);
        if (doc.m_format == EOLFormat::Unknown_Format)
            doc.m_format = SenseEOLFormat(text.data(), static_cast<DWORD>(text.size()));
        if (doc.m_tabSpace != TabSpace::Tabs)
            CheckForTabs(text.data(), static_cast<DWORD>(text.size()), doc.m_tabSpace);
        if (!text.empty() && pdocLoad->AddData(text.data(), text.size()) != 0)
            return failLoad(ERROR_NOT_ENOUGH_MEMORY);
        if (carry) memmove(m_data, m_data + lenFile - carry, carry);
        bFirst = false;
    } while (remaining);

    if (!revision.finish(doc.m_diskDigest)) return failLoad(ERROR_INVALID_DATA);
    BY_HANDLE_FILE_INFORMATION finalInfo{};
    if (!GetFileInformationByHandle(hFile, &finalInfo) ||
        CompareFileTime(&fi.ftLastWriteTime, &finalInfo.ftLastWriteTime) ||
        fi.nFileSizeHigh != finalInfo.nFileSizeHigh || fi.nFileSizeLow != finalInfo.nFileSizeLow)
        return failLoad(ERROR_REVISION_MISMATCH);

    if (doc.m_format == EOLFormat::Unknown_Format)
        doc.m_format = EOLFormat::Win_Format;

    auto loadedDoc = pdocLoad->ConvertToDocument();                                                      // loadedDoc has reference count 1
    if (!loadedDoc) return failLoad(ERROR_NOT_ENOUGH_MEMORY);
    pdocLoad = nullptr;
    m_scratchScintilla.Scintilla().SetDocPointer(static_cast<Scintilla::IDocumentEditable*>(loadedDoc)); // doc in scratch has reference count 2 (loadedDoc 1, added one)
    m_scratchScintilla.Scintilla().SetUndoCollection(true);
    m_scratchScintilla.Scintilla().EmptyUndoBuffer();
    m_scratchScintilla.Scintilla().SetSavePoint();
    m_scratchScintilla.EnableChangeHistory(settings.changeHistory);
    SetEOLType(m_scratchScintilla, doc);
    if (ro || doc.m_bIsReadonly || doc.m_bIsWriteProtected)
        m_scratchScintilla.Scintilla().SetReadOnly(true);
    doc.m_document = m_scratchScintilla.Scintilla().DocPointer(); // doc.m_document has reference count of 2
    m_scratchScintilla.Scintilla().SetDocPointer(nullptr);        // now doc.m_document has reference count of 1, and the scratch does not hold any doc anymore

    doc.m_fileSize = fileSize;

    return doc;
}

DWORD CDocumentManager::WriteDocument(const std::wstring& path, const CDocument& doc, const FILETIME* expected,
                                      std::string_view contents, std::string* writtenDigest) const
{
    const bool convert = doc.m_encodingSaving != -1;
    return WindowsFile::Replace(path, [&](HANDLE output) {
        return WindowsEncoding::Encode(output, contents,
                                       convert ? doc.m_encodingSaving : doc.m_encoding,
                                       convert ? doc.m_bHasBOMSaving : doc.m_bHasBOM, WriteBlockSize);
    }, expected, expected ? std::string_view(doc.m_diskDigest) : std::string_view{}, writtenDigest);
}

bool CDocumentManager::SaveContents(HWND hWnd, CDocument& doc, std::string_view contents) const
{
    if (doc.m_path.empty()) return false;
    const auto stamp = doc.m_lastWriteTime;
    std::string writtenDigest;
    DWORD error = WriteDocument(doc.m_path, doc, &stamp, contents, &writtenDigest);
    if ((error == ERROR_ACCESS_DENIED || error == ERROR_WRITE_PROTECT) && !SysInfo::Instance().IsElevated())
    {
        const auto temp = CTempFiles::Instance().GetTempFilePath(true);
        OnOutOfScope(DeleteFileW(temp.c_str()));
        error = WriteDocument(temp, doc, nullptr, contents, &writtenDigest);
        if (!error)
        {
            auto command = CStringUtils::Format(L"/elevate /savepath:\"%s\" /path:\"%s\" /stamp:%lu-%lu",
                                                       doc.m_path.c_str(), temp.c_str(), stamp.dwHighDateTime, stamp.dwLowDateTime);
            if (!doc.m_diskDigest.empty()) command += L" /digest:" + std::wstring(doc.m_diskDigest.begin(), doc.m_diskDigest.end());
            error = RunSelfElevated(hWnd, command, true);
        }
    }
    if (error)
    {
        CFormatMessageWrapper message(error);
        ShowFileSaveError(hWnd, doc.m_path, message);
        return false;
    }
    doc.m_diskDigest = std::move(writtenDigest);
    if (doc.m_encodingSaving != -1)
    {
        doc.m_encoding = doc.m_encodingSaving;
        doc.m_encodingSaving = -1;
        doc.m_bHasBOM = doc.m_bHasBOMSaving;
        doc.m_bHasBOMSaving = false;
    }
    if (WindowsEncoding::RequiresBom(doc.m_encoding)) doc.m_bHasBOM = true;
    return true;
}

bool CDocumentManager::SaveFile(HWND hWnd, CDocument& doc, const std::wstring& path) const
{
    auto& sci = m_scratchScintilla.Scintilla();
    sci.SetDocPointer(doc.m_document);
    OnOutOfScope(sci.SetDocPointer(nullptr));
    const auto length = sci.Length();
    const auto* data = static_cast<const char*>(sci.CharacterPointer());
    if (!data || length < 0) return false;
    const DWORD error = WriteDocument(path, doc, nullptr, {data, static_cast<size_t>(length)});
    if (!error) return true;
    CFormatMessageWrapper message(error);
    ShowFileSaveError(hWnd, path, message);
    return false;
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
    doc.m_fileSize = (static_cast<unsigned long long>(fi.nFileSizeHigh) << 32) | fi.nFileSizeLow;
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
    constexpr auto maxTailRead = 8ULL * 1024 * 1024;
    newDataLength = (std::min)(newDataLength, maxTailRead);
    LARGE_INTEGER li;
    li.QuadPart = doc.m_fileSize;
    if (!SetFilePointerEx(hFile, li, nullptr, FILE_BEGIN)) return {};
    std::string text;
    size_t carry = 0;
    while (newDataLength)
    {
        const auto request = static_cast<DWORD>((std::min)(newDataLength, ReadBlockSize - static_cast<unsigned long long>(carry)));
        DWORD count = 0;
        if (!ReadFile(hFile, m_data + carry, request, &count, nullptr) || count != request)
            return {};
        newDataLength -= count;
        const size_t total = count + carry;
        if (!WindowsEncoding::Decode(doc.m_encoding, {m_data, total}, false, text, carry)) return {};
        outVec.insert(outVec.end(), text.begin(), text.end());
        if (carry) memmove(m_data, m_data + total - carry, carry);
    }
    fileSize = doc.m_fileSize + (std::min)(fileSize - doc.m_fileSize, maxTailRead) - carry;
    doc.m_lastWriteTime = fi.ftLastWriteTime;
    doc.m_diskDigest.clear(); // A partial tail no longer has the original full-file digest.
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
