#include "settings.hpp"
#include "translator.hpp"
#include <cassert>
#include <cstdio>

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

    printf("UNIT_TESTS=PASS\n");
    return 0;
}
