#pragma once
#include "types.hpp"
#include <mutex>
#include <string>
#include <vector>

namespace lst {

// persistent winrt ocr helper over anonymous pipe (zero disk images)
class OcrEngine {
public:
    OcrEngine();
    ~OcrEngine();

    bool Start(const std::string& lang_tag = "en-US",
               const std::wstring& script_override = L"",
               DWORD init_timeout_ms = 8000);
    void Stop();
    bool IsReady() const { return ready_; }
    bool HasActiveProcess() const { return proc_ != nullptr || stdin_w_ != nullptr || stdout_r_ != nullptr; }
    std::string ActiveLang() const { return active_lang_; }

    OcrResult RecognizeBgra(const uint8_t* bgra, int width, int height);

private:
    enum class ReadLineStatus {
        Ok,
        TimeoutOrDisconnect,
        LimitExceeded
    };
    void stop_locked();
    ReadLineStatus read_line(std::string& out, DWORD timeout_ms);
    bool write_all(const char* data, size_t len);

    std::mutex mu_;
    HANDLE proc_ = nullptr;
    HANDLE stdin_w_ = nullptr;
    HANDLE stdout_r_ = nullptr;
    bool ready_ = false;
    std::string active_lang_;
    std::string read_buf_;
};

} // namespace lst
