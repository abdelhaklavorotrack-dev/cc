#pragma once

// =====================================================================================
//  NOVA PRISM :: nova::gameplay::actor :: Localization String Tables (.nova.loc.json)
//  Centralized string table for HUD, menus, Actor Graph SetUiText, Cutscene Subtitles,
//  and Lua scripts (nova.loc("key") / @key syntax).
// =====================================================================================

#include "nova/core/types.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace nova::gameplay::actor {

class LocalizationTable {
public:
    u32 version = 1u;
    std::string active_locale{"en"};
    std::string fallback_locale{"en"};
    std::vector<std::string> locales{"en", "ar", "fr", "es"};
    // key -> (locale_code -> translated_text)
    std::map<std::string, std::map<std::string, std::string>, std::less<>> entries{};

    LocalizationTable();

    void seed_defaults();
    void ensure_locale(std::string_view code);
    void set_locale(std::string_view code);
    [[nodiscard]] const std::string& locale() const noexcept { return active_locale; }

    void set_text(std::string_view key, std::string_view locale_code, std::string_view text);
    void remove_key(std::string_view key);

    // Exact key lookup with fallback_locale -> any available -> key itself.
    [[nodiscard]] std::string lookup(std::string_view key) const;
    [[nodiscard]] std::string lookup_for(std::string_view key, std::string_view locale_code) const;

    // Smart inline resolver: "@key" or "loc:key" -> lookup(key); plain text -> unchanged.
    [[nodiscard]] std::string resolve(std::string_view text) const;
};

[[nodiscard]] bool save_loc_table(const std::filesystem::path& path, const LocalizationTable& tbl, std::string* out_err = nullptr);
[[nodiscard]] bool load_loc_table(const std::filesystem::path& path, LocalizationTable& out_tbl, std::string* out_err = nullptr);

} // namespace nova::gameplay::actor
