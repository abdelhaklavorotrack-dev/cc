#include "nova/gameplay/actor/localization.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>

namespace nova::gameplay::actor {

using json = nlohmann::json;

LocalizationTable::LocalizationTable() {
    seed_defaults();
}

void LocalizationTable::seed_defaults() {
    if (!entries.empty()) return;
    set_text("ui.play",      "en", "Play");
    set_text("ui.play",      "ar", "ابدأ اللعب");
    set_text("ui.play",      "fr", "Jouer");
    set_text("ui.play",      "es", "Jugar");

    set_text("ui.resume",    "en", "Resume");
    set_text("ui.resume",    "ar", "استئناف");
    set_text("ui.resume",    "fr", "Reprendre");
    set_text("ui.resume",    "es", "Reanudar");

    set_text("ui.interact",  "en", "Press [E] to Interact");
    set_text("ui.interact",  "ar", "اضغط [E] للتفاعل");
    set_text("ui.interact",  "fr", "Appuyez sur [E] pour interagir");
    set_text("ui.interact",  "es", "Pulsa [E] para interactuar");

    set_text("ui.victory",   "en", "MISSION COMPLETE");
    set_text("ui.victory",   "ar", "تمت المهمة بنجاح");
    set_text("ui.victory",   "fr", "MISSION ACCOMPLIE");
    set_text("ui.victory",   "es", "MISION CUMPLIDA");

    set_text("ui.gameover",  "en", "GAME OVER");
    set_text("ui.gameover",  "ar", "انتهت اللعبة");
    set_text("ui.gameover",  "fr", "FIN DE PARTIE");
    set_text("ui.gameover",  "es", "FIN DEL JUEGO");

    set_text("sub.intro_01", "en", "Stay sharp. The perimeter is active.");
    set_text("sub.intro_01", "ar", "ابقَ متيقظاً. محيط المنطقة نشط.");
    set_text("sub.intro_01", "fr", "Restez vigilant. Le perimetre est actif.");
    set_text("sub.intro_01", "es", "Mantente alerta. El perimetro esta activo.");
}

void LocalizationTable::ensure_locale(std::string_view code) {
    if (code.empty()) return;
    if (std::find(locales.begin(), locales.end(), code) == locales.end()) {
        locales.emplace_back(code);
    }
}

void LocalizationTable::set_locale(std::string_view code) {
    if (code.empty()) return;
    ensure_locale(code);
    active_locale = std::string(code);
}

void LocalizationTable::set_text(std::string_view key, std::string_view locale_code, std::string_view text) {
    if (key.empty() || locale_code.empty()) return;
    ensure_locale(locale_code);
    auto it = entries.find(key);
    if (it == entries.end()) {
        it = entries.emplace(std::string(key), std::map<std::string, std::string>{}).first;
    }
    it->second[std::string(locale_code)] = std::string(text);
}

void LocalizationTable::remove_key(std::string_view key) {
    const auto it = entries.find(key);
    if (it != entries.end()) entries.erase(it);
}

std::string LocalizationTable::lookup_for(std::string_view key, std::string_view locale_code) const {
    const auto it = entries.find(key);
    if (it == entries.end()) return std::string(key);
    const auto& by_loc = it->second;
    if (const auto lit = by_loc.find(std::string(locale_code)); lit != by_loc.end() && !lit->second.empty()) {
        return lit->second;
    }
    if (const auto fit = by_loc.find(fallback_locale); fit != by_loc.end() && !fit->second.empty()) {
        return fit->second;
    }
    for (const auto& [lc, txt] : by_loc) {
        if (!txt.empty()) return txt;
    }
    return std::string(key);
}

std::string LocalizationTable::lookup(std::string_view key) const {
    return lookup_for(key, active_locale);
}

std::string LocalizationTable::resolve(std::string_view text) const {
    if (text.size() > 1u && text[0] == '@') {
        return lookup(text.substr(1));
    }
    if (text.size() > 4u && text.substr(0, 4) == "loc:") {
        return lookup(text.substr(4));
    }
    return std::string(text);
}

bool save_loc_table(const std::filesystem::path& path, const LocalizationTable& tbl, std::string* out_err) {
    json j = json::object();
    j["format"] = "nova.loc";
    j["version"] = tbl.version;
    j["active_locale"] = tbl.active_locale;
    j["fallback_locale"] = tbl.fallback_locale;
    j["locales"] = tbl.locales;

    json ents = json::object();
    for (const auto& [k, by_loc] : tbl.entries) {
        json row = json::object();
        for (const auto& [lc, txt] : by_loc) {
            row[lc] = txt;
        }
        ents[k] = std::move(row);
    }
    j["entries"] = std::move(ents);

    std::error_code ec;
    if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        if (out_err) *out_err = "Could not open localization file for writing: " + path.string();
        return false;
    }
    const std::string dump = j.dump(2);
    out.write(dump.data(), static_cast<std::streamsize>(dump.size()));
    return out.good();
}

bool load_loc_table(const std::filesystem::path& path, LocalizationTable& out_tbl, std::string* out_err) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        if (out_err) *out_err = "Could not open localization file: " + path.string();
        return false;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    const json j = json::parse(ss.str(), nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        if (out_err) *out_err = "Invalid JSON in localization file: " + path.filename().string();
        return false;
    }

    LocalizationTable tbl{};
    tbl.entries.clear();
    tbl.locales.clear();
    if (const auto it = j.find("version"); it != j.end() && it->is_number()) tbl.version = it->get<u32>();
    if (const auto it = j.find("active_locale"); it != j.end() && it->is_string()) tbl.active_locale = it->get<std::string>();
    if (const auto it = j.find("fallback_locale"); it != j.end() && it->is_string()) tbl.fallback_locale = it->get<std::string>();
    if (const auto it = j.find("locales"); it != j.end() && it->is_array()) {
        for (const auto& lc : *it) {
            if (lc.is_string()) tbl.ensure_locale(lc.get<std::string>());
        }
    }
    if (tbl.locales.empty()) tbl.locales = {"en", "ar", "fr", "es"};
    tbl.ensure_locale(tbl.active_locale);
    tbl.ensure_locale(tbl.fallback_locale);

    if (const auto it = j.find("entries"); it != j.end() && it->is_object()) {
        for (auto eit = it->begin(); eit != it->end(); ++eit) {
            if (!eit.value().is_object()) continue;
            for (auto lit = eit.value().begin(); lit != eit.value().end(); ++lit) {
                if (lit.value().is_string()) {
                    tbl.set_text(eit.key(), lit.key(), lit.value().get<std::string>());
                }
            }
        }
    }
    out_tbl = std::move(tbl);
    return true;
}

} // namespace nova::gameplay::actor
