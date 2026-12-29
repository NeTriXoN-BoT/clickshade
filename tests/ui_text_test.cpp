// Headless checks of the settings window's text drawing, in memory only.
#include "ui_text.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
int passed = 0, failed = 0;
void Check(bool condition, const char* label) {
    std::printf("%s %s\n", condition ? "PASS" : "FAIL", label);
    condition ? ++passed : ++failed;
}
constexpr int kWidth = 400, kHeight = 120;
constexpr std::uint32_t kPaper = 0x001d2128;
struct Canvas {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = nullptr;
    HGDIOBJ original = nullptr;
    std::uint32_t* pixels = nullptr;
    Canvas() {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = kWidth; info.bmiHeader.biHeight = -kHeight;
        info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
        bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, reinterpret_cast<void**>(&pixels), nullptr, 0);
        original = SelectObject(dc, bitmap);
        Clear();
    }
    ~Canvas() { SelectObject(dc, original); DeleteObject(bitmap); DeleteDC(dc); }
    void Clear() { GdiFlush(); for (int n = 0; n < kWidth * kHeight; ++n) pixels[n] = kPaper; }
    // The box around everything that was drawn; empty when nothing was.
    RECT Ink() const {
        GdiFlush();
        RECT box{kWidth, kHeight, 0, 0};
        for (int y = 0; y < kHeight; ++y) for (int x = 0; x < kWidth; ++x)
            if ((pixels[y * kWidth + x] & 0xffffff) != kPaper) {
                box.left = std::min<LONG>(box.left, x); box.right = std::max<LONG>(box.right, x + 1);
                box.top = std::min<LONG>(box.top, y); box.bottom = std::max<LONG>(box.bottom, y + 1);
            }
        return box;
    }
    // Colored edges would shift red against blue.
    bool Gray() const {
        GdiFlush();
        for (int n = 0; n < kWidth * kHeight; ++n) {
            const int red = (pixels[n] >> 16) & 255, blue = pixels[n] & 255;
            if (std::abs((blue - red) - (0x28 - 0x1d)) > 12) return false;
        }
        return true;
    }
};
} // namespace

int wmain() {
    using namespace clickshade::ui;
    Canvas canvas;
    HFONT font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    TEXTMETRICW metrics{};
    const HGDIOBJ before = SelectObject(canvas.dc, font);
    GetTextMetricsW(canvas.dc, &metrics);
    SelectObject(canvas.dc, before);
    const COLORREF ink = RGB(234, 239, 247);
    const RECT box{50, 20, 250, 60};

    DrawLabel(canvas.dc, L"Highlight", box, font, ink, DT_LEFT | DT_SINGLELINE);
    const RECT left = canvas.Ink();
    Check(left.right > left.left && left.left >= box.left && left.right < box.right && left.top >= box.top && left.bottom <= box.top + metrics.tmHeight,
          "a label is drawn at the top left of its box, within the font's line height");
    Check(canvas.Gray(), "its edges have no colored fringes");
    canvas.Clear();
    DrawLabel(canvas.dc, L"Highlight", box, font, ink, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    const RECT centered = canvas.Ink();
    Check(std::abs((centered.left - box.left) - (box.right - centered.right)) <= 3 &&
          centered.top - left.top == (box.bottom - box.top - metrics.tmHeight) / 2, "a centered label sits in the middle both ways");
    canvas.Clear();
    const std::wstring sentence = L"A long sentence that needs several lines in a narrow column, because it goes on and on.";
    DrawLabel(canvas.dc, sentence, box, font, ink, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS);
    const RECT trimmed = canvas.Ink();
    Check(trimmed.right <= box.right && trimmed.right > box.right - 30 && trimmed.bottom <= box.top + metrics.tmHeight,
          "a label that is too long ends within its box, on one line");
    canvas.Clear();
    DrawLabel(canvas.dc, sentence, box, font, ink, DT_LEFT | DT_WORDBREAK);
    const RECT wrapped = canvas.Ink();
    Check(wrapped.right <= box.right && wrapped.bottom > box.top + metrics.tmHeight && wrapped.bottom <= box.bottom, "wrapped text stays inside its box");
    canvas.Clear();
    DrawLabel(canvas.dc, L"Save & close", box, font, ink, DT_LEFT | DT_SINGLELINE);
    const RECT ampersand = canvas.Ink();
    canvas.Clear();
    DrawLabel(canvas.dc, L"Save  close", box, font, ink, DT_LEFT | DT_SINGLELINE);
    Check(ampersand.right > canvas.Ink().right, "an ampersand is an ordinary character");
    canvas.Clear();
    DrawLabel(canvas.dc, L"", box, font, ink, DT_LEFT);
    DrawLabel(canvas.dc, L"x", RECT{20, 20, 20, 40}, font, ink, DT_LEFT);
    Check(canvas.Ink().right == 0, "empty text and empty boxes draw nothing");

    canvas.Clear();
    DrawAtOnce(canvas.dc, box, [&](HDC target) {
        Check(target != canvas.dc && canvas.Ink().right == 0, "a control is painted in memory first");
        DrawLabel(target, L"Quit", box, font, ink, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    });
    const RECT finished = canvas.Ink();
    canvas.Clear();
    DrawLabel(canvas.dc, L"Quit", box, font, ink, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    const RECT direct = canvas.Ink();
    Check(finished.right > 0 && EqualRect(&finished, &direct), "and then appears complete, in the same place");

    const int one = WrappedHeight(canvas.dc, L"One line", 300, font), several = WrappedHeight(canvas.dc, sentence, 200, font);
    Check(one == metrics.tmHeight && several >= 3 * one && several % one == 0, "wrapped heights are whole lines of the font's own height");
    Check(WrappedHeight(canvas.dc, sentence, 120, font) > several, "a narrower column needs more lines");
    ForgetLabelFonts();
    DeleteObject(font);
    font = CreateFontW(-30, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    Check(WrappedHeight(canvas.dc, L"One line", 300, font) > one, "a new font is measured afresh");
    LARGE_INTEGER start{}, end{}, frequency{};
    QueryPerformanceFrequency(&frequency); QueryPerformanceCounter(&start);
    for (int n = 0; n < 200; ++n) DrawLabel(canvas.dc, L"Show cursor highlight", box, font, ink, DT_LEFT | DT_SINGLELINE);
    QueryPerformanceCounter(&end);
    ForgetLabelFonts();
    DeleteObject(font);
    std::printf("RESULT %d passed, %d failed; %.3f ms per label.\n", passed, failed,
                static_cast<double>(end.QuadPart - start.QuadPart) * 1000.0 / static_cast<double>(frequency.QuadPart) / 200.0);
    return failed ? 1 : 0;
}
