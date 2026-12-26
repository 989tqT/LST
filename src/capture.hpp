#pragma once
#include "types.hpp"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <string>
#include <vector>

namespace lst {

struct RoiCaptureData {
    int width = 0;
    int height = 0;
    uint64_t hash = 0;
    float mean_luma = 0.5f;
    std::vector<uint8_t> bgra;
};

class ScreenCapture {
public:
    ScreenCapture();
    ~ScreenCapture();

    bool Init(ID3D11Device* dev, ID3D11DeviceContext* ctx);
    void Shutdown();

    // updates gpu-resident full desktop texture; returns true if a new frame arrived
    bool AcquireFrame(UINT timeout_ms = 0);

    // reads roi pixels from gpu-resident full texture for ocr + hash + luma
    bool ReadRoi(int x, int y, int w, int h, RoiCaptureData& out);

    ID3D11ShaderResourceView* FullScreenSRV() const { return full_srv_; }
    int ScreenWidth() const { return screen_w_; }
    int ScreenHeight() const { return screen_h_; }
    bool IsValid() const { return dup_ != nullptr; }

    // query process name directly beneath screen point (skipping self_hwnd)
    static std::string GetProcessExeAtPoint(POINT pt, HWND self_hwnd);

private:
    bool init_duplication();
    void release_duplication();
    bool ensure_staging(int w, int h);

    ID3D11Device* dev_ = nullptr;
    ID3D11DeviceContext* ctx_ = nullptr;
    IDXGIOutputDuplication* dup_ = nullptr;
    ID3D11Texture2D* full_tex_ = nullptr;
    ID3D11ShaderResourceView* full_srv_ = nullptr;
    ID3D11Texture2D* staging_ = nullptr;
    int stag_w_ = 0;
    int stag_h_ = 0;
    int screen_w_ = 0;
    int screen_h_ = 0;
    DWORD last_retry_tick_ = 0;
    bool has_frame_ = false;
};

} // namespace lst
