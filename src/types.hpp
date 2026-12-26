#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace lst {

enum class LensMode : int {
    Bubble = 0,
    Lens = 1,
    Fullscreen = 2
};

enum class MaterialPreset : int {
    Thin = 0,
    Regular = 1,
    Thick = 2
};

enum class CloudProviderKind : int {
    Disabled = 0,
    OpenAICompat = 1,
    GeminiRest = 2,
    DeepLRest = 3
};

struct RectF {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

struct OcrWord {
    std::wstring text;
    RectF box;
};

struct OcrLine {
    std::wstring text;
    RectF box;
    std::vector<OcrWord> words;
};

struct OcrResult {
    bool ok = false;
    std::wstring full_text;
    std::vector<OcrLine> lines;
    std::string error;
    double elapsed_ms = 0.0;
};

struct TranslatedLine {
    std::wstring original;
    std::wstring translated;
    RectF box;
};

struct TranslationRequest {
    std::vector<std::wstring> lines;
    std::string source_lang = "en";
    std::string target_lang = "vi";
    uint64_t generation = 0;
};

struct TranslationResult {
    bool ok = false;
    bool from_cache = false;
    bool cloud_disabled = false;
    std::vector<std::wstring> lines;
    std::string error;
    double elapsed_ms = 0.0;
};

struct AppConfig {
    // window geometry (physical px)
    int lens_x = 180;
    int lens_y = 180;
    int lens_w = 420;
    int lens_h = 220;
    int bubble_x = 120;
    int bubble_y = 120;

    // visual material
    MaterialPreset material = MaterialPreset::Regular;
    float opacity = 0.88f;
    float refraction = 1.0f;
    float blur_scale = 1.0f;

    // languages
    std::string source_lang = "en";
    std::string target_lang = "vi";

    // interaction flags
    bool paused = false;
    bool locked = false;
    bool pass_through = false;

    // privacy & cloud translation (explicit opt-in)
    bool cloud_authorized = false;
    CloudProviderKind provider = CloudProviderKind::Disabled;
    std::string api_endpoint = "https://api.openai.com/v1/chat/completions";
    std::string api_model = "gpt-4o-mini";
    std::string api_key_dpapi_hex; // encrypted via dpapi current user
    std::string excluded_apps = "keepass.exe,1password.exe,bitwarden.exe";
};

struct RenderOverlayState {
    LensMode mode = LensMode::Lens;
    MaterialPreset material = MaterialPreset::Regular;
    float opacity = 0.88f;
    float refraction = 1.0f;
    float blur_scale = 1.0f;
    bool analyzing = false;
    bool paused = false;
    bool locked = false;
    bool pass_through = false;
    bool cloud_active = false;
    bool app_excluded = false;
    bool dark_bg = false;
    float drag_vel_x = 0.0f;
    float drag_vel_y = 0.0f;
    float anim_phase = 0.0f;
    float corner_r = 26.0f;
    std::wstring status_text;
    std::wstring error_text;
    std::vector<TranslatedLine> lines;
};

struct ControlHitRect {
    int id = 0;
    RectF rect;
};

constexpr int kCtrlDrag = 1;
constexpr int kCtrlBubble = 2;
constexpr int kCtrlFullscreen = 3;
constexpr int kCtrlLock = 4;
constexpr int kCtrlPassThrough = 5;
constexpr int kCtrlSettings = 6;
constexpr int kCtrlPause = 7;
constexpr int kCtrlClose = 8;
constexpr int kCtrlResizeBR = 9;
constexpr int kCtrlResizeBL = 10;
constexpr int kCtrlResizeTR = 11;
constexpr int kCtrlResizeTL = 12;

constexpr int kDefaultLensW = 420;
constexpr int kDefaultLensH = 220;
constexpr int kMinLensW = 240;
constexpr int kMinLensH = 120;
constexpr int kBubbleSize = 58;

std::wstring utf8_to_wide(const std::string& s);
std::string wide_to_utf8(const std::wstring& w);
std::string to_lower_ascii(std::string s);

} // namespace lst
