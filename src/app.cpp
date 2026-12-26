#include "app.hpp"
#include "settings.hpp"
#include <windowsx.h>
#include <shellapi.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

namespace lst {

static constexpr UINT WM_APP_TRAY = WM_APP + 10;
static constexpr UINT WM_APP_OCR_DONE = WM_APP + 11;
static constexpr UINT_PTR kTimerId = 1;

enum HotkeyId {
    HK_LENS = 1,
    HK_FULL = 2,
    HK_PASS = 3,
    HK_LOCK = 4,
    HK_PAUSE = 5,
    HK_SETTINGS = 6,
    HK_QUIT = 7,
    HK_REFRESH = 8,
    HK_ESC_FULL = 9
};

enum TrayMenuId {
    TM_LENS = 1001,
    TM_BUBBLE = 1002,
    TM_FULL = 1008,
    TM_PASS = 1003,
    TM_LOCK = 1004,
    TM_PAUSE = 1005,
    TM_SETTINGS = 1006,
    TM_QUIT = 1007
};

enum SetCtrlId {
    SC_SAVE = 2001,
    SC_CLEAR_KEY = 2002,
    SC_CANCEL = 2003,
    SC_CLOUD_CHK = 2004,
    SC_PROV_CB = 2005
};

static LstApp* g_app = nullptr;

static LRESULT CALLBACK MainWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (g_app) return g_app->HandleWndProc(h, m, w, l);
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK SettingsWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (g_app) return g_app->HandleSettingsProc(h, m, w, l);
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK PassPillWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (g_app) return g_app->HandlePassPillProc(h, m, w, l);
    return DefWindowProcW(h, m, w, l);
}

LstApp::LstApp() { g_app = this; }
LstApp::~LstApp() { Shutdown(); if (g_app == this) g_app = nullptr; }

bool LstApp::Init(HINSTANCE hInst, bool start_as_bubble) {
    hinst_ = hInst;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    QueryPerformanceFrequency(&qpc_freq_);
    QueryPerformanceCounter(&last_tick_);

    load_config(cfg_);
    translator_.Configure(cfg_);

    screen_w_ = GetSystemMetrics(SM_CXSCREEN);
    screen_h_ = GetSystemMetrics(SM_CYSCREEN);
    // clamp saved coordinates onto primary screen
    cfg_.lens_w = std::clamp(cfg_.lens_w, kMinLensW, std::max(kMinLensW, screen_w_));
    cfg_.lens_h = std::clamp(cfg_.lens_h, kMinLensH, std::max(kMinLensH, screen_h_));
    cfg_.lens_x = std::clamp(cfg_.lens_x, 0, std::max(0, screen_w_ - cfg_.lens_w));
    cfg_.lens_y = std::clamp(cfg_.lens_y, 0, std::max(0, screen_h_ - cfg_.lens_h));
    cfg_.bubble_x = std::clamp(cfg_.bubble_x, 0, std::max(0, screen_w_ - kBubbleSize));
    cfg_.bubble_y = std::clamp(cfg_.bubble_y, 0, std::max(0, screen_h_ - kBubbleSize));

    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = MainWndProc;
    wc.hInstance = hinst_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"LSTLensWindow";
    RegisterClassW(&wc);

    WNDCLASSW pwc{};
    pwc.lpfnWndProc = PassPillWndProc;
    pwc.hInstance = hinst_;
    pwc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    pwc.hbrBackground = CreateSolidBrush(RGB(28, 32, 40));
    pwc.lpszClassName = L"LSTPassPill";
    RegisterClassW(&pwc);

    WNDCLASSW swc{};
    swc.lpfnWndProc = SettingsWndProc;
    swc.hInstance = hinst_;
    swc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    swc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    swc.lpszClassName = L"LSTSettingsWindow";
    RegisterClassW(&swc);

    mode_ = start_as_bubble ? LensMode::Bubble : LensMode::Lens;
    int ix = (mode_ == LensMode::Bubble) ? cfg_.bubble_x : cfg_.lens_x;
    int iy = (mode_ == LensMode::Bubble) ? cfg_.bubble_y : cfg_.lens_y;
    int iw = (mode_ == LensMode::Bubble) ? kBubbleSize : cfg_.lens_w;
    int ih = (mode_ == LensMode::Bubble) ? kBubbleSize : cfg_.lens_h;
    float ir = (mode_ == LensMode::Bubble) ? (kBubbleSize * 0.5f) : 26.0f;

    // combine ws_ex_noredirectionbitmap with ws_ex_layered for directcomposition + proper hit-test click-through
    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP | WS_EX_LAYERED,
        wc.lpszClassName, L"LST",
        WS_POPUP | WS_VISIBLE,
        ix, iy, iw, ih,
        nullptr, nullptr, hinst_, nullptr
    );
    if (!hwnd_) return false;

    sx_.snap((float)ix); sy_.snap((float)iy);
    sw_.snap((float)iw); sh_.snap((float)ih);
    sr_.snap(ir);
    last_win_x_ = ix; last_win_y_ = iy;

    apply_wda();
    if (!renderer_.Init(hwnd_, iw, ih)) return false;
    capture_.Init(renderer_.Device(), renderer_.Context());
    capture_.AcquireFrame(50);

    // start winrt english ocr helper in background so ui renders immediately
    worker_stop_ = false;
    worker_ = std::thread(&LstApp::worker_loop, this);

    register_hotkeys();
    init_tray();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    apply_click_through(cfg_.pass_through);
    last_move_tick_ = GetTickCount();

    SetTimer(hwnd_, kTimerId, 16, nullptr);
    return true;
}

void LstApp::apply_wda() {
    if (!hwnd_) return;
    SetWindowDisplayAffinity(hwnd_, WDA_EXCLUDEFROMCAPTURE);
}

void LstApp::apply_click_through(bool enable) {
    cfg_.pass_through = enable;
    if (!hwnd_) return;
    LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    // always preserve ws_ex_layered so ws_ex_transparent routes mouse to underlying processes
    ex |= WS_EX_LAYERED;
    if (enable) ex |= WS_EX_TRANSPARENT;
    else ex &= ~WS_EX_TRANSPARENT;
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, ex);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    update_pass_pill();
}

void LstApp::update_fullscreen_esc_hotkey() {
    if (!hwnd_) return;
    if (mode_ == LensMode::Fullscreen && !esc_hk_active_) {
        esc_hk_active_ = RegisterHotKey(hwnd_, HK_ESC_FULL, MOD_NOREPEAT, VK_ESCAPE) == TRUE;
        if (!esc_hk_active_) {
            status_text_ = L"Fullscreen view · Esc hotkey unavailable — use Exit Fullscreen pill or Alt+F";
        }
    } else if (mode_ != LensMode::Fullscreen && esc_hk_active_) {
        UnregisterHotKey(hwnd_, HK_ESC_FULL);
        esc_hk_active_ = false;
    }
}

void LstApp::update_pass_pill() {
    if (cfg_.pass_through) {
        const int pw = 116, ph = 26;
        int px = std::clamp((int)sx_.pos + (int)sw_.pos - pw - 6, 8, std::max(8, screen_w_ - pw - 8));
        int py = std::clamp((int)sy_.pos - ph - 6, 8, std::max(8, screen_h_ - ph - 8));
        if (!pass_pill_hwnd_) {
            pass_pill_hwnd_ = CreateWindowExW(
                WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                L"LSTPassPill", L"Exit Pass",
                WS_POPUP | WS_VISIBLE,
                px, py, pw, ph,
                nullptr, nullptr, hinst_, nullptr
            );
            if (pass_pill_hwnd_) {
                SetWindowDisplayAffinity(pass_pill_hwnd_, WDA_EXCLUDEFROMCAPTURE);
                HRGN rgn = CreateRoundRectRgn(0, 0, pw + 1, ph + 1, ph, ph);
                SetWindowRgn(pass_pill_hwnd_, rgn, TRUE);
            }
        } else {
            SetWindowPos(pass_pill_hwnd_, HWND_TOPMOST, px, py, pw, ph, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            InvalidateRect(pass_pill_hwnd_, nullptr, TRUE);
        }
    } else if (pass_pill_hwnd_) {
        DestroyWindow(pass_pill_hwnd_);
        pass_pill_hwnd_ = nullptr;
    }
}

LRESULT LstApp::HandlePassPillProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc{}; GetClientRect(hwnd, &rc);
        HBRUSH br = CreateSolidBrush(RGB(28, 34, 46));
        FillRect(dc, &rc, br);
        DeleteObject(br);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(120, 205, 255));
        HFONT f = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        HGDIOBJ old = SelectObject(dc, f);
        DrawTextW(dc, L"PASS × (Alt+T)", -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(dc, old);
        EndPaint(hwnd, &ps);
        return 0;
    }
    if (msg == WM_LBUTTONDOWN) {
        apply_click_through(false);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void LstApp::register_hotkeys() {
    RegisterHotKey(hwnd_, HK_LENS, MOD_ALT | MOD_NOREPEAT, 'L');
    RegisterHotKey(hwnd_, HK_FULL, MOD_ALT | MOD_NOREPEAT, 'F');
    RegisterHotKey(hwnd_, HK_PASS, MOD_ALT | MOD_NOREPEAT, 'T');
    RegisterHotKey(hwnd_, HK_LOCK, MOD_ALT | MOD_NOREPEAT, 'K');
    RegisterHotKey(hwnd_, HK_PAUSE, MOD_ALT | MOD_NOREPEAT, 'P');
    RegisterHotKey(hwnd_, HK_SETTINGS, MOD_ALT | MOD_NOREPEAT, 'S');
    RegisterHotKey(hwnd_, HK_REFRESH, MOD_ALT | MOD_NOREPEAT, 'R');
    RegisterHotKey(hwnd_, HK_QUIT, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'Q');
}

void LstApp::unregister_hotkeys() {
    if (!hwnd_) return;
    for (int id = HK_LENS; id <= HK_ESC_FULL; ++id) UnregisterHotKey(hwnd_, id);
    esc_hk_active_ = false;
}

void LstApp::init_tray() {
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAY;
    nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(nid.szTip, L"LST — Live Screen Translate");
    tray_added_ = Shell_NotifyIconW(NIM_ADD, &nid) == TRUE;
}

void LstApp::remove_tray() {
    if (!tray_added_ || !hwnd_) return;
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = 1;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    tray_added_ = false;
}

void LstApp::show_tray_menu() {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, TM_LENS, L"Lens Mode (Alt+L)");
    AppendMenuW(m, MF_STRING | (mode_ == LensMode::Fullscreen ? MF_CHECKED : 0), TM_FULL, L"Fullscreen (Alt+F / Esc)");
    AppendMenuW(m, MF_STRING, TM_BUBBLE, L"Bubble Mode");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (cfg_.pass_through ? MF_CHECKED : 0), TM_PASS, L"Pass-Through (Alt+T)");
    AppendMenuW(m, MF_STRING | (cfg_.locked ? MF_CHECKED : 0), TM_LOCK, L"Lock Position (Alt+K)");
    AppendMenuW(m, MF_STRING | (cfg_.paused ? MF_CHECKED : 0), TM_PAUSE, L"Pause Capture (Alt+P)");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, TM_SETTINGS, L"Settings... (Alt+S)");
    AppendMenuW(m, MF_STRING, TM_QUIT, L"Quit (Ctrl+Alt+Q)");
    POINT pt{}; GetCursorPos(&pt);
    SetForegroundWindow(hwnd_);
    TrackPopupMenu(m, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd_, nullptr);
    DestroyMenu(m);
}

void LstApp::set_mode(LensMode next) {
    if (next == mode_) return;
    // save current position before leaving
    if (mode_ == LensMode::Lens) {
        cfg_.lens_x = (int)std::round(sx_.target);
        cfg_.lens_y = (int)std::round(sy_.target);
        cfg_.lens_w = std::max(kMinLensW, (int)std::round(sw_.target));
        cfg_.lens_h = std::max(kMinLensH, (int)std::round(sh_.target));
    } else if (mode_ == LensMode::Bubble) {
        cfg_.bubble_x = (int)std::round(sx_.target);
        cfg_.bubble_y = (int)std::round(sy_.target);
    }

    mode_ = next;
    if (mode_ == LensMode::Bubble) {
        sx_.target = (float)cfg_.bubble_x;
        sy_.target = (float)cfg_.bubble_y;
        sw_.target = (float)kBubbleSize;
        sh_.target = (float)kBubbleSize;
        sr_.target = kBubbleSize * 0.5f;
        active_gen_++;
    } else if (mode_ == LensMode::Lens) {
        sx_.target = (float)cfg_.lens_x;
        sy_.target = (float)cfg_.lens_y;
        sw_.target = (float)cfg_.lens_w;
        sh_.target = (float)cfg_.lens_h;
        sr_.target = 26.0f;
        force_analyze_ = true;
    } else {
        // fullscreen presentation margin (leaves thin liminal frame)
        sx_.target = 18.0f;
        sy_.target = 18.0f;
        sw_.target = (float)std::max(kMinLensW, screen_w_ - 36);
        sh_.target = (float)std::max(kMinLensH, screen_h_ - 36);
        sr_.target = 28.0f;
        // do not continuously ocr whole monitor automatically
        status_text_ = L"Fullscreen view · Press Alt+R to scan current region, Esc to collapse";
    }
    animating_ = true;
    last_move_tick_ = GetTickCount();
    update_fullscreen_esc_hotkey();
    if (cfg_.pass_through) update_pass_pill();
}

void LstApp::update_window_rect(int x, int y, int w, int h) {
    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
    last_win_x_ = x;
    last_win_y_ = y;
}

int LstApp::hit_test_ctrl(int x, int y) const {
    // check buttons and resize handles before generic drag area
    for (auto it = hit_rects_.rbegin(); it != hit_rects_.rend(); ++it) {
        if (it->id == kCtrlDrag) continue;
        if (x >= it->rect.x && x <= it->rect.x + it->rect.w &&
            y >= it->rect.y && y <= it->rect.y + it->rect.h) {
            return it->id;
        }
    }
    for (const auto& hr : hit_rects_) {
        if (hr.id == kCtrlDrag &&
            x >= hr.rect.x && x <= hr.rect.x + hr.rect.w &&
            y >= hr.rect.y && y <= hr.rect.y + hr.rect.h) {
            return kCtrlDrag;
        }
    }
    return 0;
}

void LstApp::handle_control_click(int id) {
    switch (id) {
        case kCtrlBubble: set_mode(LensMode::Bubble); break;
        case kCtrlFullscreen: set_mode(mode_ == LensMode::Fullscreen ? LensMode::Lens : LensMode::Fullscreen); break;
        case kCtrlLock: cfg_.locked = !cfg_.locked; break;
        case kCtrlPassThrough: apply_click_through(!cfg_.pass_through); break;
        case kCtrlPause: cfg_.paused = !cfg_.paused; if (!cfg_.paused) force_analyze_ = true; break;
        case kCtrlSettings: toggle_settings_window(); break;
        case kCtrlClose: running_ = false; PostQuitMessage(0); break;
        default: break;
    }
}

void LstApp::worker_loop() {
    // lazy init winrt ocr with bounded retry (1 initial + 2 retries = 3 total attempts)
    int start_attempts = 0;
    DWORD last_restart_tick = 0;
    constexpr int kMaxStartAttempts = 3;
    constexpr DWORD kRestartCooldownMs = 2000;

    start_attempts = 1;
    if (!ocr_.Start("en-US")) {
        last_restart_tick = GetTickCount();
    }
    while (true) {
        PendingOcrJob job;
        {
            std::unique_lock<std::mutex> lk(job_mu_);
            job_cv_.wait(lk, [&]() { return worker_stop_ || has_pending_; });
            if (worker_stop_) break;
            job = std::move(pending_job_);
            has_pending_ = false;
        }
        if (job.generation != active_gen_.load()) continue;
        analyzing_.store(true);

        if (!ocr_.IsReady() && start_attempts < kMaxStartAttempts) {
            DWORD now = GetTickCount();
            if (now - last_restart_tick >= kRestartCooldownMs) {
                last_restart_tick = now;
                ++start_attempts;
                ocr_.Start("en-US");
            }
        }

        CompletedOcrJob done;
        done.generation = job.generation;

        OcrResult o = ocr_.RecognizeBgra(job.roi.bgra.data(), job.roi.width, job.roi.height);
        if (o.ok) {
            start_attempts = 0;
        }
        if (job.generation != active_gen_.load()) { analyzing_.store(false); continue; }

        if (!o.ok) {
            done.ok = false;
            done.error = L"OCR unavailable (" + utf8_to_wide(o.error) + L")";
        } else if (o.lines.empty()) {
            done.ok = true;
            done.status = L"No English text detected inside lens";
        } else {
            TranslationRequest treq;
            treq.source_lang = cfg_.source_lang;
            treq.target_lang = cfg_.target_lang;
            treq.generation = job.generation;
            for (const auto& l : o.lines) treq.lines.push_back(l.text);

            TranslationResult tr = translator_.Translate(treq);
            if (job.generation != active_gen_.load()) { analyzing_.store(false); continue; }

            if (!tr.ok) {
                done.ok = false;
                done.error = L"Translation error: " + utf8_to_wide(tr.error);
            } else {
                done.ok = true;
                done.cloud_disabled = tr.cloud_disabled;
                done.from_cache = tr.from_cache;
                for (size_t i = 0; i < o.lines.size() && i < tr.lines.size(); ++i) {
                    TranslatedLine tl;
                    tl.original = o.lines[i].text;
                    tl.translated = tr.lines[i];
                    tl.box = o.lines[i].box;
                    done.lines.push_back(std::move(tl));
                }
            }
        }
        analyzing_.store(false);
        {
            std::lock_guard<std::mutex> lk(done_mu_);
            done_job_ = std::move(done);
            has_done_ = true;
        }
        if (hwnd_) PostMessageW(hwnd_, WM_APP_OCR_DONE, 0, 0);
    }
    ocr_.Stop();
}

void LstApp::schedule_ocr_if_ready() {
    if (mode_ == LensMode::Bubble || cfg_.paused || dragging_ || resize_mode_ || animating_) return;
    if (mode_ == LensMode::Fullscreen && !force_analyze_) return;

    DWORD now = GetTickCount();
    if (!force_analyze_ && now - last_move_tick_ < 180) return;
    if (!force_analyze_ && now - last_poll_tick_ < 280) return;
    last_poll_tick_ = now;

    int x = (int)std::round(sx_.pos);
    int y = (int)std::round(sy_.pos);
    int w = (int)std::round(sw_.pos);
    int h = (int)std::round(sh_.pos);

    // periodic excluded app check under lens center
    if (now - last_excl_tick_ > 500 || force_analyze_) {
        last_excl_tick_ = now;
        POINT center{ x + w / 2, y + h / 2 };
        std::string exe = ScreenCapture::GetProcessExeAtPoint(center, hwnd_);
        app_excluded_ = is_process_excluded(cfg_.excluded_apps, exe);
    }
    if (app_excluded_) {
        current_lines_.clear();
        active_gen_++;
        force_analyze_ = false;
        return;
    }

    RoiCaptureData roi;
    if (!capture_.ReadRoi(x, y, w, h, roi)) return;
    dark_bg_ = (roi.mean_luma < 0.46f);

    if (!force_analyze_ && has_last_hash_ && roi.hash == last_ocr_hash_) return;
    last_ocr_hash_ = roi.hash;
    has_last_hash_ = true;
    force_analyze_ = false;

    uint64_t gen = ++active_gen_;
    {
        std::lock_guard<std::mutex> lk(job_mu_);
        pending_job_.generation = gen;
        pending_job_.roi = std::move(roi);
        pending_job_.origin_x = x;
        pending_job_.origin_y = y;
        has_pending_ = true;
    }
    job_cv_.notify_one();
}

void LstApp::on_tick() {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    float dt = (float)(now.QuadPart - last_tick_.QuadPart) / (float)qpc_freq_.QuadPart;
    last_tick_ = now;
    dt = std::clamp(dt, 0.001f, 0.05f);
    anim_phase_ += dt;

    // smooth drag velocity decay for dynamic specular highlight tilt
    drag_vel_x_ *= std::pow(0.08f, dt);
    drag_vel_y_ *= std::pow(0.08f, dt);

    if (animating_) {
        bool a = sx_.step(dt) | sy_.step(dt) | sw_.step(dt) | sh_.step(dt) | sr_.step(dt);
        update_window_rect((int)std::round(sx_.pos), (int)std::round(sy_.pos),
                           std::max(1, (int)std::round(sw_.pos)),
                           std::max(1, (int)std::round(sh_.pos)));
        if (!a) animating_ = false;
    }

    // live dxgi frame update (non-blocking)
    capture_.AcquireFrame(0);
    schedule_ocr_if_ready();

    RenderOverlayState st;
    st.mode = mode_;
    st.material = cfg_.material;
    st.opacity = cfg_.opacity;
    st.refraction = cfg_.refraction;
    st.blur_scale = cfg_.blur_scale;
    st.analyzing = analyzing_.load();
    st.paused = cfg_.paused;
    st.locked = cfg_.locked;
    st.pass_through = cfg_.pass_through;
    st.cloud_active = translator_.UsesCloud();
    st.app_excluded = app_excluded_;
    st.dark_bg = dark_bg_;
    st.drag_vel_x = drag_vel_x_;
    st.drag_vel_y = drag_vel_y_;
    st.anim_phase = anim_phase_;
    st.corner_r = sr_.pos;
    st.status_text = status_text_;
    st.error_text = error_text_;
    st.lines = current_lines_;

    renderer_.Render(
        (int)std::round(sx_.pos), (int)std::round(sy_.pos),
        std::max(1, (int)std::round(sw_.pos)), std::max(1, (int)std::round(sh_.pos)),
        capture_.ScreenWidth() > 0 ? capture_.ScreenWidth() : screen_w_,
        capture_.ScreenHeight() > 0 ? capture_.ScreenHeight() : screen_h_,
        capture_.FullScreenSRV(), st, hover_ctrl_id_, hit_rects_
    );
}

static void add_label(HWND parent, const wchar_t* text, int x, int y, int w, int h) {
    CreateWindowW(L"STATIC", text, WS_CHILD | WS_VISIBLE, x, y, w, h, parent, nullptr, nullptr, nullptr);
}

void LstApp::toggle_settings_window() {
    if (settings_hwnd_ && IsWindow(settings_hwnd_)) {
        DestroyWindow(settings_hwnd_);
        settings_hwnd_ = nullptr;
        return;
    }
    key_cleared_ = false;
    int sw = 380, sh = 460;
    int px = std::clamp((int)sx_.pos + (int)sw_.pos + 12, 20, std::max(20, screen_w_ - sw - 20));
    int py = std::clamp((int)sy_.pos, 20, std::max(20, screen_h_ - sh - 20));

    settings_hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        L"LSTSettingsWindow", L"LST Settings",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        px, py, sw, sh, nullptr, nullptr, hinst_, nullptr
    );
    if (!settings_hwnd_) return;

    int y = 14;
    add_label(settings_hwnd_, L"Material Preset:", 16, y + 3, 120, 20);
    cb_mat_ = CreateWindowW(L"COMBOBOX", nullptr, WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
                            145, y, 205, 120, settings_hwnd_, nullptr, hinst_, nullptr);
    SendMessageW(cb_mat_, CB_ADDSTRING, 0, (LPARAM)L"Thin (Clear)");
    SendMessageW(cb_mat_, CB_ADDSTRING, 0, (LPARAM)L"Regular (Frosted)");
    SendMessageW(cb_mat_, CB_ADDSTRING, 0, (LPARAM)L"Thick (Deep)");
    SendMessageW(cb_mat_, CB_SETCURSEL, (int)cfg_.material, 0);
    y += 34;

    add_label(settings_hwnd_, L"Opacity:", 16, y + 4, 120, 20);
    tb_opa_ = CreateWindowW(TRACKBAR_CLASSW, nullptr, WS_CHILD | WS_VISIBLE | TBS_AUTOTICKS,
                            145, y, 205, 28, settings_hwnd_, nullptr, hinst_, nullptr);
    SendMessageW(tb_opa_, TBM_SETRANGE, TRUE, MAKELPARAM(40, 100));
    SendMessageW(tb_opa_, TBM_SETPOS, TRUE, (int)(cfg_.opacity * 100));
    y += 32;

    add_label(settings_hwnd_, L"Refraction:", 16, y + 4, 120, 20);
    tb_ref_ = CreateWindowW(TRACKBAR_CLASSW, nullptr, WS_CHILD | WS_VISIBLE | TBS_AUTOTICKS,
                            145, y, 205, 28, settings_hwnd_, nullptr, hinst_, nullptr);
    SendMessageW(tb_ref_, TBM_SETRANGE, TRUE, MAKELPARAM(0, 200));
    SendMessageW(tb_ref_, TBM_SETPOS, TRUE, (int)(cfg_.refraction * 100));
    y += 32;

    add_label(settings_hwnd_, L"Blur Intensity:", 16, y + 4, 120, 20);
    tb_blur_ = CreateWindowW(TRACKBAR_CLASSW, nullptr, WS_CHILD | WS_VISIBLE | TBS_AUTOTICKS,
                             145, y, 205, 28, settings_hwnd_, nullptr, hinst_, nullptr);
    SendMessageW(tb_blur_, TBM_SETRANGE, TRUE, MAKELPARAM(25, 200));
    SendMessageW(tb_blur_, TBM_SETPOS, TRUE, (int)(cfg_.blur_scale * 100));
    y += 38;

    chk_cloud_ = CreateWindowW(L"BUTTON", L"Allow sending OCR text to cloud API (opt-in)",
                               WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                               16, y, 335, 22, settings_hwnd_, (HMENU)SC_CLOUD_CHK, hinst_, nullptr);
    SendMessageW(chk_cloud_, BM_SETCHECK, cfg_.cloud_authorized ? BST_CHECKED : BST_UNCHECKED, 0);
    y += 28;

    add_label(settings_hwnd_, L"Provider:", 16, y + 3, 120, 20);
    cb_prov_ = CreateWindowW(L"COMBOBOX", nullptr, WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
                             145, y, 205, 140, settings_hwnd_, (HMENU)SC_PROV_CB, hinst_, nullptr);
    SendMessageW(cb_prov_, CB_ADDSTRING, 0, (LPARAM)L"Disabled (Local OCR only)");
    SendMessageW(cb_prov_, CB_ADDSTRING, 0, (LPARAM)L"OpenAI-Compatible HTTPS");
    SendMessageW(cb_prov_, CB_ADDSTRING, 0, (LPARAM)L"Gemini REST API");
    SendMessageW(cb_prov_, CB_ADDSTRING, 0, (LPARAM)L"DeepL REST API");
    SendMessageW(cb_prov_, CB_SETCURSEL, (int)cfg_.provider, 0);
    y += 34;

    add_label(settings_hwnd_, L"Endpoint URL:", 16, y + 3, 120, 20);
    ed_url_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", utf8_to_wide(cfg_.api_endpoint).c_str(),
                              WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                              145, y, 205, 22, settings_hwnd_, nullptr, hinst_, nullptr);
    y += 30;

    add_label(settings_hwnd_, L"Model:", 16, y + 3, 120, 20);
    ed_model_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", utf8_to_wide(cfg_.api_model).c_str(),
                                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                145, y, 205, 22, settings_hwnd_, nullptr, hinst_, nullptr);
    y += 30;

    add_label(settings_hwnd_, cfg_.api_key_dpapi_hex.empty() ? L"API Key (DPAPI):" : L"API Key (saved):",
              16, y + 3, 120, 20);
    ed_key_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                              WS_CHILD | WS_VISIBLE | ES_PASSWORD | ES_AUTOHSCROLL,
                              145, y, 145, 22, settings_hwnd_, nullptr, hinst_, nullptr);
    CreateWindowW(L"BUTTON", L"Clear", WS_CHILD | WS_VISIBLE,
                  296, y, 54, 22, settings_hwnd_, (HMENU)SC_CLEAR_KEY, hinst_, nullptr);
    y += 30;

    add_label(settings_hwnd_, L"Excluded apps:", 16, y + 3, 120, 20);
    ed_excl_ = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", utf8_to_wide(cfg_.excluded_apps).c_str(),
                               WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                               145, y, 205, 22, settings_hwnd_, nullptr, hinst_, nullptr);
    y += 34;

    add_label(settings_hwnd_, L"P1 scope: EN OCR → VI output. Hotkeys: Alt+L/F/T/K/P/S/R",
              16, y, 338, 22);
    y += 32;

    CreateWindowW(L"BUTTON", L"Save changes", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                  145, y, 110, 28, settings_hwnd_, (HMENU)SC_SAVE, hinst_, nullptr);
    CreateWindowW(L"BUTTON", L"Close", WS_CHILD | WS_VISIBLE,
                  262, y, 88, 28, settings_hwnd_, (HMENU)SC_CANCEL, hinst_, nullptr);
}

static std::string read_edit_utf8(HWND ed) {
    int len = GetWindowTextLengthW(ed);
    if (len <= 0) return {};
    std::wstring w(len + 1, L'\0');
    GetWindowTextW(ed, w.data(), len + 1);
    w.resize(len);
    return wide_to_utf8(w);
}

void LstApp::save_settings_from_ui() {
    if (!settings_hwnd_) return;
    cfg_.material = (MaterialPreset)std::clamp((int)SendMessageW(cb_mat_, CB_GETCURSEL, 0, 0), 0, 2);
    cfg_.opacity = SendMessageW(tb_opa_, TBM_GETPOS, 0, 0) / 100.0f;
    cfg_.refraction = SendMessageW(tb_ref_, TBM_GETPOS, 0, 0) / 100.0f;
    cfg_.blur_scale = SendMessageW(tb_blur_, TBM_GETPOS, 0, 0) / 100.0f;
    cfg_.cloud_authorized = (SendMessageW(chk_cloud_, BM_GETCHECK, 0, 0) == BST_CHECKED);
    cfg_.provider = (CloudProviderKind)std::clamp((int)SendMessageW(cb_prov_, CB_GETCURSEL, 0, 0), 0, 3);
    cfg_.api_endpoint = read_edit_utf8(ed_url_);
    cfg_.api_model = read_edit_utf8(ed_model_);
    cfg_.excluded_apps = read_edit_utf8(ed_excl_);
    if (key_cleared_) {
        cfg_.api_key_dpapi_hex.clear();
    } else {
        std::string new_key = read_edit_utf8(ed_key_);
        if (!new_key.empty()) set_encrypted_api_key(cfg_, new_key);
    }
    save_config(cfg_);
    translator_.Configure(cfg_);
    force_analyze_ = true;
    error_text_.clear();
}

LRESULT LstApp::HandleSettingsProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COMMAND) {
        int id = LOWORD(wp);
        if (id == SC_SAVE) {
            save_settings_from_ui();
            DestroyWindow(hwnd);
            settings_hwnd_ = nullptr;
            return 0;
        }
        if (id == SC_CANCEL) {
            DestroyWindow(hwnd);
            settings_hwnd_ = nullptr;
            return 0;
        }
        if (id == SC_CLEAR_KEY) {
            key_cleared_ = true;
            SetWindowTextW(ed_key_, L"");
            return 0;
        }
    }
    if (msg == WM_CLOSE) {
        DestroyWindow(hwnd);
        settings_hwnd_ = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT LstApp::HandleWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_TIMER:
            if (wp == kTimerId) on_tick();
            return 0;

        case WM_APP_OCR_DONE: {
            CompletedOcrJob done;
            {
                std::lock_guard<std::mutex> lk(done_mu_);
                if (!has_done_) return 0;
                done = std::move(done_job_);
                has_done_ = false;
            }
            if (done.generation != active_gen_.load()) return 0;
            if (!done.ok) {
                error_text_ = done.error;
            } else {
                error_text_.clear();
                current_lines_ = std::move(done.lines);
                if (!done.status.empty()) status_text_ = done.status;
                else if (done.cloud_disabled) status_text_ = L"Local OCR preview · Cloud off";
            }
            return 0;
        }

        case WM_HOTKEY:
            switch (wp) {
                case HK_LENS: set_mode(mode_ == LensMode::Bubble ? LensMode::Lens : LensMode::Bubble); break;
                case HK_FULL: set_mode(mode_ == LensMode::Fullscreen ? LensMode::Lens : LensMode::Fullscreen); break;
                case HK_PASS: apply_click_through(!cfg_.pass_through); break;
                case HK_LOCK: cfg_.locked = !cfg_.locked; break;
                case HK_PAUSE: cfg_.paused = !cfg_.paused; if (!cfg_.paused) force_analyze_ = true; break;
                case HK_SETTINGS: toggle_settings_window(); break;
                case HK_REFRESH: force_analyze_ = true; break;
                case HK_ESC_FULL: if (mode_ == LensMode::Fullscreen) set_mode(LensMode::Lens); break;
                case HK_QUIT: running_ = false; PostQuitMessage(0); break;
            }
            return 0;

        case WM_APP_TRAY:
            if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) show_tray_menu();
            else if (lp == WM_LBUTTONDBLCLK) set_mode(LensMode::Lens);
            return 0;

        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case TM_LENS: set_mode(LensMode::Lens); break;
                case TM_FULL: set_mode(mode_ == LensMode::Fullscreen ? LensMode::Lens : LensMode::Fullscreen); break;
                case TM_BUBBLE: set_mode(LensMode::Bubble); break;
                case TM_PASS: apply_click_through(!cfg_.pass_through); break;
                case TM_LOCK: cfg_.locked = !cfg_.locked; break;
                case TM_PAUSE: cfg_.paused = !cfg_.paused; if (!cfg_.paused) force_analyze_ = true; break;
                case TM_SETTINGS: toggle_settings_window(); break;
                case TM_QUIT: running_ = false; PostQuitMessage(0); break;
            }
            return 0;

        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                if (mode_ == LensMode::Fullscreen) set_mode(LensMode::Lens);
                else if (mode_ == LensMode::Lens) set_mode(LensMode::Bubble);
                return 0;
            }
            break;

        case WM_LBUTTONDBLCLK: {
            int hit = hit_test_ctrl(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            if (hit == kCtrlDrag && mode_ != LensMode::Bubble && !cfg_.locked) {
                set_mode(mode_ == LensMode::Fullscreen ? LensMode::Lens : LensMode::Fullscreen);
            }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            int hit = hit_test_ctrl(mx, my);
            if (hit >= kCtrlBubble && hit <= kCtrlClose) {
                handle_control_click(hit);
                return 0;
            }
            if (cfg_.locked) return 0;
            SetCapture(hwnd);
            GetCursorPos(&drag_start_pt_);
            GetWindowRect(hwnd, &drag_start_rc_);
            moved_during_drag_ = false;
            if (hit >= kCtrlResizeBR && hit <= kCtrlResizeTL) {
                resize_mode_ = hit;
            } else {
                dragging_ = true;
            }
            return 0;
        }

        case WM_MOUSEMOVE: {
            int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
            if (dragging_ || resize_mode_) {
                POINT pt{}; GetCursorPos(&pt);
                int dx = pt.x - drag_start_pt_.x;
                int dy = pt.y - drag_start_pt_.y;
                if (abs(dx) > 3 || abs(dy) > 3) moved_during_drag_ = true;

                int nx = drag_start_rc_.left;
                int ny = drag_start_rc_.top;
                int nw = drag_start_rc_.right - drag_start_rc_.left;
                int nh = drag_start_rc_.bottom - drag_start_rc_.top;

                if (dragging_) {
                    nx += dx; ny += dy;
                    drag_vel_x_ = (float)(nx - last_win_x_);
                    drag_vel_y_ = (float)(ny - last_win_y_);
                } else {
                    if (resize_mode_ == kCtrlResizeBR || resize_mode_ == kCtrlResizeTR) nw = std::max(kMinLensW, nw + dx);
                    if (resize_mode_ == kCtrlResizeBL || resize_mode_ == kCtrlResizeTL) {
                        int tw = std::max(kMinLensW, nw - dx);
                        nx += (nw - tw); nw = tw;
                    }
                    if (resize_mode_ == kCtrlResizeBR || resize_mode_ == kCtrlResizeBL) nh = std::max(kMinLensH, nh + dy);
                    if (resize_mode_ == kCtrlResizeTR || resize_mode_ == kCtrlResizeTL) {
                        int th = std::max(kMinLensH, nh - dy);
                        ny += (nh - th); nh = th;
                    }
                }
                nx = std::clamp(nx, 0, std::max(0, screen_w_ - nw));
                ny = std::clamp(ny, 0, std::max(0, screen_h_ - nh));
                sx_.snap((float)nx); sy_.snap((float)ny);
                sw_.snap((float)nw); sh_.snap((float)nh);
                update_window_rect(nx, ny, nw, nh);
                last_move_tick_ = GetTickCount();
                // clear stale translations while moving
                if (moved_during_drag_) { active_gen_++; current_lines_.clear(); }
                return 0;
            }
            hover_ctrl_id_ = hit_test_ctrl(mx, my);
            return 0;
        }

        case WM_SETCURSOR: {
            LPCWSTR cid = IDC_ARROW;
            if (hover_ctrl_id_ == kCtrlResizeBR || hover_ctrl_id_ == kCtrlResizeTL) cid = IDC_SIZENWSE;
            else if (hover_ctrl_id_ == kCtrlResizeBL || hover_ctrl_id_ == kCtrlResizeTR) cid = IDC_SIZENESW;
            else if (hover_ctrl_id_ >= kCtrlBubble && hover_ctrl_id_ <= kCtrlClose) cid = IDC_HAND;
            else if (hover_ctrl_id_ == kCtrlDrag && !cfg_.locked) cid = IDC_SIZEALL;
            SetCursor(LoadCursorW(nullptr, cid));
            return TRUE;
        }

        case WM_LBUTTONUP: {
            if (dragging_ || resize_mode_) {
                bool was_bubble_click = (dragging_ && mode_ == LensMode::Bubble && !moved_during_drag_);
                dragging_ = false;
                resize_mode_ = 0;
                ReleaseCapture();
                if (was_bubble_click) {
                    set_mode(LensMode::Lens);
                } else {
                    if (mode_ == LensMode::Lens) {
                        cfg_.lens_x = (int)sx_.pos; cfg_.lens_y = (int)sy_.pos;
                        cfg_.lens_w = (int)sw_.pos; cfg_.lens_h = (int)sh_.pos;
                    } else if (mode_ == LensMode::Bubble) {
                        cfg_.bubble_x = (int)sx_.pos; cfg_.bubble_y = (int)sy_.pos;
                    }
                    force_analyze_ = true;
                    last_move_tick_ = GetTickCount();
                }
            }
            return 0;
        }

        case WM_DISPLAYCHANGE:
            screen_w_ = LOWORD(lp);
            screen_h_ = HIWORD(lp);
            capture_.Init(renderer_.Device(), renderer_.Context());
            return 0;

        case WM_DESTROY:
            running_ = false;
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int LstApp::Run() {
    MSG msg{};
    while (running_ && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

void LstApp::Shutdown() {
    if (!hwnd_ && !worker_.joinable()) return;
    if (hwnd_) {
        KillTimer(hwnd_, kTimerId);
        unregister_hotkeys();
        remove_tray();
    }
    save_config(cfg_);
    {
        std::lock_guard<std::mutex> lk(job_mu_);
        worker_stop_ = true;
    }
    job_cv_.notify_all();
    if (worker_.joinable()) worker_.join();
    if (settings_hwnd_) { DestroyWindow(settings_hwnd_); settings_hwnd_ = nullptr; }
    if (pass_pill_hwnd_) { DestroyWindow(pass_pill_hwnd_); pass_pill_hwnd_ = nullptr; }
    capture_.Shutdown();
    renderer_.Shutdown();
    if (hwnd_) { DestroyWindow(hwnd_); hwnd_ = nullptr; }
}

} // namespace lst
