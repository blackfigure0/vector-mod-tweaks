#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace tweaks {

enum class Application { live, next_launch };
enum class FlagWhen { enabled, disabled };
inline constexpr std::string_view camera_view_key = "camera-view-percent";
inline constexpr std::string_view camera_view_name = "Camera view";
inline constexpr int camera_view_min_percent = 0;
inline constexpr int camera_view_max_percent = 30;
inline constexpr std::uint32_t camera_view_action = 8;
enum class TweakFlag : std::uint32_t {
    background_play = 1,
    hide_tutorials = 2,
    skip_intro = 4,
    hide_gameplay_buttons = 16,
    fast_loading = 32,
};

struct Preferences {
    constexpr Preferences() noexcept;

    bool background_play;
    bool show_tutorials;
    bool skip_intro;
    bool hide_gameplay_buttons;
    bool fast_loading;
    int camera_view_percent = camera_view_min_percent;
};

struct Setting {
    std::string_view key;
    std::string_view label;
    std::uint32_t action;
    bool Preferences::*value;
    bool enabled_by_default;
    TweakFlag flag;
    FlagWhen flag_when;
    Application application;
};

inline constexpr std::uint32_t back_action = 5;

inline constexpr std::array settings{
    Setting{"background-play", "Play without automatic pausing", 1, &Preferences::background_play, true,
            TweakFlag::background_play, FlagWhen::enabled, Application::live},
    Setting{"show-tutorials", "Show tutorial prompts", 2, &Preferences::show_tutorials, false,
            TweakFlag::hide_tutorials, FlagWhen::disabled, Application::live},
    Setting{"skip-intro", "Skip the startup intro and logo", 3, &Preferences::skip_intro, true,
            TweakFlag::skip_intro, FlagWhen::enabled, Application::next_launch},
    Setting{"hide-gameplay-buttons", "Hide pause and restart buttons", 6, &Preferences::hide_gameplay_buttons, true,
            TweakFlag::hide_gameplay_buttons, FlagWhen::enabled, Application::live},
    Setting{"fast-loading", "Fast loading", 7, &Preferences::fast_loading, false,
            TweakFlag::fast_loading, FlagWhen::enabled, Application::next_launch},
};

constexpr Preferences::Preferences() noexcept {
    for (const auto& setting : settings) {
        this->*setting.value = setting.enabled_by_default;
    }
}

constexpr std::uint32_t tweak_flags(const Preferences& preferences) noexcept {
    std::uint32_t flags = 0;
    for (const auto& setting : settings) {
        if (preferences.*setting.value == (setting.flag_when == FlagWhen::enabled)) {
            flags |= static_cast<std::uint32_t>(setting.flag);
        }
    }
    return flags;
}

const Setting* find_setting(std::uint32_t action) noexcept;
std::string changed_settings(const Preferences& before, const Preferences& after);

}