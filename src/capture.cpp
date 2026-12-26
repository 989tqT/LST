#include "capture.hpp"
#include <algorithm>
#include <cstring>

namespace lst {

ScreenCapture::ScreenCapture() = default;
ScreenCapture::~ScreenCapture() { Shutdown(); }

bool ScreenCapture::Init(ID3D11Device* dev, ID3D11DeviceContext* ctx) {
    dev_ = dev;
    ctx_ = ctx;
    return init_duplication();
}

void ScreenCapture::release_duplication() {
    if (dup_) { dup_->Release(); dup_ = nullptr; }
}

void ScreenCapture::Shutdown() {
    release_duplication();
    if (staging_) { staging_->Release(); staging_ = nullptr; stag_w_ = stag_h_ = 0; }
    if (full_srv_) { full_srv_->Release(); full_srv_ = nullptr; }
    if (full_tex_) { full_tex_->Release(); full_tex_ = nullptr; }
    dev_ = nullptr;
    ctx_ = nullptr;
    has_frame_ = false;
}

bool ScreenCapture::init_duplication() {
    if (!dev_) return false;
    release_duplication();
    IDXGIDevice* dxgi_dev = nullptr;
    if (FAILED(dev_->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgi_dev))) return false;
    IDXGIAdapter* adapter = nullptr;
    dxgi_dev->GetAdapter(&adapter);
    dxgi_dev->Release();
    if (!adapter) return false;

    IDXGIOutput* out = nullptr;
    HRESULT hr = adapter->EnumOutputs(0, &out);
    adapter->Release();
    if (FAILED(hr) || !out) return false;

    IDXGIOutput1* out1 = nullptr;
    hr = out->QueryInterface(__uuidof(IDXGIOutput1), (void**)&out1);
    out->Release();
    if (FAILED(hr) || !out1) return false;

    hr = out1->DuplicateOutput(dev_, &dup_);
    out1->Release();
    if (FAILED(hr) || !dup_) { dup_ = nullptr; return false; }

    DXGI_OUTDUPL_DESC dd{};
    dup_->GetDesc(&dd);
    int nw = (int)dd.ModeDesc.Width;
    int nh = (int)dd.ModeDesc.Height;
    if (nw != screen_w_ || nh != screen_h_ || !full_tex_) {
        screen_w_ = nw;
        screen_h_ = nh;
        if (full_srv_) { full_srv_->Release(); full_srv_ = nullptr; }
        if (full_tex_) { full_tex_->Release(); full_tex_ = nullptr; }
        D3D11_TEXTURE2D_DESC td{};
        td.Width = (UINT)nw;
        td.Height = (UINT)nh;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, &full_tex_))) return false;
        if (FAILED(dev_->CreateShaderResourceView(full_tex_, nullptr, &full_srv_))) return false;
    }
    return true;
}

bool ScreenCapture::AcquireFrame(UINT timeout_ms) {
    if (!dup_) {
        DWORD now = GetTickCount();
        if (now - last_retry_tick_ < 1000) return false;
        last_retry_tick_ = now;
        if (!init_duplication()) return false;
    }
    IDXGIResource* res = nullptr;
    DXGI_OUTDUPL_FRAME_INFO fi{};
    HRESULT hr = dup_->AcquireNextFrame(timeout_ms, &fi, &res);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return false;
    if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL) {
        release_duplication();
        return false;
    }
    if (FAILED(hr) || !res) return false;

    ID3D11Texture2D* tex = nullptr;
    if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&tex)) && tex) {
        ctx_->CopyResource(full_tex_, tex);
        tex->Release();
        has_frame_ = true;
    }
    res->Release();
    dup_->ReleaseFrame();
    return has_frame_;
}

bool ScreenCapture::ensure_staging(int w, int h) {
    if (staging_ && stag_w_ == w && stag_h_ == h) return true;
    if (staging_) { staging_->Release(); staging_ = nullptr; }
    D3D11_TEXTURE2D_DESC sd{};
    sd.Width = (UINT)w;
    sd.Height = (UINT)h;
    sd.MipLevels = 1;
    sd.ArraySize = 1;
    sd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(dev_->CreateTexture2D(&sd, nullptr, &staging_))) return false;
    stag_w_ = w;
    stag_h_ = h;
    return true;
}

static uint64_t compute_dhash_bgra(const uint8_t* data, int w, int h, float& out_luma) {
    // 9x8 downsampled horizontal gradient hash (64 bit) + mean luma
    double lum_sum = 0.0;
    float grid[8][9]{};
    for (int gy = 0; gy < 8; ++gy) {
        int sy = std::clamp(gy * h / 8 + h / 16, 0, h - 1);
        const uint8_t* row = data + (size_t)sy * w * 4;
        for (int gx = 0; gx < 9; ++gx) {
            int sx = std::clamp(gx * w / 9 + w / 18, 0, w - 1);
            float b = row[sx * 4 + 0];
            float g = row[sx * 4 + 1];
            float r = row[sx * 4 + 2];
            float l = (0.299f * r + 0.587f * g + 0.114f * b) / 255.0f;
            grid[gy][gx] = l;
            lum_sum += l;
        }
    }
    out_luma = (float)(lum_sum / 72.0);
    uint64_t hash = 0;
    int bit = 0;
    for (int gy = 0; gy < 8; ++gy) {
        for (int gx = 0; gx < 8; ++gx) {
            if (grid[gy][gx] > grid[gy][gx + 1]) hash |= (1ULL << bit);
            ++bit;
        }
    }
    return hash;
}

bool ScreenCapture::ReadRoi(int x, int y, int w, int h, RoiCaptureData& out) {
    if (!has_frame_ || !full_tex_ || screen_w_ <= 0 || screen_h_ <= 0) return false;
    int cx = std::clamp(x, 0, screen_w_ - 1);
    int cy = std::clamp(y, 0, screen_h_ - 1);
    int cw = std::clamp(w, 1, screen_w_ - cx);
    int ch = std::clamp(h, 1, screen_h_ - cy);
    if (!ensure_staging(cw, ch)) return false;

    D3D11_BOX box{ (UINT)cx, (UINT)cy, 0, (UINT)(cx + cw), (UINT)(cy + ch), 1 };
    ctx_->CopySubresourceRegion(staging_, 0, 0, 0, 0, full_tex_, 0, &box);

    D3D11_MAPPED_SUBRESOURCE mr{};
    if (FAILED(ctx_->Map(staging_, 0, D3D11_MAP_READ, 0, &mr))) return false;
    out.width = cw;
    out.height = ch;
    out.bgra.resize((size_t)cw * (size_t)ch * 4);
    for (int row = 0; row < ch; ++row) {
        memcpy(out.bgra.data() + (size_t)row * cw * 4,
               (const uint8_t*)mr.pData + (size_t)row * mr.RowPitch,
               (size_t)cw * 4);
    }
    ctx_->Unmap(staging_, 0);
    out.hash = compute_dhash_bgra(out.bgra.data(), cw, ch, out.mean_luma);
    return true;
}

struct EnumUnderCtx {
    POINT pt;
    HWND self;
    HWND found;
};

static BOOL CALLBACK enum_under_cb(HWND hw, LPARAM lp) {
    auto* c = (EnumUnderCtx*)lp;
    if (hw == c->self || !IsWindowVisible(hw)) return TRUE;
    LONG_PTR ex = GetWindowLongPtrW(hw, GWL_EXSTYLE);
    if ((ex & WS_EX_TOOLWINDOW) && (ex & WS_EX_TRANSPARENT)) return TRUE;
    RECT rc{};
    if (!GetWindowRect(hw, &rc)) return TRUE;
    if (PtInRect(&rc, c->pt)) {
        c->found = hw;
        return FALSE;
    }
    return TRUE;
}

std::string ScreenCapture::GetProcessExeAtPoint(POINT pt, HWND self_hwnd) {
    EnumUnderCtx c{ pt, self_hwnd, nullptr };
    EnumWindows(enum_under_cb, (LPARAM)&c);
    if (!c.found) return {};
    DWORD pid = 0;
    GetWindowThreadProcessId(c.found, &pid);
    if (!pid) return {};
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) return {};
    wchar_t path[MAX_PATH]{};
    DWORD len = MAX_PATH;
    std::string exe;
    if (QueryFullProcessImageNameW(hp, 0, path, &len) && len > 0) {
        std::wstring ws(path, len);
        size_t sl = ws.find_last_of(L"\\/");
        if (sl != std::wstring::npos) ws = ws.substr(sl + 1);
        exe = wide_to_utf8(ws);
    }
    CloseHandle(hp);
    return exe;
}

} // namespace lst
