#pragma once
// Smooth text for the settings window. GDI smooths letters only sideways and
// with colored edges; DirectWrite smooths them in both directions, in gray.
// Line heights stay those of the GDI font, so both ways give the same layout.

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <string>

namespace clickshade::ui {

// Whether the user has font smoothing switched on in Windows.
bool FontSmoothingWanted() noexcept;

// Like DrawTextW with a transparent background. Supports DT_CENTER, DT_VCENTER,
// DT_SINGLELINE, DT_WORDBREAK and DT_END_ELLIPSIS; "&" is always an ordinary
// character. Falls back to GDI when DirectWrite is unavailable or smoothing is
// off. Called from the window's thread only.
void DrawLabel(HDC dc, const std::wstring& text, RECT rect, HFONT font, COLORREF color, UINT flags);

// Lets draw paint into memory and shows the finished rectangle in one step.
// Without it a control's background could appear a moment before its text.
template <typename Draw>
void DrawAtOnce(HDC dc, const RECT& rect, Draw draw) {
    const int width = rect.right - rect.left, height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) return;
    const HDC memory = CreateCompatibleDC(dc);
    const HBITMAP bitmap = memory ? CreateCompatibleBitmap(dc, width, height) : nullptr;
    if (!bitmap) {
        if (memory) DeleteDC(memory);
        draw(dc);
        return;
    }
    const HGDIOBJ original = SelectObject(memory, bitmap);
    SetViewportOrgEx(memory, -rect.left, -rect.top, nullptr);
    BitBlt(memory, rect.left, rect.top, width, height, dc, rect.left, rect.top, SRCCOPY);
    draw(memory);
    BitBlt(dc, rect.left, rect.top, width, height, memory, rect.left, rect.top, SRCCOPY);
    SelectObject(memory, original);
    DeleteObject(bitmap);
    DeleteDC(memory);
}

// Height in pixels of text wrapped to a width, for the same font.
int WrappedHeight(HDC dc, const std::wstring& text, int width, HFONT font);

// Call before deleting fonts that were used here.
void ForgetLabelFonts() noexcept;

} // namespace clickshade::ui
