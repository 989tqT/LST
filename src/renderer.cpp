#include "renderer.hpp"
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace lst {

static const char* kGlassVS = R"(
struct VSOut { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VSOut main(uint id : SV_VertexID) {
    VSOut o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.uv = uv;
    o.pos = float4(uv * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
    return o;
}
)";

// ios 26 inspired liquid glass shader with squircle sdf, bevel refraction, ca, dual specular meniscus
static const char* kGlassPS = R"(
Texture2D tex : register(t0);
SamplerState samp : register(s0);

cbuffer GlassParams : register(b0) {
    float2 res;
    float2 roiOrigin;
    float2 screenSize;
    float cornerR;
    float blurPx;
    float refractScale;
    float tintAlpha;
    float opacity;
    float animPhase;
    float2 dragVel;
    float analyzing;
    float darkBg;
    float hasTex;
    float isBubble;
    float pad0;
    float pad1;
};

// smooth superellipse-blended rounded box sdf (continuous squircle curvature)
float sdSquircle(float2 p, float2 b, float r) {
    float cr = min(r, min(b.x, b.y) - 0.5);
    float2 q = abs(p) - b + cr;
    float2 mq = max(q, 0.0);
    // p=2.7 approximates ios continuous corner without jaggedness
    float corner = pow(pow(mq.x, 2.7) + pow(mq.y, 2.7), 1.0 / 2.7);
    return min(max(q.x, q.y), 0.0) + corner - cr;
}

float2 squircleNormal(float2 p, float2 b, float r) {
    float e = 1.5;
    float dx = sdSquircle(p + float2(e, 0), b, r) - sdSquircle(p - float2(e, 0), b, r);
    float dy = sdSquircle(p + float2(0, e), b, r) - sdSquircle(p - float2(0, e), b, r);
    return normalize(float2(dx, dy) + 1e-5);
}

float4 main(float4 pos : SV_Position, float2 uv : TEXCOORD0) : SV_Target {
    float2 px = uv * res;
    float2 halfSize = res * 0.5;
    float2 p = px - halfSize;
    float pad = isBubble > 0.5 ? 2.5 : 3.0;
    float d = sdSquircle(p, halfSize - pad, cornerR);

    // crisp anti-aliased edge mask
    float alpha = saturate(1.0 - smoothstep(-0.85, 0.85, d));
    if (alpha <= 0.002) return float4(0, 0, 0, 0);

    float2 n = squircleNormal(p, halfSize - pad, cornerR);
    float bevelW = isBubble > 0.5 ? 18.0 : 26.0;
    float edgeT = saturate(1.0 + d / bevelW); // 0 interior -> 1 outer edge
    float lensCurve = pow(edgeT, 2.2);

    // analytical light bending at bevel; optical center stays flat for crisp text
    float refractPx = lensCurve * (isBubble > 0.5 ? 16.0 : 12.0) * refractScale;
    float caPx = lensCurve * 2.6 * refractScale;
    float2 baseUv = (roiOrigin + px) / max(screenSize, float2(1, 1));
    float2 invScr = 1.0 / max(screenSize, float2(1, 1));

    float3 col;
    if (hasTex > 0.5) {
        // 13-tap soft poisson-like disc kernel for clean frost with zero banding
        static const float2 offs[13] = {
            float2(0.0, 0.0),
            float2(0.55, 0.0), float2(-0.55, 0.0), float2(0.0, 0.55), float2(0.0, -0.55),
            float2(0.4, 0.4), float2(-0.4, 0.4), float2(0.4, -0.4), float2(-0.4, -0.4),
            float2(1.0, 0.25), float2(-1.0, -0.25), float2(-0.25, 1.0), float2(0.25, -1.0)
        };
        float2 uvR = baseUv - n * (refractPx + caPx) * invScr;
        float2 uvG = baseUv - n * refractPx * invScr;
        float2 uvB = baseUv - n * (refractPx - caPx) * invScr;
        float3 acc = float3(0, 0, 0);
        float blurScale = lerp(blurPx, blurPx * 0.45, edgeT * 0.5);
        [unroll]
        for (int i = 0; i < 13; ++i) {
            float2 o = offs[i] * blurScale * invScr;
            float w = (i == 0) ? 0.16 : 0.07;
            acc.r += tex.Sample(samp, clamp(uvR + o, 0.001, 0.999)).r * w;
            acc.g += tex.Sample(samp, clamp(uvG + o, 0.001, 0.999)).g * w;
            acc.b += tex.Sample(samp, clamp(uvB + o, 0.001, 0.999)).b * w;
        }
        col = acc;
    } else {
        col = darkBg > 0.5 ? float3(0.16, 0.18, 0.22) : float3(0.90, 0.92, 0.95);
    }

    // subtle vibrancy lift characteristic of liquid glass
    float lum = dot(col, float3(0.299, 0.587, 0.114));
    col = lerp(float3(lum, lum, lum), col, 1.18);

    // material tint (cool neutral liminal white or smoked dark glass)
    float3 tint = darkBg > 0.5 ? float3(0.08, 0.09, 0.12) : float3(0.95, 0.96, 0.99);
    col = lerp(col, tint, tintAlpha);

    // internal meniscus depth shadow near edge (3d capsule volume)
    float innerShadow = smoothstep(-bevelW, -2.0, d) * (1.0 - smoothstep(-2.0, 0.0, d));
    col *= (1.0 - innerShadow * (darkBg > 0.5 ? 0.18 : 0.08));

    // velocity-tilted light direction for dynamic specular reflection
    float2 lightDir = normalize(float2(-0.62, -0.78) + clamp(dragVel * 0.015, -0.35, 0.35));
    float topLeftSpec = pow(saturate(dot(-lightDir, n)), 2.8);
    float botRightSpec = pow(saturate(dot(lightDir, n)), 3.2);

    // broad meniscus sheen arc (matches glossy dark capsule ref)
    float meniscus = smoothstep(-10.0, -1.2, d) * (1.0 - smoothstep(-1.2, 0.3, d));
    float specBoost = darkBg > 0.5 ? 0.48 : 0.62;
    col += meniscus * (topLeftSpec * specBoost + botRightSpec * (specBoost * 0.55));

    // hairline outer fresnel rim
    float rim = smoothstep(-1.6, -0.35, d) * (1.0 - smoothstep(-0.35, 0.75, d));
    float rimStr = lerp(0.18, 0.68, max(topLeftSpec, botRightSpec * 0.7));
    col += rim * rimStr * float3(0.96, 0.98, 1.0);

    // top surface soft sheen gradient
    float topSheen = saturate(1.0 - uv.y * 2.4) * (1.0 - uv.y) * (darkBg > 0.5 ? 0.07 : 0.11);
    col += topSheen * float3(0.96, 0.98, 1.0);

    // restrained ice-silver shimmer along top bevel while analyzing
    if (analyzing > 0.5) {
        float wave = exp(-pow((uv.x - frac(animPhase * 0.75)) * 5.0, 2.0));
        float topEdge = smoothstep(-6.0, -0.5, d) * saturate(-p.y / halfSize.y);
        col += wave * topEdge * 0.55 * float3(0.76, 0.90, 1.0);
    }

    float outAlpha = alpha * saturate(opacity + rim * 0.35);
    return float4(saturate(col) * outAlpha, outAlpha);
}
)";

struct GlassCB {
    float res[2];
    float roiOrigin[2];
    float screenSize[2];
    float cornerR;
    float blurPx;
    float refractScale;
    float tintAlpha;
    float opacity;
    float animPhase;
    float dragVel[2];
    float analyzing;
    float darkBg;
    float hasTex;
    float isBubble;
    float pad0;
    float pad1;
};

static D2D1_COLOR_F rgba(float r, float g, float b, float a) {
    return D2D1::ColorF(r, g, b, a);
}

GlassRenderer::GlassRenderer() = default;
GlassRenderer::~GlassRenderer() { Shutdown(); }

bool GlassRenderer::Init(HWND hwnd, int width, int height) {
    hwnd_ = hwnd;
    width_ = std::max(1, width);
    height_ = std::max(1, height);

    D3D_FEATURE_LEVEL fl{};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                   D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   nullptr, 0, D3D11_SDK_VERSION, &dev_, &fl, &ctx_);
    if (FAILED(hr)) return false;

    IDXGIDevice* dxgi_dev = nullptr;
    dev_->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgi_dev);
    IDXGIAdapter* adapter = nullptr;
    dxgi_dev->GetAdapter(&adapter);
    IDXGIFactory2* fac = nullptr;
    adapter->GetParent(__uuidof(IDXGIFactory2), (void**)&fac);
    adapter->Release();

    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width = (UINT)width_;
    scd.Height = (UINT)height_;
    scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 2;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    scd.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    hr = fac->CreateSwapChainForComposition(dev_, &scd, nullptr, &sc_);
    fac->Release();
    if (FAILED(hr)) { dxgi_dev->Release(); return false; }

    hr = DCompositionCreateDevice(dxgi_dev, __uuidof(IDCompositionDevice), (void**)&dcomp_);
    dxgi_dev->Release();
    if (FAILED(hr)) return false;

    hr = dcomp_->CreateTargetForHwnd(hwnd_, TRUE, &dcomp_target_);
    if (FAILED(hr)) return false;
    hr = dcomp_->CreateVisual(&dcomp_visual_);
    if (FAILED(hr)) return false;
    dcomp_visual_->SetContent(sc_);
    dcomp_target_->SetRoot(dcomp_visual_);
    dcomp_->Commit();

    if (!init_shaders()) return false;

    // init direct2d + directwrite for crisp vietnamese text & minimal capsule ui
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &d2d_fac_))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&dw_fac_))) return false;

    dw_fac_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 14.0f, L"vi-VN", &fmt_body_);
    dw_fac_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 11.5f, L"en-US", &fmt_ui_);
    dw_fac_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"en-US", &fmt_badge_);
    dw_fac_->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                              DWRITE_FONT_STRETCH_NORMAL, 18.0f, L"en-US", &fmt_orb_);
    if (fmt_body_) {
        fmt_body_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        fmt_body_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    if (fmt_badge_) {
        fmt_badge_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmt_badge_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    if (fmt_orb_) {
        fmt_orb_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fmt_orb_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    return init_d2d_target();
}

bool GlassRenderer::init_shaders() {
    ID3DBlob *vsb = nullptr, *psb = nullptr, *eb = nullptr;
    if (FAILED(D3DCompile(kGlassVS, strlen(kGlassVS), "vs", nullptr, nullptr, "main", "vs_5_0", 0, 0, &vsb, &eb))) {
        if (eb) eb->Release();
        return false;
    }
    if (FAILED(D3DCompile(kGlassPS, strlen(kGlassPS), "ps", nullptr, nullptr, "main", "ps_5_0", 0, 0, &psb, &eb))) {
        vsb->Release();
        if (eb) eb->Release();
        return false;
    }
    dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs_);
    dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps_);
    vsb->Release();
    psb->Release();

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    if (FAILED(dev_->CreateSamplerState(&sd, &samp_))) return false;

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(GlassCB);
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    return SUCCEEDED(dev_->CreateBuffer(&cbd, nullptr, &cb_));
}

void GlassRenderer::release_d2d_target() {
    if (brush_) { brush_->Release(); brush_ = nullptr; }
    if (d2d_rt_) { d2d_rt_->Release(); d2d_rt_ = nullptr; }
}

bool GlassRenderer::init_d2d_target() {
    release_d2d_target();
    if (!sc_ || !d2d_fac_) return false;
    IDXGISurface* surf = nullptr;
    if (FAILED(sc_->GetBuffer(0, __uuidof(IDXGISurface), (void**)&surf))) return false;

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f
    );
    HRESULT hr = d2d_fac_->CreateDxgiSurfaceRenderTarget(surf, &props, &d2d_rt_);
    surf->Release();
    if (FAILED(hr) || !d2d_rt_) return false;
    d2d_rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return SUCCEEDED(d2d_rt_->CreateSolidColorBrush(rgba(1, 1, 1, 1), &brush_));
}

bool GlassRenderer::Resize(int width, int height) {
    int nw = std::max(1, width);
    int nh = std::max(1, height);
    if (nw == width_ && nh == height_) return true;
    release_d2d_target();
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    HRESULT hr = sc_->ResizeBuffers(0, (UINT)nw, (UINT)nh, DXGI_FORMAT_B8G8R8A8_UNORM, 0);
    if (FAILED(hr)) return false;
    width_ = nw;
    height_ = nh;
    return init_d2d_target();
}

void GlassRenderer::Shutdown() {
    release_d2d_target();
    if (fmt_orb_) { fmt_orb_->Release(); fmt_orb_ = nullptr; }
    if (fmt_badge_) { fmt_badge_->Release(); fmt_badge_ = nullptr; }
    if (fmt_ui_) { fmt_ui_->Release(); fmt_ui_ = nullptr; }
    if (fmt_body_) { fmt_body_->Release(); fmt_body_ = nullptr; }
    if (dw_fac_) { dw_fac_->Release(); dw_fac_ = nullptr; }
    if (d2d_fac_) { d2d_fac_->Release(); d2d_fac_ = nullptr; }
    if (cb_) { cb_->Release(); cb_ = nullptr; }
    if (samp_) { samp_->Release(); samp_ = nullptr; }
    if (ps_) { ps_->Release(); ps_ = nullptr; }
    if (vs_) { vs_->Release(); vs_ = nullptr; }
    if (dcomp_visual_) { dcomp_visual_->Release(); dcomp_visual_ = nullptr; }
    if (dcomp_target_) { dcomp_target_->Release(); dcomp_target_ = nullptr; }
    if (dcomp_) { dcomp_->Release(); dcomp_ = nullptr; }
    if (sc_) { sc_->Release(); sc_ = nullptr; }
    if (ctx_) { ctx_->Release(); ctx_ = nullptr; }
    if (dev_) { dev_->Release(); dev_ = nullptr; }
}

static void draw_glyph(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, int id, float cx, float cy, bool active) {
    float s = 4.6f;
    switch (id) {
        case kCtrlBubble: // minimize bar
            rt->DrawLine(D2D1::Point2F(cx - s, cy + 1.0f), D2D1::Point2F(cx + s, cy + 1.0f), br, 1.4f);
            break;
        case kCtrlFullscreen: // expand frame
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - s, cy - s, cx + s, cy + s), 2.0f, 2.0f), br, 1.3f);
            break;
        case kCtrlLock: { // padlock
            rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - 4.0f, cy - 0.5f, cx + 4.0f, cy + 5.0f), 1.2f, 1.2f), br, 1.3f);
            D2D1_ELLIPSE sh = D2D1::Ellipse(D2D1::Point2F(cx, cy - 2.2f), 2.6f, 2.6f);
            if (active) rt->FillEllipse(sh, br);
            else rt->DrawEllipse(sh, br, 1.2f);
            break;
        }
        case kCtrlPassThrough: // dotted target ring
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), s, s), br, 1.2f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 1.7f, 1.7f), br);
            break;
        case kCtrlPause: // pause bars
            if (active) {
                rt->DrawLine(D2D1::Point2F(cx - 2.0f, cy - 4.0f), D2D1::Point2F(cx + 3.5f, cy), br, 1.5f);
                rt->DrawLine(D2D1::Point2F(cx + 3.5f, cy), D2D1::Point2F(cx - 2.0f, cy + 4.0f), br, 1.5f);
            } else {
                rt->DrawLine(D2D1::Point2F(cx - 2.2f, cy - 4.0f), D2D1::Point2F(cx - 2.2f, cy + 4.0f), br, 1.4f);
                rt->DrawLine(D2D1::Point2F(cx + 2.2f, cy - 4.0f), D2D1::Point2F(cx + 2.2f, cy + 4.0f), br, 1.4f);
            }
            break;
        case kCtrlSettings: // gear dot + ring
            rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 4.2f, 4.2f), br, 1.3f);
            rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 1.5f, 1.5f), br);
            break;
        case kCtrlClose: // clean x
            rt->DrawLine(D2D1::Point2F(cx - 3.8f, cy - 3.8f), D2D1::Point2F(cx + 3.8f, cy + 3.8f), br, 1.35f);
            rt->DrawLine(D2D1::Point2F(cx + 3.8f, cy - 3.8f), D2D1::Point2F(cx - 3.8f, cy + 3.8f), br, 1.35f);
            break;
        default: break;
    }
}

void GlassRenderer::draw_overlay_ui(int w, int h, const RenderOverlayState& st,
                                    int hover_id, std::vector<ControlHitRect>& hits) {
    if (!d2d_rt_ || !brush_) return;
    hits.clear();

    bool dark = st.dark_bg;
    D2D1_COLOR_F ink = dark ? rgba(0.96f, 0.97f, 0.99f, 0.95f) : rgba(0.08f, 0.09f, 0.12f, 0.94f);
    D2D1_COLOR_F ink_dim = dark ? rgba(0.86f, 0.89f, 0.94f, 0.62f) : rgba(0.16f, 0.18f, 0.22f, 0.58f);
    D2D1_COLOR_F pill_bg = dark ? rgba(1.0f, 1.0f, 1.0f, 0.12f) : rgba(1.0f, 1.0f, 1.0f, 0.52f);
    D2D1_COLOR_F pill_rim = dark ? rgba(1.0f, 1.0f, 1.0f, 0.22f) : rgba(1.0f, 1.0f, 1.0f, 0.80f);

    d2d_rt_->BeginDraw();

    if (st.mode == LensMode::Bubble) {
        hits.push_back({ kCtrlDrag, { 0, 0, (float)w, (float)h } });
        brush_->SetColor(ink);
        if (fmt_orb_) {
            d2d_rt_->DrawTextW(L"L", 1, fmt_orb_, D2D1::RectF(0, 0, (float)w, (float)h), brush_);
        }
        if (st.cloud_active) {
            brush_->SetColor(rgba(0.32f, 0.78f, 0.98f, 0.95f));
            d2d_rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F((float)w - 14.0f, 14.0f), 3.5f, 3.5f), brush_);
        }
        d2d_rt_->EndDraw();
        return;
    }

    // clip interior strictly within squircle bounds
    float clip_r = std::max(8.0f, st.corner_r - 2.0f);
    D2D1_ROUNDED_RECT clip_rr = D2D1::RoundedRect(D2D1::RectF(4.0f, 4.0f, (float)w - 4.0f, (float)h - 4.0f), clip_r, clip_r);
    ID2D1RoundedRectangleGeometry* clip_geo = nullptr;
    if (SUCCEEDED(d2d_fac_->CreateRoundedRectangleGeometry(clip_rr, &clip_geo))) {
        d2d_rt_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clip_geo), nullptr);
    }

    // floating clear capsule toolbar at top
    const float bar_y = 10.0f;
    const float bar_h = 26.0f;
    const float btn_w = 24.0f;
    const float controls_w = 7.0f * btn_w + 14.0f;
    RectF badge_r = { 12.0f, bar_y, 82.0f, bar_h };
    RectF ctrl_pill = { (float)w - controls_w - 12.0f, bar_y, controls_w, bar_h };

    // drag grip strip in center top
    hits.push_back({ kCtrlDrag, { 0.0f, 0.0f, (float)w, 42.0f } });

    // left badge pill (language + cloud/privacy dot)
    if (w >= 260) {
        D2D1_ROUNDED_RECT br = D2D1::RoundedRect(D2D1::RectF(badge_r.x, badge_r.y, badge_r.x + badge_r.w, badge_r.y + badge_r.h), 13.0f, 13.0f);
        brush_->SetColor(pill_bg);
        d2d_rt_->FillRoundedRectangle(br, brush_);
        brush_->SetColor(pill_rim);
        d2d_rt_->DrawRoundedRectangle(br, brush_, 0.9f);

        D2D1_COLOR_F dot = st.app_excluded ? rgba(0.95f, 0.42f, 0.42f, 0.95f)
                         : st.paused       ? rgba(0.75f, 0.75f, 0.78f, 0.85f)
                         : st.cloud_active ? rgba(0.28f, 0.74f, 0.98f, 0.95f)
                                           : rgba(0.38f, 0.82f, 0.62f, 0.92f);
        brush_->SetColor(dot);
        d2d_rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(badge_r.x + 13.0f, badge_r.y + 13.0f), 3.3f, 3.3f), brush_);

        brush_->SetColor(ink);
        const wchar_t* tag = st.pass_through ? L"PASS"
                           : st.locked       ? L"LOCK"
                           : st.paused       ? L"PAUSED"
                           : (st.mode == LensMode::Fullscreen) ? L"FULL"
                           : L"EN → VI";
        if (fmt_badge_) {
            d2d_rt_->DrawTextW(tag, (UINT32)wcslen(tag), fmt_badge_,
                               D2D1::RectF(badge_r.x + 18.0f, badge_r.y, badge_r.x + badge_r.w - 4.0f, badge_r.y + badge_r.h),
                               brush_);
        }
    }

    // clickable exit pill in fullscreen mode for unmistakable recovery
    if (st.mode == LensMode::Fullscreen && w >= 480) {
        RectF exit_r{ badge_r.x + badge_r.w + 8.0f, bar_y, 118.0f, bar_h };
        hits.push_back({ kCtrlFullscreen, exit_r });
        D2D1_ROUNDED_RECT er = D2D1::RoundedRect(D2D1::RectF(exit_r.x, exit_r.y, exit_r.x + exit_r.w, exit_r.y + exit_r.h), 13.0f, 13.0f);
        brush_->SetColor(hover_id == kCtrlFullscreen ? rgba(0.28f, 0.68f, 0.98f, 0.40f) : pill_bg);
        d2d_rt_->FillRoundedRectangle(er, brush_);
        brush_->SetColor(pill_rim);
        d2d_rt_->DrawRoundedRectangle(er, brush_, 0.9f);
        brush_->SetColor(ink);
        const wchar_t* etxt = L"Exit Fullscreen (Esc)";
        if (fmt_badge_) {
            d2d_rt_->DrawTextW(etxt, (UINT32)wcslen(etxt), fmt_badge_,
                               D2D1::RectF(exit_r.x + 4.0f, exit_r.y, exit_r.x + exit_r.w - 4.0f, exit_r.y + exit_r.h),
                               brush_);
        }
    }

    // subtle drag handle bar in center
    if (w >= 340) {
        float gx = (float)w * 0.5f - 18.0f;
        brush_->SetColor(ink_dim);
        d2d_rt_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(gx, bar_y + 11.0f, gx + 36.0f, bar_y + 14.5f), 2.0f, 2.0f), brush_);
    }

    // right capsule controls
    if (ctrl_pill.x > badge_r.x + badge_r.w + 8.0f) {
        D2D1_ROUNDED_RECT cr = D2D1::RoundedRect(D2D1::RectF(ctrl_pill.x, ctrl_pill.y, ctrl_pill.x + ctrl_pill.w, ctrl_pill.y + ctrl_pill.h), 13.0f, 13.0f);
        brush_->SetColor(pill_bg);
        d2d_rt_->FillRoundedRectangle(cr, brush_);
        brush_->SetColor(pill_rim);
        d2d_rt_->DrawRoundedRectangle(cr, brush_, 0.9f);

        int ids[7] = { kCtrlPause, kCtrlLock, kCtrlPassThrough, kCtrlBubble, kCtrlFullscreen, kCtrlSettings, kCtrlClose };
        bool act[7] = { st.paused, st.locked, st.pass_through, false, st.mode == LensMode::Fullscreen, false, false };
        float bx = ctrl_pill.x + 7.0f;
        for (int i = 0; i < 7; ++i) {
            RectF rc{ bx, bar_y + 1.0f, btn_w, bar_h - 2.0f };
            hits.push_back({ ids[i], rc });
            if (hover_id == ids[i] || act[i]) {
                brush_->SetColor(act[i] ? rgba(0.28f, 0.68f, 0.98f, 0.32f)
                                        : (dark ? rgba(1, 1, 1, 0.16f) : rgba(0, 0, 0, 0.08f)));
                d2d_rt_->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(rc.x + 2, rc.y + 2, rc.x + rc.w - 2, rc.y + rc.h - 2), 9.0f, 9.0f), brush_);
            }
            brush_->SetColor(act[i] ? rgba(0.25f, 0.72f, 1.0f, 1.0f) : ink);
            draw_glyph(d2d_rt_, brush_, ids[i], rc.x + rc.w * 0.5f, rc.y + rc.h * 0.5f, act[i]);
            bx += btn_w;
        }
    }

    // translated text blocks rendered cleanly inside lens bounds
    const float content_top = 44.0f;
    const float content_bot = (float)h - 24.0f;
    const float content_left = 16.0f;
    const float content_right = (float)w - 16.0f;

    if (!st.lines.empty() && fmt_body_) {
        // adaptive frosted backing cards for crisp readability
        D2D1_COLOR_F card_bg = dark ? rgba(0.06f, 0.07f, 0.10f, 0.56f) : rgba(0.98f, 0.98f, 1.0f, 0.68f);
        D2D1_COLOR_F card_rim = dark ? rgba(1.0f, 1.0f, 1.0f, 0.14f) : rgba(0.0f, 0.0f, 0.0f, 0.06f);

        float fallback_y = content_top;
        for (const auto& tl : st.lines) {
            float tx = tl.box.w > 12.0f ? std::max(content_left, tl.box.x - 4.0f) : content_left;
            float ty = tl.box.h > 8.0f ? std::max(content_top, tl.box.y - 2.0f) : fallback_y;
            float tw = tl.box.w > 24.0f ? std::min(content_right - tx, std::max(140.0f, tl.box.w * 1.35f + 16.0f)) : (content_right - tx);
            float th = tl.box.h > 10.0f ? std::max(24.0f, tl.box.h + 8.0f) : 26.0f;
            if (ty + th > content_bot) ty = std::max(content_top, content_bot - th);
            if (tw < 40.0f) continue;

            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(tx, ty, tx + tw, ty + th), 8.0f, 8.0f);
            brush_->SetColor(card_bg);
            d2d_rt_->FillRoundedRectangle(rr, brush_);
            brush_->SetColor(card_rim);
            d2d_rt_->DrawRoundedRectangle(rr, brush_, 0.7f);

            brush_->SetColor(ink);
            d2d_rt_->DrawTextW(tl.translated.c_str(), (UINT32)tl.translated.size(), fmt_body_,
                               D2D1::RectF(tx + 7.0f, ty + 1.0f, tx + tw - 7.0f, ty + th - 1.0f),
                               brush_, D2D1_DRAW_TEXT_OPTIONS_CLIP);
            fallback_y = ty + th + 6.0f;
        }
    } else if (!st.error_text.empty() && fmt_ui_) {
        brush_->SetColor(rgba(0.96f, 0.44f, 0.42f, 0.95f));
        d2d_rt_->DrawTextW(st.error_text.c_str(), (UINT32)st.error_text.size(), fmt_ui_,
                           D2D1::RectF(content_left, content_top + 12.0f, content_right, content_bot), brush_);
    } else if (!st.status_text.empty() && fmt_ui_) {
        brush_->SetColor(ink_dim);
        d2d_rt_->DrawTextW(st.status_text.c_str(), (UINT32)st.status_text.size(), fmt_ui_,
                           D2D1::RectF(content_left, content_top + 12.0f, content_right, content_top + 48.0f), brush_);
    }

    // minimal bottom footnote strip
    if (fmt_ui_ && h >= 130) {
        std::wstring foot = st.app_excluded ? L"Paused — excluded app under lens"
                          : st.paused       ? L"Paused"
                          : st.analyzing    ? L"Analyzing..."
                          : st.cloud_active ? L"Cloud text translation active"
                                            : L"Local OCR preview · Cloud off";
        brush_->SetColor(ink_dim);
        d2d_rt_->DrawTextW(foot.c_str(), (UINT32)foot.size(), fmt_ui_,
                           D2D1::RectF(16.0f, (float)h - 21.0f, (float)w - 32.0f, (float)h - 4.0f), brush_);
    }

    // subtle corner resize grips
    if (st.mode == LensMode::Lens && !st.locked) {
        const float gs = 18.0f;
        hits.push_back({ kCtrlResizeBR, { (float)w - gs, (float)h - gs, gs, gs } });
        hits.push_back({ kCtrlResizeBL, { 0.0f, (float)h - gs, gs, gs } });
        hits.push_back({ kCtrlResizeTR, { (float)w - gs, 0.0f, gs, gs } });
        hits.push_back({ kCtrlResizeTL, { 0.0f, 0.0f, gs, gs } });
        brush_->SetColor(ink_dim);
        // subtle bottom-right arc cue
        d2d_rt_->DrawLine(D2D1::Point2F((float)w - 13.0f, (float)h - 7.0f), D2D1::Point2F((float)w - 7.0f, (float)h - 13.0f), brush_, 1.2f);
    }

    if (clip_geo) {
        d2d_rt_->PopLayer();
        clip_geo->Release();
    }
    d2d_rt_->EndDraw();
}

bool GlassRenderer::Render(int win_x, int win_y, int win_w, int win_h,
                           int screen_w, int screen_h,
                           ID3D11ShaderResourceView* desktop_srv,
                           const RenderOverlayState& state,
                           int hover_ctrl_id,
                           std::vector<ControlHitRect>& out_hits) {
    if (!sc_ || !ctx_ || !vs_ || !ps_) return false;
    if (win_w != width_ || win_h != height_) {
        if (!Resize(win_w, win_h)) return false;
    }

    ID3D11Texture2D* bb = nullptr;
    if (FAILED(sc_->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb))) return false;
    ID3D11RenderTargetView* rtv = nullptr;
    if (FAILED(dev_->CreateRenderTargetView(bb, nullptr, &rtv))) { bb->Release(); return false; }

    float clear[4] = { 0, 0, 0, 0 };
    ctx_->ClearRenderTargetView(rtv, clear);
    D3D11_VIEWPORT vp{ 0, 0, (float)width_, (float)height_, 0, 1 };
    ctx_->RSSetViewports(1, &vp);
    ctx_->OMSetRenderTargets(1, &rtv, nullptr);

    // material presets matching reference thin / regular / thick
    float blur_base = 5.2f;
    float tint_base = 0.14f;
    if (state.material == MaterialPreset::Thin) { blur_base = 2.2f; tint_base = 0.06f; }
    else if (state.material == MaterialPreset::Thick) { blur_base = 9.5f; tint_base = 0.24f; }
    if (state.mode == LensMode::Bubble) { blur_base = 3.0f; tint_base = 0.16f; }

    D3D11_MAPPED_SUBRESOURCE mr{};
    if (SUCCEEDED(ctx_->Map(cb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mr))) {
        auto* c = (GlassCB*)mr.pData;
        c->res[0] = (float)width_;
        c->res[1] = (float)height_;
        c->roiOrigin[0] = (float)win_x;
        c->roiOrigin[1] = (float)win_y;
        c->screenSize[0] = (float)std::max(1, screen_w);
        c->screenSize[1] = (float)std::max(1, screen_h);
        c->cornerR = state.corner_r;
        c->blurPx = blur_base * state.blur_scale;
        c->refractScale = state.refraction;
        c->tintAlpha = tint_base;
        c->opacity = state.opacity;
        c->animPhase = state.anim_phase;
        c->dragVel[0] = state.drag_vel_x;
        c->dragVel[1] = state.drag_vel_y;
        c->analyzing = state.analyzing ? 1.0f : 0.0f;
        c->darkBg = state.dark_bg ? 1.0f : 0.0f;
        c->hasTex = desktop_srv ? 1.0f : 0.0f;
        c->isBubble = (state.mode == LensMode::Bubble) ? 1.0f : 0.0f;
        c->pad0 = c->pad1 = 0.0f;
        ctx_->Unmap(cb_, 0);
    }

    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vs_, nullptr, 0);
    ctx_->PSSetShader(ps_, nullptr, 0);
    ID3D11ShaderResourceView* srvs[1] = { desktop_srv };
    ctx_->PSSetShaderResources(0, 1, srvs);
    ctx_->PSSetSamplers(0, 1, &samp_);
    ctx_->PSSetConstantBuffers(0, 1, &cb_);
    ctx_->Draw(3, 0);

    // unbind srv before d2d overlay draws onto same backbuffer
    ID3D11ShaderResourceView* null_srv[1] = { nullptr };
    ctx_->PSSetShaderResources(0, 1, null_srv);
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);

    draw_overlay_ui(width_, height_, state, hover_ctrl_id, out_hits);

    rtv->Release();
    bb->Release();

    sc_->Present(1, 0);
    dcomp_->Commit();
    return true;
}

} // namespace lst
