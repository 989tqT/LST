#include "translator.hpp"
#include "settings.hpp"
#include <winhttp.h>
#include <chrono>
#include <sstream>
#include <vector>

namespace lst {

static double now_ms_t() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

static void append_utf8_cp(std::string& out, uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back((char)cp);
    } else if (cp <= 0x7FF) {
        out.push_back((char)(0xC0 | ((cp >> 6) & 0x1F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back((char)(0xE0 | ((cp >> 12) & 0x0F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0x10FFFF) {
        out.push_back((char)(0xF0 | ((cp >> 18) & 0x07)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

static int hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_u4(const std::string& s, size_t pos, uint32_t& val) {
    if (pos + 4 > s.size()) return false;
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
        int h = hex_val(s[pos + i]);
        if (h < 0) return false;
        v = (v << 4) | (uint32_t)h;
    }
    val = v;
    return true;
}

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
        }
    }
    return out;
}

bool json_extract_string(const std::string& json, size_t start_pos, std::string& out, size_t& end_pos) {
    if (start_pos >= json.size() || json[start_pos] != '"') return false;
    out.clear();
    size_t i = start_pos + 1;
    while (i < json.size()) {
        char c = json[i++];
        if (c == '"') {
            end_pos = i;
            return true;
        }
        if (c == '\\' && i < json.size()) {
            char e = json[i++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (parse_u4(json, i, cp)) {
                        i += 4;
                        if (cp >= 0xD800 && cp <= 0xDBFF && i + 6 <= json.size() && json[i] == '\\' && json[i + 1] == 'u') {
                            uint32_t low = 0;
                            if (parse_u4(json, i + 2, low) && low >= 0xDC00 && low <= 0xDFFF) {
                                cp = 0x10000 + (((cp - 0xD800) << 10) | (low - 0xDC00));
                                i += 6;
                            }
                        }
                        append_utf8_cp(out, cp);
                    }
                    break;
                }
                default: out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

static bool json_find_key_string(const std::string& json, const std::string& key, size_t from, std::string& val, size_t& after) {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle, from);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + needle.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && (json[pos] == ' ' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) ++pos;
    return json_extract_string(json, pos, val, after);
}

struct HttpResp {
    bool ok = false;
    DWORD status = 0;
    std::string body;
    std::string error;
};

static HttpResp http_post_json(const std::string& url_utf8,
                               const std::string& body,
                               const std::vector<std::wstring>& headers) {
    HttpResp resp;
    std::wstring url = utf8_to_wide(url_utf8);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[1024]{};
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(url.c_str(), (DWORD)url.size(), 0, &uc)) {
        resp.error = "Invalid endpoint URL";
        return resp;
    }
    bool is_https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    bool is_local = (_wcsicmp(host, L"localhost") == 0 || wcscmp(host, L"127.0.0.1") == 0);
    if (!is_https && !is_local) {
        resp.error = "HTTPS required for cloud endpoint";
        return resp;
    }

    HINTERNET ses = WinHttpOpen(L"LST/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) { resp.error = "WinHttpOpen failed"; return resp; }
    WinHttpSetTimeouts(ses, 4000, 4000, 5000, 10000);

    HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
    if (!con) { WinHttpCloseHandle(ses); resp.error = "Connect failed"; return resp; }

    DWORD flags = is_https ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET req = WinHttpOpenRequest(con, L"POST", path, nullptr,
                                       WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!req) {
        WinHttpCloseHandle(con); WinHttpCloseHandle(ses);
        resp.error = "OpenRequest failed";
        return resp;
    }

    std::wstring hdrs = L"Content-Type: application/json\r\n";
    for (const auto& h : headers) hdrs += h + L"\r\n";

    BOOL sent = WinHttpSendRequest(req, hdrs.c_str(), (DWORD)hdrs.size(),
                                   (LPVOID)body.data(), (DWORD)body.size(),
                                   (DWORD)body.size(), 0);
    if (sent && WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, sz = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
        resp.status = status;
        // bounded response read (max 512 kb)
        const size_t max_bytes = 512 * 1024;
        for (int loops = 0; loops < 256; ++loops) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
            if (resp.body.size() + avail > max_bytes) break;
            std::string chunk(avail, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(req, chunk.data(), avail, &read) || read == 0) break;
            chunk.resize(read);
            resp.body += chunk;
        }
        resp.ok = (status >= 200 && status < 300);
        if (!resp.ok) resp.error = "HTTP " + std::to_string(status);
    } else {
        resp.error = "Network error " + std::to_string(GetLastError());
    }

    WinHttpCloseHandle(req);
    WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return resp;
}

static std::vector<std::wstring> split_lines_exact(const std::wstring& s, size_t expected) {
    std::vector<std::wstring> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t nl = s.find(L'\n', start);
        std::wstring part = (nl == std::wstring::npos) ? s.substr(start) : s.substr(start, nl - start);
        if (!part.empty() && part.back() == L'\r') part.pop_back();
        if (!part.empty()) out.push_back(part);
        if (nl == std::wstring::npos) break;
        start = nl + 1;
    }
    if (out.size() == expected) return out;
    if (out.empty()) return std::vector<std::wstring>(expected, s);
    // graceful fallback when model merges/splits lines
    std::vector<std::wstring> aligned(expected);
    for (size_t i = 0; i < expected; ++i) {
        if (i < out.size()) aligned[i] = out[i];
    }
    if (out.size() > expected) {
        for (size_t i = expected; i < out.size(); ++i) {
            aligned.back() += L" " + out[i];
        }
    }
    return aligned;
}

TranslationResult NullLocalPreviewProvider::Translate(const TranslationRequest& req) {
    TranslationResult r;
    r.ok = true;
    r.cloud_disabled = true;
    r.lines = req.lines;
    return r;
}

class OpenAICompatProvider final : public TranslationProvider {
public:
    OpenAICompatProvider(std::string endpoint, std::string model, std::string key)
        : endpoint_(std::move(endpoint)), model_(std::move(model)), key_(std::move(key)) {}

    const char* Name() const override { return "OpenAI-Compatible HTTPS"; }
    bool UsesCloud() const override { return true; }

    TranslationResult Translate(const TranslationRequest& req) override {
        TranslationResult r;
        if (req.lines.empty()) { r.ok = true; return r; }
        double t0 = now_ms_t();
        std::string joined;
        for (size_t i = 0; i < req.lines.size(); ++i) {
            if (i) joined += "\n";
            joined += wide_to_utf8(req.lines[i]);
        }
        std::string sys = "Translate UI/screen text from " + req.source_lang + " to " + req.target_lang +
                          ". Preserve line count strictly (one translated line per input line). Output translation only.";
        std::string body = "{\"model\":\"" + json_escape(model_) +
                           "\",\"temperature\":0.1,\"messages\":[{\"role\":\"system\",\"content\":\"" +
                           json_escape(sys) + "\"},{\"role\":\"user\",\"content\":\"" +
                           json_escape(joined) + "\"}]}";
        std::vector<std::wstring> hdrs;
        if (!key_.empty()) hdrs.push_back(L"Authorization: Bearer " + utf8_to_wide(key_));

        HttpResp hr;
        for (int attempt = 0; attempt < 2; ++attempt) {
            hr = http_post_json(endpoint_, body, hdrs);
            if (hr.ok || (hr.status >= 400 && hr.status < 500)) break;
        }
        r.elapsed_ms = now_ms_t() - t0;
        if (!hr.ok) { r.error = hr.error; return r; }

        size_t choices = hr.body.find("\"choices\"");
        std::string content;
        size_t after = 0;
        if (!json_find_key_string(hr.body, "content", choices == std::string::npos ? 0 : choices, content, after)) {
            r.error = "Malformed provider response";
            return r;
        }
        r.lines = split_lines_exact(utf8_to_wide(content), req.lines.size());
        r.ok = true;
        return r;
    }

private:
    std::string endpoint_;
    std::string model_;
    std::string key_;
};

class GeminiRestProvider final : public TranslationProvider {
public:
    GeminiRestProvider(std::string model, std::string key)
        : model_(std::move(model)), key_(std::move(key)) {}

    const char* Name() const override { return "Gemini REST API"; }
    bool UsesCloud() const override { return true; }

    TranslationResult Translate(const TranslationRequest& req) override {
        TranslationResult r;
        if (req.lines.empty()) { r.ok = true; return r; }
        if (key_.empty()) { r.error = "API key missing"; return r; }
        double t0 = now_ms_t();
        std::string joined;
        for (size_t i = 0; i < req.lines.size(); ++i) {
            if (i) joined += "\n";
            joined += wide_to_utf8(req.lines[i]);
        }
        std::string prompt = "Translate from " + req.source_lang + " to " + req.target_lang +
                             ". Preserve exact line breaks. Output translation only:\n" + joined;
        std::string url = "https://generativelanguage.googleapis.com/v1beta/models/" +
                          (model_.empty() ? "gemini-2.0-flash" : model_) + ":generateContent";
        std::string body = "{\"contents\":[{\"parts\":[{\"text\":\"" + json_escape(prompt) + "\"}]}]}";
        std::vector<std::wstring> hdrs = { L"x-goog-api-key: " + utf8_to_wide(key_) };

        HttpResp hr;
        for (int attempt = 0; attempt < 2; ++attempt) {
            hr = http_post_json(url, body, hdrs);
            if (hr.ok || (hr.status >= 400 && hr.status < 500)) break;
        }
        r.elapsed_ms = now_ms_t() - t0;
        if (!hr.ok) { r.error = hr.error; return r; }

        size_t cand = hr.body.find("\"candidates\"");
        std::string text;
        size_t after = 0;
        if (!json_find_key_string(hr.body, "text", cand == std::string::npos ? 0 : cand, text, after)) {
            r.error = "Malformed Gemini response";
            return r;
        }
        r.lines = split_lines_exact(utf8_to_wide(text), req.lines.size());
        r.ok = true;
        return r;
    }

private:
    std::string model_;
    std::string key_;
};

class DeepLRestProvider final : public TranslationProvider {
public:
    DeepLRestProvider(std::string endpoint, std::string key)
        : endpoint_(std::move(endpoint)), key_(std::move(key)) {}

    const char* Name() const override { return "DeepL REST API"; }
    bool UsesCloud() const override { return true; }

    TranslationResult Translate(const TranslationRequest& req) override {
        TranslationResult r;
        if (req.lines.empty()) { r.ok = true; return r; }
        if (key_.empty()) { r.error = "API key missing"; return r; }
        double t0 = now_ms_t();
        std::string arr = "[";
        for (size_t i = 0; i < req.lines.size(); ++i) {
            if (i) arr += ",";
            arr += "\"" + json_escape(wide_to_utf8(req.lines[i])) + "\"";
        }
        arr += "]";
        std::string tgt = req.target_lang;
        for (char& c : tgt) if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        std::string body = "{\"text\":" + arr + ",\"target_lang\":\"" + json_escape(tgt) + "\"}";
        std::string url = endpoint_.empty() ? "https://api-free.deepl.com/v2/translate" : endpoint_;
        std::vector<std::wstring> hdrs = { L"Authorization: DeepL-Auth-Key " + utf8_to_wide(key_) };

        HttpResp hr = http_post_json(url, body, hdrs);
        r.elapsed_ms = now_ms_t() - t0;
        if (!hr.ok) { r.error = hr.error; return r; }

        size_t pos = hr.body.find("\"translations\"");
        if (pos == std::string::npos) pos = 0;
        for (size_t i = 0; i < req.lines.size(); ++i) {
            std::string val;
            size_t after = 0;
            if (!json_find_key_string(hr.body, "text", pos, val, after)) break;
            r.lines.push_back(utf8_to_wide(val));
            pos = after;
        }
        if (r.lines.size() != req.lines.size()) { r.error = "Malformed DeepL response"; return r; }
        r.ok = true;
        return r;
    }

private:
    std::string endpoint_;
    std::string key_;
};

CachedTranslator::CachedTranslator()
    : provider_(std::make_unique<NullLocalPreviewProvider>()) {}

void CachedTranslator::Configure(const AppConfig& cfg) {
    std::lock_guard<std::mutex> lk(mu_);
    ClearCache();
    if (!cfg.cloud_authorized || cfg.provider == CloudProviderKind::Disabled) {
        provider_ = std::make_unique<NullLocalPreviewProvider>();
        return;
    }
    std::string key = get_decrypted_api_key(cfg);
    switch (cfg.provider) {
        case CloudProviderKind::OpenAICompat:
            provider_ = std::make_unique<OpenAICompatProvider>(cfg.api_endpoint, cfg.api_model, key);
            break;
        case CloudProviderKind::GeminiRest:
            provider_ = std::make_unique<GeminiRestProvider>(cfg.api_model, key);
            break;
        case CloudProviderKind::DeepLRest:
            provider_ = std::make_unique<DeepLRestProvider>(cfg.api_endpoint, key);
            break;
        default:
            provider_ = std::make_unique<NullLocalPreviewProvider>();
            break;
    }
}

bool CachedTranslator::UsesCloud() const {
    return provider_ && provider_->UsesCloud();
}

std::string CachedTranslator::ProviderName() const {
    return provider_ ? provider_->Name() : "None";
}

void CachedTranslator::ClearCache() {
    lru_.clear();
    idx_.clear();
}

std::string CachedTranslator::make_key(const TranslationRequest& req, const std::wstring& line) const {
    return std::string(provider_->Name()) + "|" + req.source_lang + ">" + req.target_lang + "|" + wide_to_utf8(line);
}

bool CachedTranslator::cache_get(const std::string& key, std::wstring& out) {
    auto it = idx_.find(key);
    if (it == idx_.end()) return false;
    lru_.splice(lru_.begin(), lru_, it->second);
    out = it->second->second;
    return true;
}

void CachedTranslator::cache_put(const std::string& key, const std::wstring& val) {
    auto it = idx_.find(key);
    if (it != idx_.end()) {
        it->second->second = val;
        lru_.splice(lru_.begin(), lru_, it->second);
        return;
    }
    if (lru_.size() >= max_entries_) {
        idx_.erase(lru_.back().first);
        lru_.pop_back();
    }
    lru_.emplace_front(key, val);
    idx_[key] = lru_.begin();
}

TranslationResult CachedTranslator::Translate(const TranslationRequest& req) {
    std::lock_guard<std::mutex> lk(mu_);
    TranslationResult out;
    if (req.lines.empty()) { out.ok = true; return out; }
    if (!provider_->UsesCloud()) return provider_->Translate(req);

    out.lines.resize(req.lines.size());
    std::vector<size_t> miss_idx;
    TranslationRequest miss_req;
    miss_req.source_lang = req.source_lang;
    miss_req.target_lang = req.target_lang;
    miss_req.generation = req.generation;

    for (size_t i = 0; i < req.lines.size(); ++i) {
        std::wstring cached;
        if (cache_get(make_key(req, req.lines[i]), cached)) {
            out.lines[i] = std::move(cached);
        } else {
            miss_idx.push_back(i);
            miss_req.lines.push_back(req.lines[i]);
        }
    }
    if (miss_idx.empty()) {
        out.ok = true;
        out.from_cache = true;
        return out;
    }
    TranslationResult res = provider_->Translate(miss_req);
    out.elapsed_ms = res.elapsed_ms;
    if (!res.ok) {
        out.ok = false;
        out.error = res.error;
        return out;
    }
    for (size_t k = 0; k < miss_idx.size() && k < res.lines.size(); ++k) {
        size_t i = miss_idx[k];
        out.lines[i] = res.lines[k];
        cache_put(make_key(req, req.lines[i]), res.lines[k]);
    }
    out.ok = true;
    return out;
}

} // namespace lst
