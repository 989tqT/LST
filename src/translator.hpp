#pragma once
#include "types.hpp"
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace lst {

// decoupled translation provider interface
class TranslationProvider {
public:
    virtual TranslationResult Translate(const TranslationRequest& request) = 0;
    virtual const char* Name() const = 0;
    virtual bool UsesCloud() const = 0;
    virtual ~TranslationProvider() = default;
};

// default local preview provider (no network traffic)
class NullLocalPreviewProvider final : public TranslationProvider {
public:
    TranslationResult Translate(const TranslationRequest& request) override;
    const char* Name() const override { return "Local Preview (Cloud Off)"; }
    bool UsesCloud() const override { return false; }
};

// bounded lru cache wrapper + explicit authorization gate
class CachedTranslator {
public:
    CachedTranslator();
    void Configure(const AppConfig& cfg);
    TranslationResult Translate(const TranslationRequest& request);
    void ClearCache();
    bool UsesCloud() const;
    std::string ProviderName() const;

private:
    std::mutex mu_;
    std::unique_ptr<TranslationProvider> provider_;
    size_t max_entries_ = 128;
    std::list<std::pair<std::string, std::wstring>> lru_;
    std::unordered_map<std::string, decltype(lru_)::iterator> idx_;

    std::string make_key(const TranslationRequest& req, const std::wstring& line) const;
    bool cache_get(const std::string& key, std::wstring& out);
    void cache_put(const std::string& key, const std::wstring& val);
};

// exposed minimal json helpers shared with tests/ocr
std::string json_escape(const std::string& s);
bool json_extract_string(const std::string& json, size_t start_pos, std::string& out, size_t& end_pos);

} // namespace lst
