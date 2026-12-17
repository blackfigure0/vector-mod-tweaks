#include "preferences.hpp"

namespace tweaks {

const Setting* find_setting(std::uint32_t action) noexcept {
    for (const auto& setting : settings) {
        if (setting.action == action) {
            return &setting;
        }
    }
    return nullptr;
}

std::string changed_settings(const Preferences& before, const Preferences& after) {
    std::string json = "{";
    for (const auto& setting : settings) {
        if (before.*setting.value == after.*setting.value) {
            continue;
        }
        if (json.size() > 1) {
            json += ',';
        }
        json += '"';
        json += setting.key;
        json += "\":";
        json += after.*setting.value ? "true" : "false";
    }
    if (before.camera_view_percent != after.camera_view_percent) {
        if (json.size() > 1) json += ',';
        json += '"';
        json += camera_view_key;
        json += "\":";
        json += std::to_string(after.camera_view_percent);
    }
    json += '}';
    return json;
}

}