#include "stdafx.h"
#include "MainWindow.h"
#include "RevPad.h"
#include "DPIAware.h"
#include "Theme.h"
#include "Review/ImageDiff.h"
#include "Review/Scanner.h"
#include <gdiplus.h>
#include <shlwapi.h>

namespace
{
using Image = Gdiplus::Image;
using Comparison = Review::ImageComparison<Image>;

Review::Preview<Image> decodeImage(std::string_view data)
{
    if (data.empty()) return {};
    auto stream = std::shared_ptr<IStream>(
        SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()), static_cast<UINT>(data.size())),
        [](IStream* s) { if (s) s->Release(); });
    if (!stream) return {};
    // GDI+ can read the stream again when drawing the image.
    std::shared_ptr<Image> image(Image::FromStream(stream.get()), [stream](Image* p) { delete p; });
    if (!image || image->GetLastStatus() != Gdiplus::Ok || image->GetType() != Gdiplus::ImageTypeBitmap) return {};
    auto w = image->GetWidth(), h = image->GetHeight();
    if (!Review::previewSize(w, h)) return {{}, 0, 0, "Image too large to preview"};
    return {std::move(image), w, h};
}

struct ImageDialog
{
    std::wstring title;
    Comparison comparison;

    void paint(HWND dlg)
    {
        PAINTSTRUCT ps{};
        auto dc = BeginPaint(dlg, &ps);
        RECT client{};
        GetClientRect(dlg, &client);
        auto width = static_cast<int>(client.right), height = static_cast<int>(client.bottom);
        auto half = width / 2;
        const auto scale = [dlg](int n) { return CDPIAware::Instance().Scale(dlg, n); };
        const int gap = scale(14), row = scale(23), top = 2 * row + gap;
        const auto ratio = comparison.scale(half - 2 * gap, height - top - gap);
        bool dark = CTheme::Instance().IsDarkTheme();
        auto fill = [&](RECT bounds, COLORREF color) {
            SetDCBrushColor(dc, color);
            FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        };
        fill(client, dark ? RGB(32, 32, 32) : RGB(250, 250, 250));
        fill({half, 0, half + 1, height}, dark ? RGB(72, 72, 72) : RGB(215, 215, 215));
        auto font = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(dlg, WM_GETFONT, 0, 0)));
        SetBkMode(dc, TRANSPARENT);
        for (size_t i = 0; i < comparison.sides.size(); ++i)
        {
            const auto& side = comparison.sides[i];
            const int start = i ? half : 0;
            auto label = [&](const std::string& text, int y, bool dim) {
                RECT r{start + gap, y, start + half - gap, y + row};
                SetTextColor(dc, dark ? (dim ? RGB(177, 177, 177) : RGB(245, 245, 245)) :
                                        (dim ? RGB(91, 91, 91) : RGB(20, 20, 20)));
                DrawTextW(dc, Wide(text).c_str(), -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            };
            label(comparison.titles[i], gap / 2, false);
            if (!side.bitmap)
            {
                label(side.message, (height + top - row) / 2, true);
                continue;
            }
            label(side.details, gap / 2 + row, true);
            const int w = (std::max)(1, static_cast<int>(ratio * side.width));
            const int h = (std::max)(1, static_cast<int>(ratio * side.height));
            const int x = start + (half - w) / 2, y = top + (height - top - gap - h) / 2;
            Gdiplus::Graphics graphics(dc);
            Gdiplus::HatchBrush checks(Gdiplus::HatchStyleLargeCheckerBoard,
                dark ? Gdiplus::Color(68, 68, 68) : Gdiplus::Color(219, 219, 219),
                dark ? Gdiplus::Color(54, 54, 54) : Gdiplus::Color(239, 239, 239));
            graphics.FillRectangle(&checks, x, y, w, h);
            graphics.SetInterpolationMode(ratio > 1 ? Gdiplus::InterpolationModeNearestNeighbor :
                                                      Gdiplus::InterpolationModeHighQualityBicubic);
            graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            graphics.DrawImage(side.bitmap.get(), x, y, w, h);
        }
        SelectObject(dc, font);
        EndPaint(dlg, &ps);
    }

    static INT_PTR CALLBACK procedure(HWND dlg, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_INITDIALOG)
        {
            SetWindowLongPtrW(dlg, DWLP_USER, lParam);
            auto* self = reinterpret_cast<ImageDialog*>(lParam);
            SetWindowTextW(dlg, self->title.c_str());
            CTheme::Instance().SetThemeForDialog(dlg, CTheme::Instance().IsDarkTheme());
            SetTimer(dlg, 1, 25, nullptr);
            return TRUE;
        }
        auto* self = reinterpret_cast<ImageDialog*>(GetWindowLongPtrW(dlg, DWLP_USER));
        if (!self) return FALSE;
        if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(wParam) == IDCANCEL))
        {
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        if (message == WM_TIMER && wParam == 1)
        {
            if (self->comparison.ready())
            {
                KillTimer(dlg, 1);
                InvalidateRect(dlg, nullptr, FALSE);
            }
            return TRUE;
        }
        if (message == WM_ERASEBKGND) return TRUE;
        if (message == WM_SIZE) InvalidateRect(dlg, nullptr, FALSE);
        if (message == WM_PAINT) { self->paint(dlg); return TRUE; }
        return FALSE;
    }
};
}

bool CMainWindow::ShowImageDiff(const std::wstring& path)
{
    if (!Review::isImage(path) || !m_review.contains(path)) return false;
    try
    {
        ImageDialog view{std::filesystem::path(path).filename().wstring() + L" \u2014 Image comparison",
                         Comparison(m_review, path, decodeImage)};
        if (DialogBoxParamW(g_hInst, MAKEINTRESOURCEW(IDD_IMAGE_DIFF), *this, ImageDialog::procedure,
                            reinterpret_cast<LPARAM>(&view)) == -1)
            throw std::runtime_error("Cannot open the image comparison.");
    }
    catch (const std::exception& e)
    {
        MessageBoxW(*this, Wide(e.what()).c_str(), L"Image comparison", MB_OK | MB_ICONERROR);
    }
    return true;
}
