#pragma once
#include "Theme.h"
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include <array>
#include <stdexcept>
#include <string_view>

namespace yeet::ui {
using Microsoft::WRL::ComPtr;
using Box = D2D1_RECT_F;

inline void check(HRESULT hr) {
    if (FAILED(hr))
        throw std::runtime_error("Yeet graphics unavailable");
}

template<class Target>
struct GraphicsBase {
    ComPtr<ID2D1Factory> factory;
    ComPtr<IDWriteFactory> write;
    ComPtr<Target> canvas;
    ComPtr<ID2D1SolidColorBrush> brush;
    std::array<ComPtr<IDWriteTextFormat>, 7> fonts;
    Palette p = light;

    GraphicsBase() {
        check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf()));
        check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                  reinterpret_cast<IUnknown**>(write.GetAddressOf())));
        for (int i = 0; i < int(fonts.size()); ++i) {
            auto& f = fonts[i];
            check(write->CreateTextFormat(
                i >= icon ? L"Segoe MDL2 Assets" : fontFamily, nullptr,
                i == medium || i == title ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fontSizes[i], L"en-us", f.GetAddressOf()));
            f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (i < icon) {
                ComPtr<IDWriteInlineObject> ellipsis;
                check(write->CreateEllipsisTrimmingSign(f.Get(), ellipsis.GetAddressOf()));
                DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
                f->SetTrimming(&trim, ellipsis.Get());
            }
        }
    }
    ID2D1Brush* ink(Color c, float alpha = 1) {
        brush->SetColor(D2D1::ColorF(c, alpha));
        return brush.Get();
    }
    void fill(Box b, Color c, float radius = 0, float alpha = 1) {
        if (radius)
            canvas->FillRoundedRectangle(D2D1::RoundedRect(b, radius, radius), ink(c, alpha));
        else
            canvas->FillRectangle(b, ink(c, alpha));
    }
    void dot(float x, float y, float r, Color c) { canvas->FillEllipse(D2D1::Ellipse({x, y}, r, r), ink(c)); }
    void label(Box b, std::wstring_view s, Color c, int style = regular,
               DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
        if (s.empty() || b.right <= b.left)
            return;
        auto& f = fonts[style];
        f->SetTextAlignment(align);
        canvas->DrawText(s.data(), UINT32(s.size()), f.Get(), b, ink(c), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    void center(Box b, std::wstring_view s, Color c, int style = regular) {
        label(b, s, c, style, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    void buttonBackground(Box b, bool primary, bool enabled, bool hot) {
        fill(b, !enabled ? p.field : primary ? (hot ? 0x005ec6 : 0x096edc) : hot ? p.hover : p.field, 7);
    }
    void buttonLabel(Box b, std::wstring_view text, bool primary, bool enabled) {
        center(b, text, !enabled ? p.muted : primary ? 0xffffff : p.ink, captionFont);
    }
};
} // namespace yeet::ui
