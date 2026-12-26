#include "ocr_engine.hpp"
#include "translator.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace lst {

static std::string base64_encode(const uint8_t* data, size_t len) {
    static const char tbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = ((uint32_t)data[i]) << 16;
        if (i + 1 < len) v |= ((uint32_t)data[i + 1]) << 8;
        if (i + 2 < len) v |= (uint32_t)data[i + 2];
        out.push_back(tbl[(v >> 18) & 0x3F]);
        out.push_back(tbl[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? tbl[(v >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? tbl[v & 0x3F] : '=');
    }
    return out;
}

static std::wstring get_worker_script_path() {
    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring p(exe);
    size_t sl = p.find_last_of(L"\\/");
    std::wstring dir = (sl == std::wstring::npos) ? L"." : p.substr(0, sl);
    return dir + L"\\ocr_worker.ps1";
}

OcrEngine::OcrEngine() = default;
OcrEngine::~OcrEngine() { Stop(); }

void OcrEngine::stop_locked() {
    ready_ = false;
    active_lang_.clear();
    if (stdin_w_) {
        const char* q = "QUIT\n";
        DWORD wr = 0;
        WriteFile(stdin_w_, q, 5, &wr, nullptr);
        CloseHandle(stdin_w_);
        stdin_w_ = nullptr;
    }
    if (proc_) {
        if (WaitForSingleObject(proc_, 800) != WAIT_OBJECT_0) {
            TerminateProcess(proc_, 0);
            WaitForSingleObject(proc_, 500);
        }
        CloseHandle(proc_);
        proc_ = nullptr;
    }
    if (stdout_r_) {
        CloseHandle(stdout_r_);
        stdout_r_ = nullptr;
    }
    read_buf_.clear();
}

void OcrEngine::Stop() {
    std::lock_guard<std::mutex> lk(mu_);
    stop_locked();
}

static bool is_valid_lang_tag(const std::string& tag) {
    if (tag.empty() || tag.size() > 32) return false;
    for (unsigned char c : tag) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok) return false;
    }
    return true;
}

static std::wstring resolve_system_powershell() {
    wchar_t sys_dir[MAX_PATH]{};
    UINT n = GetSystemDirectoryW(sys_dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    std::wstring path(sys_dir, n);
    if (!path.empty() && path.back() != L'\\') path.push_back(L'\\');
    path += L"WindowsPowerShell\\v1.0\\powershell.exe";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return {};
    return path;
}

bool OcrEngine::Start(const std::string& lang_tag,
                      const std::wstring& script_override,
                      DWORD init_timeout_ms) {
    std::lock_guard<std::mutex> lk(mu_);
    stop_locked();

    if (!is_valid_lang_tag(lang_tag)) return false;

    std::wstring ps_exe = resolve_system_powershell();
    if (ps_exe.empty()) return false;

    std::wstring script = script_override.empty() ? get_worker_script_path() : script_override;
    if (GetFileAttributesW(script.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE in_r = nullptr, in_w = nullptr;
    HANDLE out_r = nullptr, out_w = nullptr;
    if (!CreatePipe(&in_r, &in_w, &sa, 0)) return false;
    if (!CreatePipe(&out_r, &out_w, &sa, 0)) {
        CloseHandle(in_r); CloseHandle(in_w);
        return false;
    }
    SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);

    // restrict inherited handles strictly to child stdin/stdout/stderr pipes
    HANDLE inherit_list[2] = { in_r, out_w };
    SIZE_T attr_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
    std::vector<uint8_t> attr_buf(attr_size);
    auto* attr_list = (LPPROC_THREAD_ATTRIBUTE_LIST)attr_buf.data();
    bool attr_ok = InitializeProcThreadAttributeList(attr_list, 1, 0, &attr_size) == TRUE &&
                   UpdateProcThreadAttribute(attr_list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                             inherit_list, sizeof(inherit_list), nullptr, nullptr) == TRUE;
    if (!attr_ok) {
        DeleteProcThreadAttributeList(attr_list);
        CloseHandle(in_r); CloseHandle(in_w);
        CloseHandle(out_r); CloseHandle(out_w);
        return false;
    }

    STARTUPINFOEXW siex{};
    siex.StartupInfo.cb = sizeof(siex);
    siex.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    siex.StartupInfo.wShowWindow = SW_HIDE;
    siex.StartupInfo.hStdInput = in_r;
    siex.StartupInfo.hStdOutput = out_w;
    siex.StartupInfo.hStdError = out_w;
    siex.lpAttributeList = attr_list;

    std::wstring cmd = L"\"" + ps_exe + L"\" -NoProfile -ExecutionPolicy Bypass -File \"" +
                       script + L"\" -LangTag " + utf8_to_wide(lang_tag);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(ps_exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                             nullptr, nullptr, &siex.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attr_list);
    CloseHandle(in_r);
    CloseHandle(out_w);
    if (!ok) {
        CloseHandle(in_w);
        CloseHandle(out_r);
        return false;
    }
    CloseHandle(pi.hThread);
    proc_ = pi.hProcess;
    stdin_w_ = in_w;
    stdout_r_ = out_r;

    std::string line;
    // wait up to init_timeout_ms for powershell + winrt ready handshake
    DWORD start = GetTickCount();
    while (GetTickCount() - start < init_timeout_ms) {
        DWORD remaining = init_timeout_ms - (GetTickCount() - start);
        DWORD slice = std::min<DWORD>(remaining, 500);
        ReadLineStatus st = read_line(line, slice);
        if (st == ReadLineStatus::LimitExceeded) break;
        if (st != ReadLineStatus::Ok) {
            // fail fast if child exited before ready or pipe broke
            if (WaitForSingleObject(proc_, 0) == WAIT_OBJECT_0) break;
            DWORD avail = 0;
            if (!PeekNamedPipe(stdout_r_, nullptr, 0, nullptr, &avail, nullptr)) break;
            continue;
        }
        if (line.find("\"ready\":true") != std::string::npos) {
            ready_ = true;
            size_t lp = line.find("\"lang\":\"");
            if (lp != std::string::npos) {
                std::string l; size_t e = 0;
                if (json_extract_string(line, lp + 7, l, e)) active_lang_ = l;
            }
            return true;
        }
        if (line.find("\"ok\":false") != std::string::npos) break;
    }
    stop_locked();
    return false;
}

bool OcrEngine::write_all(const char* data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        DWORD chunk = (DWORD)std::min<size_t>(len - sent, 65536);
        DWORD wr = 0;
        if (!WriteFile(stdin_w_, data + sent, chunk, &wr, nullptr) || wr == 0) return false;
        sent += wr;
    }
    return true;
}

OcrEngine::ReadLineStatus OcrEngine::read_line(std::string& out, DWORD timeout_ms) {
    DWORD t0 = GetTickCount();
    while (true) {
        size_t nl = read_buf_.find('\n');
        if (nl != std::string::npos) {
            out = read_buf_.substr(0, nl);
            if (!out.empty() && out.back() == '\r') out.pop_back();
            read_buf_.erase(0, nl + 1);
            return ReadLineStatus::Ok;
        }
        if (GetTickCount() - t0 > timeout_ms) return ReadLineStatus::TimeoutOrDisconnect;
        DWORD avail = 0;
        if (!PeekNamedPipe(stdout_r_, nullptr, 0, nullptr, &avail, nullptr)) {
            return ReadLineStatus::TimeoutOrDisconnect;
        }
        if (avail == 0) {
            Sleep(5);
            continue;
        }
        char tmp[8192];
        DWORD rd = 0;
        if (!ReadFile(stdout_r_, tmp, std::min<DWORD>(avail, sizeof(tmp)), &rd, nullptr) || rd == 0) {
            return ReadLineStatus::TimeoutOrDisconnect;
        }
        // bound pipe buffer against runaway child output
        if (read_buf_.size() + rd > 2 * 1024 * 1024) {
            read_buf_.clear();
            return ReadLineStatus::LimitExceeded;
        }
        read_buf_.append(tmp, rd);
    }
}

static bool parse_number_after(const std::string& json, const char* key, size_t from, size_t limit, double& val) {
    std::string needle = std::string("\"") + key + "\":";
    size_t p = json.find(needle, from);
    if (p == std::string::npos || p >= limit) return false;
    val = strtod(json.c_str() + p + needle.size(), nullptr);
    return true;
}

OcrResult OcrEngine::RecognizeBgra(const uint8_t* bgra, int width, int height) {
    OcrResult res;
    if (!bgra || width <= 0 || height <= 0) { res.error = "empty_image"; return res; }
    std::lock_guard<std::mutex> lk(mu_);
    if (!ready_ || !stdin_w_ || !stdout_r_) { res.error = "ocr_not_ready"; return res; }

    size_t byte_len = (size_t)width * (size_t)height * 4;
    std::string b64 = base64_encode(bgra, byte_len);
    std::string frame = std::to_string(width) + " " + std::to_string(height) + " " + b64 + "\n";
    if (!write_all(frame.data(), frame.size())) {
        stop_locked();
        res.error = "ocr_pipe_write_fail";
        return res;
    }

    std::string line;
    ReadLineStatus st = read_line(line, 6000);
    if (st == ReadLineStatus::LimitExceeded) {
        stop_locked();
        res.error = "ocr_output_limit_exceeded";
        return res;
    }
    if (st != ReadLineStatus::Ok) {
        stop_locked();
        res.error = "ocr_timeout_or_disconnected";
        return res;
    }
    if (line.find("\"ok\":true") == std::string::npos) {
        res.error = "ocr_failed";
        return res;
    }
    double ms = 0;
    if (parse_number_after(line, "ms", 0, line.size(), ms)) res.elapsed_ms = ms;

    size_t tp = line.find("\"text\":");
    if (tp != std::string::npos) {
        std::string txt; size_t e = 0;
        if (json_extract_string(line, tp + 7, txt, e)) res.full_text = utf8_to_wide(txt);
    }

    // parse lines array
    size_t lp = line.find("\"lines\":[");
    if (lp != std::string::npos) {
        size_t pos = lp + 9;
        int guard = 0;
        while (pos < line.size() && guard < 128) {
            ++guard;
            size_t obj_s = line.find('{', pos);
            if (obj_s == std::string::npos) break;
            size_t obj_e = line.find('}', obj_s);
            if (obj_e == std::string::npos) break;
            OcrLine ol;
            size_t key_t = line.find("\"text\":", obj_s);
            if (key_t != std::string::npos && key_t < obj_e) {
                std::string t; size_t end_t = 0;
                if (json_extract_string(line, key_t + 7, t, end_t)) ol.text = utf8_to_wide(t);
            }
            double x = 0, y = 0, w = 0, h = 0;
            parse_number_after(line, "x", obj_s, obj_e, x);
            parse_number_after(line, "y", obj_s, obj_e, y);
            parse_number_after(line, "w", obj_s, obj_e, w);
            parse_number_after(line, "h", obj_s, obj_e, h);
            ol.box = { (float)x, (float)y, (float)w, (float)h };
            if (!ol.text.empty()) res.lines.push_back(std::move(ol));
            pos = obj_e + 1;
        }
    }
    res.ok = true;
    return res;
}

} // namespace lst
