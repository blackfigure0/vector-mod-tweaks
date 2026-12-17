#include "settings_page.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <string>
#include <utility>

namespace tweaks {
namespace {

constexpr std::array<std::string_view, 7> notice_texts{
    "Changes are saved automatically.",
    "Settings saved and applied.",
    "Settings saved. The change takes effect on the next launch.",
    "Could not save settings. Your previous settings are unchanged.",
    "Settings saved, but could not be applied. Retrying.",
    "Settings saved, but could not be applied. Try restarting the game.",
    "Enter a whole number from 0 to 30."};

vmod_styled_menu_control label(std::string_view text, float x, float y, float width, float size, uint32_t flags = 0) {
    return {VMOD_MENU_LABEL, 0, vmod::view(text), x, y, width, 0, size, VMOD_MENU_ART_NONE, flags, 0};
}

vmod_styled_menu_control action_control(uint32_t kind, uint32_t action, std::string_view text,
                                        float x, float y, float width, float height) {
    return {kind, action, vmod::view(text), x, y, width, height, 30,
            VMOD_MENU_ART_ACTION, 0, 0};
}

}

std::optional<int> parse_camera_view(std::string_view text) noexcept {
    if (text.empty() || text.front() < '0' || text.front() > '9') return std::nullopt;
    int percent{};
    const auto end = text.data() + text.size();
    const auto result = std::from_chars(text.data(), end, percent);
    if (result.ec != std::errc{} || result.ptr != end
        || percent < camera_view_min_percent || percent > camera_view_max_percent) return std::nullopt;
    return percent;
}

SettingsPage::~SettingsPage() { close(); }

void SettingsPage::close() noexcept {
    if (std::exchange(visible_, false)) {
        api_.show_styled_menu_page(api_.context, nullptr);
    }
    command_.reset();
}

std::optional<EditRequest> SettingsPage::poll() noexcept {
    return std::exchange(command_, std::nullopt);
}

bool SettingsPage::show(const Preferences& preferences, Notice notice, bool camera_available) {
    if (!visible_) {
        return false;
    }
    vmod_menu_surface surface{};
    if (api_.get_menu_surface(api_.context, &surface) != VMOD_OK || surface.width <= 0 || surface.height <= 0) {
        close();
        return false;
    }
    const auto unit = std::min(surface.width / 1360.f, surface.height / 768.f) / surface.width;
    const vmod::Translator translator(localization_, vmod::menu_language(api_));
    const auto on = translator.text("On");
    const auto off = translator.text("Off");
    const auto notice_text = translator.text(notice_texts[static_cast<size_t>(notice)]);
    const auto back = translator.text("Back");
    const auto title = translator.text("Tweaks");
    constexpr float label_width = 510.f;
    constexpr float button_width = 130.f;
    constexpr float label_gap = 24.f;
    const auto label_x = .5f - (button_width + label_gap) * .5f * unit;
    const auto button_x = .5f + (label_width + label_gap) * .5f * unit;
    const float first_row = camera_available ? .345f : .35f;
    const float row_spacing = camera_available ? .064f : .075f;
    const float height = camera_available ? 42.f : 52.f;
    std::array<std::string, settings.size()> captions;
    std::array<vmod_styled_menu_control, settings.size() * 2 + 5> controls{};
    std::size_t control = 0;
    for (std::size_t index = 0; index < settings.size(); ++index) {
        const auto row = first_row + static_cast<float>(index) * row_spacing;
        const auto& setting = settings[index];
        captions[index] = translator.text(setting.label);
        controls[control++] = label(captions[index], label_x, row, label_width * unit, 30, VMOD_MENU_ALIGN_LEFT);
        controls[control++] = action_control(VMOD_MENU_BUTTON, setting.action, preferences.*setting.value ? on : off,
                                             button_x, row, button_width * unit, height);
    }
    const auto camera_label = camera_available ? translator.text("Camera view (0–30%)") : std::string{};
    const auto camera_value = camera_available ? std::to_string(preferences.camera_view_percent) : std::string{};
    if (camera_available) {
        const auto row = first_row + static_cast<float>(settings.size()) * row_spacing;
        controls[control++] = label(camera_label, label_x, row, label_width * unit, 30, VMOD_MENU_ALIGN_LEFT);
        controls[control++] = action_control(VMOD_MENU_EDIT, camera_view_action, camera_value,
                                             button_x, row, button_width * unit, height);
    }
    controls[control++] = label(notice_text, .5f, .755f, .86f, 22);
    controls[control++] = {VMOD_MENU_BUTTON, back_action, {}, .085f, .90f, 80 * unit, 80, 0, VMOD_MENU_ART_BACK, 0, 0};
    controls[control++] = label(back, .22f, .90f, .20f, 27);
    const vmod_styled_menu_page page{vmod::view(title), controls.data(), static_cast<uint32_t>(control),
                                     on_action, this, VMOD_MENU_LEGACY_FRAME | VMOD_MENU_NO_BACK};
    if (api_.show_styled_menu_page(api_.context, &page) != VMOD_OK) {
        close();
        return false;
    }
    return true;
}

void VMOD_CALL SettingsPage::on_action(void* context, uint32_t action, vmod_string text) noexcept {
    auto& page = *static_cast<SettingsPage*>(context);
    if (action == 0) {
        page.visible_ = false;
        page.command_ = EditRequest{back_action};
    } else if (action == camera_view_action) {
        page.command_ = EditRequest{camera_view_action,
            text.data && text.size ? parse_camera_view({text.data, text.size}) : std::nullopt};
    } else if (action == back_action || find_setting(action)) {
        page.command_ = EditRequest{action};
    }
}

}