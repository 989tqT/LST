#include "settings.hpp"
#include <wincrypt.h>
#include <shlobj.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <vector>

namespace lst {

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    }
    return s;
}

static std::string bytes_to_hex(const uint8_t* data, size_t len) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0xF]);
        out.push_back(kHex[data[i] & 0xF]);
    }
    return out;
}

static bool hex_to_bytes(const std::string& hex, std::vector<uint8_t>& out) {
    if (hex.empty() || (hex.size() & 1) != 0) return false;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    out.clear();
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2) {
        int hi = nib(hex[i]);
        int lo = nib(hex[i + 1]);
        if (hi < 0 || lo < 0) return false;
        out.push_back((uint8_t)((hi << 4) | lo));
    }
    return true;
}

std::string dpapi_encrypt_to_hex(const std::string& plaintext) {
    if (plaintext.empty()) return {};
    DATA_BLOB in_blob{};
    in_blob.pbData = (BYTE*)plaintext.data();
    in_blob.cbData = (DWORD)plaintext.size();
    DATA_BLOB out_blob{};
    if (!CryptProtectData(&in_blob, L"LST-API-Key", nullptr, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
        return {};
    }
    std::string hex = bytes_to_hex(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    return hex;
}

std::string dpapi_decrypt_from_hex(const std::string& hex) {
    std::vector<uint8_t> raw;
    if (!hex_to_bytes(hex, raw)) return {};
    DATA_BLOB in_blob{};
    in_blob.pbData = raw.data();
    in_blob.cbData = (DWORD)raw.size();
    DATA_BLOB out_blob{};
    if (!CryptUnprotectData(&in_blob, nullptr, nullptr, nullptr, nullptr,
                            CRYPTPROTECT_UI_FORBIDDEN, &out_blob)) {
        return {};
    }
    std::string plain((const char*)out_blob.pbData, out_blob.cbData);
    SecureZeroMemory(out_blob.pbData, out_blob.cbData);
    LocalFree(out_blob.pbData);
    return plain;
}

std::string get_decrypted_api_key(const AppConfig& cfg) {
    if (cfg.api_key_dpapi_hex.empty()) return {};
    return dpapi_decrypt_from_hex(cfg.api_key_dpapi_hex);
}

void set_encrypted_api_key(AppConfig& cfg, const std::string& plaintext_key) {
    if (plaintext_key.empty()) {
        cfg.api_key_dpapi_hex.clear();
        return;
    }
    cfg.api_key_dpapi_hex = dpapi_encrypt_to_hex(plaintext_key);
}

std::wstring get_config_path() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? std::wstring(buf) : L".";
    dir += L"\\LST";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\config.ini";
}

static std::string trim(std::string s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

bool load_config(AppConfig& cfg) {
    std::ifstream f(wide_to_utf8(get_config_path()).c_str());
    if (!f.is_open()) return false;
    std::string line;
    int count = 0;
    while (std::getline(f, line) && count < 128) {
        ++count;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq));
        std::string v = trim(line.substr(eq + 1));
        if (k == "lens_x") cfg.lens_x = atoi(v.c_str());
        else if (k == "lens_y") cfg.lens_y = atoi(v.c_str());
        else if (k == "lens_w") cfg.lens_w = std::max(kMinLensW, atoi(v.c_str()));
        else if (k == "lens_h") cfg.lens_h = std::max(kMinLensH, atoi(v.c_str()));
        else if (k == "bubble_x") cfg.bubble_x = atoi(v.c_str());
        else if (k == "bubble_y") cfg.bubble_y = atoi(v.c_str());
        else if (k == "material") cfg.material = (MaterialPreset)std::clamp(atoi(v.c_str()), 0, 2);
        else if (k == "opacity") cfg.opacity = std::clamp((float)atof(v.c_str()), 0.35f, 1.0f);
        else if (k == "refraction") cfg.refraction = std::clamp((float)atof(v.c_str()), 0.0f, 2.0f);
        else if (k == "blur_scale") cfg.blur_scale = std::clamp((float)atof(v.c_str()), 0.25f, 2.0f);
        else if (k == "source_lang") cfg.source_lang = v;
        else if (k == "target_lang") cfg.target_lang = v;
        else if (k == "cloud_authorized") cfg.cloud_authorized = (v == "1");
        else if (k == "provider") cfg.provider = (CloudProviderKind)std::clamp(atoi(v.c_str()), 0, 3);
        else if (k == "api_endpoint") cfg.api_endpoint = v;
        else if (k == "api_model") cfg.api_model = v;
        else if (k == "api_key_dpapi_hex") cfg.api_key_dpapi_hex = v;
        else if (k == "excluded_apps") cfg.excluded_apps = v;
    }
    return true;
}

bool save_config(const AppConfig& cfg) {
    std::wstring path = get_config_path();
    std::ofstream f(wide_to_utf8(path).c_str(), std::ios::trunc);
    if (!f.is_open()) return false;
    f << "lens_x=" << cfg.lens_x << "\n";
    f << "lens_y=" << cfg.lens_y << "\n";
    f << "lens_w=" << cfg.lens_w << "\n";
    f << "lens_h=" << cfg.lens_h << "\n";
    f << "bubble_x=" << cfg.bubble_x << "\n";
    f << "bubble_y=" << cfg.bubble_y << "\n";
    f << "material=" << (int)cfg.material << "\n";
    f << "opacity=" << cfg.opacity << "\n";
    f << "refraction=" << cfg.refraction << "\n";
    f << "blur_scale=" << cfg.blur_scale << "\n";
    f << "source_lang=" << cfg.source_lang << "\n";
    f << "target_lang=" << cfg.target_lang << "\n";
    f << "cloud_authorized=" << (cfg.cloud_authorized ? "1" : "0") << "\n";
    f << "provider=" << (int)cfg.provider << "\n";
    f << "api_endpoint=" << cfg.api_endpoint << "\n";
    f << "api_model=" << cfg.api_model << "\n";
    f << "api_key_dpapi_hex=" << cfg.api_key_dpapi_hex << "\n";
    f << "excluded_apps=" << cfg.excluded_apps << "\n";
    return true;
}

bool is_process_excluded(const std::string& excluded_csv, const std::string& exe_name) {
    if (excluded_csv.empty() || exe_name.empty()) return false;
    std::string target = to_lower_ascii(exe_name);
    std::stringstream ss(excluded_csv);
    std::string item;
    int guard = 0;
    while (std::getline(ss, item, ',') && guard < 128) {
        ++guard;
        item = to_lower_ascii(trim(item));
        if (!item.empty() && item == target) return true;
    }
    return false;
}

} // namespace lst
