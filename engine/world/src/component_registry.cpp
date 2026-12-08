#include "nova/world/component_registry.hpp"

#include <algorithm>

namespace nova::world {

const char* register_result_name(RegisterResult r) noexcept {
    switch (r) {
        case RegisterResult::Ok:                return "Ok";
        case RegisterResult::InvalidName:       return "InvalidName";
        case RegisterResult::DuplicateName:     return "DuplicateName";
        case RegisterResult::DuplicateFileTag:  return "DuplicateFileTag";
        case RegisterResult::ReservedNamespace: return "ReservedNamespace";
    }
    return "?";
}

bool is_valid_type_name(std::string_view name) noexcept {
    const usize dot = name.find('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 >= name.size() || name.size() > 96) return false;
    if (name.back() == '.') return false;
    for (char c : name) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.';
        if (!ok) return false;
    }
    return true;
}

RegisterResult ComponentRegistry::register_type(ComponentTypeInfo info) {
    if (!is_valid_type_name(info.name)) return RegisterResult::InvalidName;
    if (info.owner != kCorePlugin && info.name.starts_with("nova.")) return RegisterResult::ReservedNamespace;
    if (info.file_tag.empty()) info.file_tag = info.name;
    if (info.label.empty()) info.label = info.name.substr(info.name.rfind('.') + 1);
    info.key = TypeKey(info.name);
    if (types_.contains(info.key)) return RegisterResult::DuplicateName; // includes hash collisions
    if (find_by_file_tag(info.file_tag) != nullptr) return RegisterResult::DuplicateFileTag;
    types_.emplace(info.key, std::move(info));
    ++epoch_;
    return RegisterResult::Ok;
}

usize ComponentRegistry::unregister_owner(PluginId owner) {
    const usize n = std::erase_if(types_, [owner](const auto& kv) { return kv.second.owner == owner; });
    if (n != 0) ++epoch_;
    return n;
}

const ComponentTypeInfo* ComponentRegistry::find(TypeKey key) const noexcept {
    const auto it = types_.find(key);
    return it == types_.end() ? nullptr : &it->second;
}

const ComponentTypeInfo* ComponentRegistry::find(std::string_view name) const noexcept {
    const ComponentTypeInfo* t = find(TypeKey(name));
    return (t != nullptr && t->name == name) ? t : nullptr;
}

const ComponentTypeInfo* ComponentRegistry::find_by_file_tag(std::string_view tag) const noexcept {
    for (const auto& [k, t] : types_) {
        if (t.file_tag == tag) return &t;
    }
    return nullptr;
}

std::vector<const ComponentTypeInfo*> ComponentRegistry::list() const {
    std::vector<const ComponentTypeInfo*> out;
    out.reserve(types_.size());
    for (const auto& [k, t] : types_) out.push_back(&t);
    std::sort(out.begin(), out.end(), [](const auto* a, const auto* b) { return a->name < b->name; });
    return out;
}

} // namespace nova::world
