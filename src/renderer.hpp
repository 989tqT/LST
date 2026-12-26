#pragma once
#include "types.hpp"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <d2d1.h>
#include <dwrite.h>
#include <vector>

namespace lst {

class GlassRenderer {
public:
    GlassRenderer();
    ~GlassRenderer();

    bool Init(HWND hwnd, int width, int height);
    void Shutdown();
    bool Resize(int width, int height);

    bool Render(int win_x, int win_y, int win_w, int win_h,
                int screen_w, int screen_h,
                ID3D11ShaderResourceView* desktop_srv,
                const RenderOverlayState& state,
                int hover_ctrl_id,
                std::vector<ControlHitRect>& out_hits);

    ID3D11Device* Device() const { return dev_; }
    ID3D11DeviceContext* Context() const { return ctx_; }
    int Width() const { return width_; }
    int Height() const { return height_; }

private:
    bool init_shaders();
    bool init_d2d_target();
    void release_d2d_target();
    void draw_overlay_ui(int w, int h, const RenderOverlayState& state,
                         int hover_ctrl_id, std::vector<ControlHitRect>& hits);

    HWND hwnd_ = nullptr;
    int width_ = 0;
    int height_ = 0;

    ID3D11Device* dev_ = nullptr;
    ID3D11DeviceContext* ctx_ = nullptr;
    IDXGISwapChain1* sc_ = nullptr;
    IDCompositionDevice* dcomp_ = nullptr;
    IDCompositionTarget* dcomp_target_ = nullptr;
    IDCompositionVisual* dcomp_visual_ = nullptr;

    ID3D11VertexShader* vs_ = nullptr;
    ID3D11PixelShader* ps_ = nullptr;
    ID3D11SamplerState* samp_ = nullptr;
    ID3D11Buffer* cb_ = nullptr;

    ID2D1Factory* d2d_fac_ = nullptr;
    IDWriteFactory* dw_fac_ = nullptr;
    ID2D1RenderTarget* d2d_rt_ = nullptr;
    IDWriteTextFormat* fmt_body_ = nullptr;
    IDWriteTextFormat* fmt_ui_ = nullptr;
    IDWriteTextFormat* fmt_badge_ = nullptr;
    IDWriteTextFormat* fmt_orb_ = nullptr;
    ID2D1SolidColorBrush* brush_ = nullptr;
};

} // namespace lst
