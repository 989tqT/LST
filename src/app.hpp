#pragma once
#include "types.hpp"
#include "capture.hpp"
#include "ocr_engine.hpp"
#include "renderer.hpp"
#include "translator.hpp"
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace lst {

struct PendingOcrJob {
    uint64_t generation = 0;
    RoiCaptureData roi;
    int origin_x = 0;
    int origin_y = 0;
};

struct CompletedOcrJob {
    uint64_t generation = 0;
    bool ok = false;
    bool cloud_disabled = false;
    bool from_cache = false;
    std::wstring status;
    std::wstring error;
    std::vector<TranslatedLine> lines;
};

struct SpringVal {
    float pos = 0.0f;
    float vel = 0.0f;
    float target = 0.0f;
    void snap(float v) { pos = target = v; vel = 0.0f; }
    bool step(float dt, float stiffness = 360.0f, float damping = 32.0f) {
        float acc = stiffness * (target - pos) - damping * vel;
        vel += acc * dt;
        pos += vel * dt;
        if (abs_f(target - pos) < 0.35f && abs_f(vel) < 0.35f) {
            pos = target; vel = 0.0f; return false;
        }
        return true;
    }
    static float abs_f(float x) { return x < 0.0f ? -x : x; }
};

class LstApp {
public:
    LstApp();
    ~LstApp();

    bool Init(HINSTANCE hInst, bool start_as_bubble = false);
    int Run();
    void Shutdown();

    LRESULT HandleWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleSettingsProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandlePassPillProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

private:
    void set_mode(LensMode next);
    void apply_click_through(bool enable);
    void register_hotkeys();
    void unregister_hotkeys();
    void init_tray();
    void remove_tray();
    void show_tray_menu();
    void toggle_settings_window();
    void save_settings_from_ui();
    void update_pass_pill();
    void update_fullscreen_esc_hotkey();

    void handle_control_click(int id);
    int hit_test_ctrl(int x, int y) const;
    void on_tick();
    void schedule_ocr_if_ready();
    void worker_loop();
    void update_window_rect(int x, int y, int w, int h);
    void apply_wda();

    HINSTANCE hinst_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND pass_pill_hwnd_ = nullptr;
    HWND settings_hwnd_ = nullptr;
    bool esc_hk_active_ = false;
    AppConfig cfg_;

    GlassRenderer renderer_;
    ScreenCapture capture_;
    OcrEngine ocr_;
    CachedTranslator translator_;

    LensMode mode_ = LensMode::Lens;
    int screen_w_ = 1920;
    int screen_h_ = 1080;

    // animated window rect
    SpringVal sx_, sy_, sw_, sh_, sr_;
    bool animating_ = false;
    float anim_phase_ = 0.0f;
    LARGE_INTEGER qpc_freq_{};
    LARGE_INTEGER last_tick_{};

    // drag / resize state
    bool dragging_ = false;
    bool moved_during_drag_ = false;
    int resize_mode_ = 0;
    POINT drag_start_pt_{};
    RECT drag_start_rc_{};
    int last_win_x_ = 0;
    int last_win_y_ = 0;
    float drag_vel_x_ = 0.0f;
    float drag_vel_y_ = 0.0f;
    int hover_ctrl_id_ = 0;
    std::vector<ControlHitRect> hit_rects_;

    // settle debounce + exclusion + hash state
    DWORD last_move_tick_ = 0;
    DWORD last_poll_tick_ = 0;
    DWORD last_excl_tick_ = 0;
    bool app_excluded_ = false;
    bool dark_bg_ = false;
    bool force_analyze_ = true;
    uint64_t last_ocr_hash_ = 0;
    bool has_last_hash_ = false;

    // worker thread (latest-wins bounded 1-slot queue)
    std::thread worker_;
    std::mutex job_mu_;
    std::condition_variable job_cv_;
    bool worker_stop_ = false;
    bool has_pending_ = false;
    PendingOcrJob pending_job_;
    std::atomic<uint64_t> active_gen_{ 0 };
    std::atomic<bool> analyzing_{ false };

    std::mutex done_mu_;
    bool has_done_ = false;
    CompletedOcrJob done_job_;

    // rendered state
    std::vector<TranslatedLine> current_lines_;
    std::wstring status_text_ = L"Drag over English text to read & translate";
    std::wstring error_text_;

    // settings controls
    HWND cb_mat_ = nullptr;
    HWND tb_opa_ = nullptr;
    HWND tb_ref_ = nullptr;
    HWND tb_blur_ = nullptr;
    HWND chk_cloud_ = nullptr;
    HWND cb_prov_ = nullptr;
    HWND ed_url_ = nullptr;
    HWND ed_model_ = nullptr;
    HWND ed_key_ = nullptr;
    HWND ed_excl_ = nullptr;
    bool key_cleared_ = false;
    bool running_ = true;
    bool tray_added_ = false;
};

} // namespace lst
