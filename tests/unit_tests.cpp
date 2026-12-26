#include "settings.hpp"
#include "translator.hpp"
#include "ocr_engine.hpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>

static std::wstring write_temp_ps1(const char* name, const char* body) {
    wchar_t tmp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tmp);
    std::wstring path = std::wstring(tmp) + lst::utf8_to_wide(name);
    std::ofstream f(lst::wide_to_utf8(path).c_str(), std::ios::trunc);
    f << body;
    return path;
}

static void test_ocr_lifecycle() {
    lst::OcrEngine eng;

    // 0. reject malformed lang tag before spawning child process
    bool ok0 = eng.Start("en-US; whoami", L"", 1000);
    assert(!ok0 && !eng.IsReady() && !eng.HasActiveProcess());
    printf("OCR_TEST_BAD_LANG_TAG=PASS\n");

    // 1. child exits before READY -> fail fast (<3000ms vs 4000ms timeout), clean handles
    std::wstring exit_ps = write_temp_ps1("lst_test_exit.ps1", "exit 1\n");
    auto t0 = std::chrono::steady_clock::now();
    bool ok1 = eng.Start("en-US", exit_ps, 4000);
    auto dt1 = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    DeleteFileW(exit_ps.c_str());
    assert(!ok1);
    assert(!eng.IsReady());
    assert(!eng.HasActiveProcess());
    assert(dt1 < 3000);
    printf("OCR_TEST_EARLY_EXIT=PASS (%lldms < 3000ms)\n", (long long)dt1);

    // 2. child hangs during init -> timeout, terminate, clean handles
    std::wstring hang_ps = write_temp_ps1("lst_test_hang.ps1", "Start-Sleep -Seconds 15\n");
    auto t1 = std::chrono::steady_clock::now();
    bool ok2 = eng.Start("en-US", hang_ps, 900);
    auto dt2 = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t1).count();
    DeleteFileW(hang_ps.c_str());
    assert(!ok2);
    assert(!eng.IsReady());
    assert(!eng.HasActiveProcess());
    assert(dt2 < 5000);
    printf("OCR_TEST_INIT_HANG=PASS (%lldms)\n", (long long)dt2);

    // 3. child emits output indefinitely without newline -> exact buffer-limit error + cleanup
    std::wstring flood_ps = write_temp_ps1("lst_test_flood.ps1",
        "[Console]::Out.WriteLine('{\"ready\":true,\"lang\":\"en-US\"}')\n"
        "[Console]::Out.Flush()\n"
        "$null = [Console]::In.ReadLine()\n"
        "$chunk = 'A' * 65536\n"
        "while ($true) { [Console]::Out.Write($chunk); [Console]::Out.Flush() }\n"
    );
    bool ok3 = eng.Start("en-US", flood_ps, 4000);
    assert(ok3 && eng.IsReady());
    uint8_t dummy[16]{};
    lst::OcrResult r3 = eng.RecognizeBgra(dummy, 2, 2);
    DeleteFileW(flood_ps.c_str());
    assert(!r3.ok);
    assert(r3.error == "ocr_output_limit_exceeded");
    assert(!eng.IsReady());
    assert(!eng.HasActiveProcess());
    printf("OCR_TEST_FLOOD_CAP=PASS ERROR=%s WORKER_ACTIVE=false\n", r3.error.c_str());
}

int main() {
    // dpapi round-trip and malformed input rejection
    std::string enc = lst::dpapi_encrypt_to_hex("sk-test-secret-12345");
    assert(!enc.empty());
    assert(enc.find("sk-test") == std::string::npos);
    assert(lst::dpapi_decrypt_from_hex(enc) == "sk-test-secret-12345");
    assert(lst::dpapi_decrypt_from_hex("zz-bad-hex").empty());
    assert(lst::dpapi_decrypt_from_hex("abc").empty());

    // case-insensitive process exclusion matcher
    assert(lst::is_process_excluded("keepass.exe, 1password.exe", "KeePass.EXE"));
    assert(lst::is_process_excluded("keepass.exe, 1password.exe", "1password.exe"));
    assert(!lst::is_process_excluded("keepass.exe, 1password.exe", "notepad.exe"));
    assert(!lst::is_process_excluded("", "keepass.exe"));

    // json escape/unescape including quotes, backslash, newline, utf-8
    std::string orig = "a\"b\\c\nd\tTiếng Việt";
    std::string esc = lst::json_escape(orig);
    std::string dec;
    size_t end_pos = 0;
    assert(lst::json_extract_string("\"" + esc + "\"", 0, dec, end_pos));
    assert(dec == orig);

    // unicode escape decode (latin + vietnamese)
    assert(lst::json_extract_string("\"Xin ch\\u00e0o\"", 0, dec, end_pos));
    assert(dec == "Xin chào");

    // cloud translation strictly off by default
    lst::AppConfig cfg;
    assert(!cfg.cloud_authorized);
    assert(cfg.provider == lst::CloudProviderKind::Disabled);
    lst::CachedTranslator tr;
    tr.Configure(cfg);
    assert(!tr.UsesCloud());
    lst::TranslationRequest req;
    req.lines = { L"Display Settings" };
    lst::TranslationResult r = tr.Translate(req);
    assert(r.ok && r.cloud_disabled && r.lines.size() == 1 && r.lines[0] == L"Display Settings");

    // ocr subprocess lifecycle failure simulation
    test_ocr_lifecycle();

    printf("UNIT_TESTS=PASS\n");
    return 0;
}
