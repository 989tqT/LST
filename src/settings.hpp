#pragma once
#include "types.hpp"
#include <string>

namespace lst {

// dpapi encrypt/decrypt scoped to current windows user
std::string dpapi_encrypt_to_hex(const std::string& plaintext);
std::string dpapi_decrypt_from_hex(const std::string& hex);

// appconfig persistence (never stores plaintext api key or captured text)
std::wstring get_config_path();
bool load_config(AppConfig& cfg);
bool save_config(const AppConfig& cfg);

// check if process exe name matches user exclusion list
bool is_process_excluded(const std::string& excluded_csv, const std::string& exe_name);

// simple helper reading decrypted api key in memory only
std::string get_decrypted_api_key(const AppConfig& cfg);
void set_encrypted_api_key(AppConfig& cfg, const std::string& plaintext_key);

} // namespace lst
