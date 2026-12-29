#include "ui_text.h"

#include <dwrite_1.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <map>

namespace clickshade::ui {
namespace {
// Chosen so that the strokes are as strong as GDI draws them, on dark and on
// light backgrounds.
constexpr float kTextGamma = 1.4f;

template <typename T>
class ComPointer {
public:
    ComPointer() = default;
    ComPointer(ComPointer&& other) noexcept : value_(other.value_) { other.value_ = nullptr; }
    ComPointer(const ComPointer&) = delete;
    ComPointer& operator=(const ComPointer&) = delete;
    ~ComPointer() { Reset(); }
    void Reset() noexcept { if (value_) { value_->Release(); value_ = nullptr; } }
    T* Get() const noexcept { return value_; }
    T* Detach() noexcept { T* value = value_; value_ = nullptr; return value; }
    T** Put() noexcept { Reset(); return &value_; }
    T* operator->() const noexcept { return value_; }
    explicit operator bool() const noexcept { return value_ != nullptr; }

private:
    T* value_ = nullptr;
};

struct Face {
    ComPointer<IDWriteTextFormat> format; // Null: draw this font with GDI.
    ComPointer<IDWriteInlineObject> ellipsis;
};

// Hands the glyphs of a layout to the bitmap that DirectWrite provides for GDI.
// Lives on the stack for one drawing call, so it is not reference counted.
class GlyphPainter final : public IDWriteTextRenderer {
public:
    GlyphPainter(IDWriteBitmapRenderTarget* target, IDWriteRenderingParams* rendering, COLORREF color)
        : target_(target), rendering_(rendering), color_(color) {}
    virtual ~GlyphPainter() = default;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** object) override {
        if (id == __uuidof(IUnknown) || id == __uuidof(IDWritePixelSnapping) || id == __uuidof(IDWriteTextRenderer)) {
            *object = this;
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE IsPixelSnappingDisabled(void*, BOOL* disabled) override { *disabled = FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetCurrentTransform(void*, DWRITE_MATRIX* transform) override { *transform = {1, 0, 0, 1, 0, 0}; return S_OK; }
    HRESULT STDMETHODCALLTYPE GetPixelsPerDip(void*, FLOAT* pixels) override { *pixels = 1.f; return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawGlyphRun(void*, FLOAT x, FLOAT y, DWRITE_MEASURING_MODE mode, const DWRITE_GLYPH_RUN* run,
                                           const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override {
        return target_->DrawGlyphRun(x, y, mode, run, rendering_, color_, nullptr);
    }
    HRESULT STDMETHODCALLTYPE DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*, IUnknown*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE DrawInlineObject(void* context, FLOAT x, FLOAT y, IDWriteInlineObject* object, BOOL sideways,
                                               BOOL rightToLeft, IUnknown* effect) override {
        return object ? object->Draw(context, this, x, y, sideways, rightToLeft, effect) : S_OK; // The ellipsis.
    }

private:
    IDWriteBitmapRenderTarget* target_;
    IDWriteRenderingParams* rendering_;
    COLORREF color_;
};

class SmoothText {
public:
    Face* Find(HDC dc, HFONT font) {
        if (!Open()) return nullptr;
        const auto known = faces_.find(font);
        if (known != faces_.end()) return known->second.format ? &known->second : nullptr;
        Face& face = faces_[font];
        LOGFONTW description{};
        TEXTMETRICW metrics{};
        const HGDIOBJ previous = SelectObject(dc, font);
        const bool measured = GetTextMetricsW(dc, &metrics) != FALSE;
        SelectObject(dc, previous);
        if (!measured || !GetObjectW(font, sizeof(description), &description) || description.lfHeight >= 0) return nullptr;
        ComPointer<IDWriteFont> match;
        ComPointer<IDWriteFontFamily> family;
        ComPointer<IDWriteLocalizedStrings> names;
        wchar_t name[LF_FACESIZE * 2]{};
        if (FAILED(interop_->CreateFontFromLOGFONT(&description, match.Put())) || FAILED(match->GetFontFamily(family.Put())) ||
            FAILED(family->GetFamilyNames(names.Put())) || FAILED(names->GetString(0, name, static_cast<UINT32>(std::size(name)))) ||
            FAILED(write_->CreateTextFormat(name, nullptr, match->GetWeight(), match->GetStyle(), match->GetStretch(),
                                            static_cast<float>(-description.lfHeight), L"", face.format.Put()))) {
            face.format.Reset();
            return nullptr;
        }
        face.format->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, static_cast<float>(metrics.tmHeight),
                                    static_cast<float>(metrics.tmAscent));
        write_->CreateEllipsisTrimmingSign(face.format.Get(), face.ellipsis.Put());
        return &face;
    }

    bool Arrange(const Face& face, const std::wstring& text, int width, UINT flags, ComPointer<IDWriteTextLayout>& layout) {
        if (FAILED(write_->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), face.format.Get(),
                                            static_cast<float>(std::max(1, width)), 100000.f, layout.Put()))) return false;
        layout->SetWordWrapping((flags & DT_WORDBREAK) ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (flags & DT_CENTER) layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        if ((flags & DT_END_ELLIPSIS) && face.ellipsis) {
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            layout->SetTrimming(&trimming, face.ellipsis.Get());
        }
        return true;
    }

    // Draws on a copy of the background and puts the result back, so it works
    // the same for window and memory device contexts.
    bool Draw(HDC dc, IDWriteTextLayout* layout, const RECT& rect, int top, COLORREF color) {
        const int width = rect.right - rect.left, height = rect.bottom - rect.top;
        if (!Reserve(width, height)) return false;
        const HDC canvas = target_->GetMemoryDC();
        if (!BitBlt(canvas, 0, 0, width, height, dc, rect.left, rect.top, SRCCOPY)) return false;
        GdiFlush();
        GlyphPainter painter(target_.Get(), rendering_.Get(), color);
        return SUCCEEDED(layout->Draw(nullptr, &painter, 0.f, static_cast<float>(top))) &&
               BitBlt(dc, rect.left, rect.top, width, height, canvas, 0, 0, SRCCOPY);
    }

    void Forget() noexcept { faces_.clear(); }

private:
    // Loaded with the first label, so a ClickShade that stays in the tray
    // never loads the library.
    bool Open() {
        if (opened_) return ready_;
        opened_ = true;
        using Create = HRESULT(WINAPI*)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);
        Create create = nullptr;
        const HMODULE library = LoadLibraryExW(L"dwrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        const FARPROC address = library ? GetProcAddress(library, "DWriteCreateFactory") : nullptr;
        static_assert(sizeof(address) == sizeof(create), "Windows function pointer size");
        std::memcpy(&create, &address, sizeof(address));
        ready_ = create && SUCCEEDED(create(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(write_.Put()))) &&
                 SUCCEEDED(write_->GetGdiInterop(interop_.Put())) &&
                 SUCCEEDED(write_->CreateCustomRenderingParams(kTextGamma, 0.f, 0.f, DWRITE_PIXEL_GEOMETRY_FLAT,
                                                               DWRITE_RENDERING_MODE_CLEARTYPE_NATURAL_SYMMETRIC, rendering_.Put())) &&
                 Reserve(320, 64);
        return ready_;
    }

    bool Reserve(int width, int height) {
        if (target_ && width <= width_ && height <= height_) return true;
        const int nextWidth = std::max(width, width_), nextHeight = std::max(height, height_);
        ComPointer<IDWriteBitmapRenderTarget> target;
        ComPointer<IDWriteBitmapRenderTarget1> gray;
        if (FAILED(interop_->CreateBitmapRenderTarget(nullptr, static_cast<UINT32>(nextWidth), static_cast<UINT32>(nextHeight), target.Put())) ||
            FAILED(target->SetPixelsPerDip(1.f)) ||
            FAILED(target->QueryInterface(__uuidof(IDWriteBitmapRenderTarget1), reinterpret_cast<void**>(gray.Put()))) ||
            FAILED(gray->SetTextAntialiasMode(DWRITE_TEXT_ANTIALIAS_MODE_GRAYSCALE))) return false;
        *target_.Put() = target.Detach();
        width_ = nextWidth; height_ = nextHeight;
        return true;
    }

    bool opened_ = false, ready_ = false;
    ComPointer<IDWriteFactory> write_;
    ComPointer<IDWriteGdiInterop> interop_;
    ComPointer<IDWriteRenderingParams> rendering_;
    ComPointer<IDWriteBitmapRenderTarget> target_;
    std::map<HFONT, Face> faces_;
    int width_ = 0, height_ = 0;
};

SmoothText& Smooth() {
    static SmoothText instance;
    return instance;
}
} // namespace

bool FontSmoothingWanted() noexcept {
    BOOL wanted = TRUE;
    SystemParametersInfoW(SPI_GETFONTSMOOTHING, 0, &wanted, 0);
    return wanted != FALSE;
}

void DrawLabel(HDC dc, const std::wstring& text, RECT rect, HFONT font, COLORREF color, UINT flags) {
    if (text.empty() || rect.right <= rect.left || rect.bottom <= rect.top || !RectVisible(dc, &rect)) return;
    if (FontSmoothingWanted()) {
        auto& smooth = Smooth();
        ComPointer<IDWriteTextLayout> layout;
        const Face* face = smooth.Find(dc, font);
        if (face && smooth.Arrange(*face, text, rect.right - rect.left, flags, layout)) {
            DWRITE_TEXT_METRICS metrics{};
            int top = 0;
            if ((flags & DT_VCENTER) && (flags & DT_SINGLELINE) && SUCCEEDED(layout->GetMetrics(&metrics)))
                top = (rect.bottom - rect.top - static_cast<int>(std::lround(metrics.height))) / 2;
            if (smooth.Draw(dc, layout.Get(), rect, top, color)) return;
        }
    }
    const HGDIOBJ previous = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, flags | DT_NOPREFIX);
    SelectObject(dc, previous);
}

int WrappedHeight(HDC dc, const std::wstring& text, int width, HFONT font) {
    if (FontSmoothingWanted()) {
        auto& smooth = Smooth();
        ComPointer<IDWriteTextLayout> layout;
        DWRITE_TEXT_METRICS metrics{};
        const Face* face = smooth.Find(dc, font);
        if (face && smooth.Arrange(*face, text, width, DT_WORDBREAK, layout) && SUCCEEDED(layout->GetMetrics(&metrics)))
            return static_cast<int>(std::ceil(metrics.height));
    }
    const HGDIOBJ previous = SelectObject(dc, font);
    RECT rect{0, 0, width, 0};
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, previous);
    return rect.bottom;
}

void ForgetLabelFonts() noexcept { Smooth().Forget(); }

} // namespace clickshade::ui
