#include <cstdio>
#include <exception>
#include "preferences.hpp"
#include "settings_page.hpp"

#include <vmod/localization.hpp>
#include <vmod/sdk.hpp>

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace tweaks {
namespace {

constexpr auto capabilities = VMOD_CAP_TWEAKS | VMOD_CAP_SKIP_INTRO | VMOD_CAP_GAMEPLAY_BUTTONS
    | VMOD_CAP_FAST_LOADING | VMOD_CAP_SAVE_SETTINGS | VMOD_CAP_STYLED_MENU | VMOD_CAP_MENU_LAYOUT;

static_assert(static_cast<uint32_t>(TweakFlag::background_play) == VMOD_TWEAK_BACKGROUND_PLAY);
static_assert(static_cast<uint32_t>(TweakFlag::hide_tutorials) == VMOD_TWEAK_HIDE_TUTORIALS);
static_assert(static_cast<uint32_t>(TweakFlag::skip_intro) == VMOD_TWEAK_SKIP_INTRO);
static_assert(static_cast<uint32_t>(TweakFlag::hide_gameplay_buttons) == VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS);
static_assert(static_cast<uint32_t>(TweakFlag::fast_loading) == VMOD_TWEAK_FAST_LOADING);
static_assert(camera_view_min_percent == VMOD_CAMERA_VIEW_MIN_PERCENT);
static_assert(camera_view_max_percent == VMOD_CAMERA_VIEW_MAX_PERCENT);

using Clock = std::chrono::steady_clock;
constexpr auto retry_delay = std::chrono::seconds(1);

Preferences load_preferences(const vmod_api& api) {
    Preferences result;
    for (const auto& setting : settings) {
        result.*setting.value = vmod::bool_setting(api, setting.key).value_or(result.*setting.value);
    }
    char camera_value[4]{};
    uint32_t size{};
    if (api.get_setting(api.context, vmod::view(camera_view_key), camera_value, sizeof(camera_value), &size) == VMOD_OK
        && size >= 2 && size <= sizeof(camera_value)) {
        result.camera_view_percent = parse_camera_view({camera_value, size - 1}).value_or(camera_view_min_percent);
    }
    return result;
}

bool supports_tweaks(const vmod_api* api) noexcept {
    return api && api->abi_version == VMOD_ABI_VERSION
        && api->size >= offsetof(vmod_api, add_menu_entry) + sizeof(api->add_menu_entry)
        && (api->capabilities & capabilities) == capabilities
        && api->get_setting && api->subscribe && api->remove && api->set_tweaks && api->save_settings
        && api->get_menu_surface && api->show_styled_menu_page && api->register_menu_art && api->add_menu_entry;
}

class Mod final {
public:
    explicit Mod(const vmod_api& api)
        : api_(api), camera_available_(vmod::supports(&api, VMOD_CAP_CAMERA_VIEW) && api.set_camera_view_percent),
          preferences_(load_preferences(api)), localization_(vmod::load_localization(api)), page_(api, localization_) {}

    vmod_status start() {
        vmod_token token{};
        const auto status = api_.subscribe(api_.context, VMOD_EVENT_FRAME, on_frame, this, &token);
        if (status != VMOD_OK) {
            return status;
        }
        frames_ = vmod::Registration(api_, token);
        uint32_t artwork{};
        const vmod_menu_artwork image{vmod::view("ui/tweaks.png"), 166, 166};
        const auto image_status = api_.register_menu_art(api_.context, &image, &artwork);
        if (image_status != VMOD_OK) return image_status;
        const vmod_menu_entry entry{VMOD_MENU_SCREEN_OPTIONS, 1, vmod::view("tweaks"), vmod::view("Tweaks"), artwork};
        const auto options_status = api_.add_menu_entry(api_.context, &entry, open_page, this, &token);
        if (options_status != VMOD_OK) {
            return options_status;
        }
        options_ = vmod::Registration(api_, token);
        const auto flags_status = apply_flags(preferences_);
        if (flags_status != VMOD_OK) return flags_status;
        apply_saved_preferences();
        return VMOD_OK;
    }

    ~Mod() {
        if (applied_flags_ != 0) {
            if (api_.set_tweaks(api_.context, 0, {}) != VMOD_OK) log("Vector Tweaks failed to release settings.");
        }
    }

private:
    static void VMOD_CALL open_page(void* context) noexcept {
        static_cast<Mod*>(context)->open_requested_ = true;
    }

    static void VMOD_CALL on_frame(void* context, const vmod_event*) noexcept {
        auto& mod = *static_cast<Mod*>(context);
        try {
            mod.tick();
            mod.frame_failed_ = false;
        } catch (const std::exception& error) {
            mod.frame_failure(error.what());
        } catch (...) {
            mod.frame_failure("Unknown exception");
        }
    }

    void log(std::string_view message) const noexcept {
        if (api_.log) {
            api_.log(api_.context, vmod::view(message));
        }
    }

    vmod_status apply_flags(const Preferences& preferences) noexcept {
        const auto flags = tweak_flags(preferences);
        if (flags == applied_flags_) {
            return VMOD_OK;
        }
        const auto status = api_.set_tweaks(api_.context, flags, {});
        if (status == VMOD_OK) {
            applied_flags_ = flags;
        }
        return status;
    }

    vmod_status apply_camera_view() noexcept {
        if (!camera_available_ || preferences_.camera_view_percent == applied_camera_view_) return VMOD_OK;
        const auto status = api_.set_camera_view_percent(api_.context, preferences_.camera_view_percent);
        if (status == VMOD_OK) applied_camera_view_ = preferences_.camera_view_percent;
        return status;
    }

    void refresh_page() {
        const auto notice = save_notice_ == Notice::save_failed || save_notice_ == Notice::invalid_camera_view
            ? save_notice_ : application_notice_.value_or(save_notice_);
        if (page_.visible() && !page_.show(preferences_, notice, camera_available_)) {
            log("Vector Tweaks: unable to show settings.");
        }
    }

    void apply_saved_preferences() {
        const auto flags_status = apply_flags(preferences_);
        const auto camera_status = apply_camera_view();
        if (flags_status == VMOD_OK && camera_status == VMOD_OK) {
            application_notice_.reset();
            return;
        }
        const auto previous = application_notice_;
        if (flags_status == VMOD_DUPLICATE || flags_status == VMOD_START_FAILED || camera_status != VMOD_OK) {
            application_notice_ = Notice::apply_retrying;
            retry_at_ = Clock::now() + retry_delay;
        } else {
            application_notice_ = Notice::apply_rejected;
        }
        if (application_notice_ != previous) {
            const auto status = flags_status == VMOD_OK ? camera_status : flags_status;
            const auto message = "Vector Tweaks: could not apply settings (status " + std::to_string(status)
                + (application_notice_ == Notice::apply_retrying ? "). Retrying." : ").");
            log(message);
        }
    }

    void edit(const EditRequest& request) {
        if (request.action == back_action) {
            page_.close();
            return;
        }
        auto updated = preferences_;
        auto application = Application::live;
        if (request.action == camera_view_action) {
            if (!camera_available_) return;
            if (!request.camera_view_percent) {
                save_notice_ = Notice::invalid_camera_view;
                refresh_page();
                return;
            }
            if (updated.camera_view_percent == *request.camera_view_percent) {
                save_notice_ = Notice::saved_live;
                refresh_page();
                return;
            }
            updated.camera_view_percent = *request.camera_view_percent;
        } else {
            const auto* setting = find_setting(request.action);
            if (!setting) return;
            auto& value = updated.*setting->value;
            value = !value;
            application = setting->application;
        }
        if (api_.save_settings(api_.context, vmod::view(changed_settings(preferences_, updated))) != VMOD_OK) {
            save_notice_ = Notice::save_failed;
        } else {
            preferences_ = updated;
            save_notice_ = application == Application::live ? Notice::saved_live : Notice::saved_next_launch;
            application_notice_.reset();
            apply_saved_preferences();
        }
        refresh_page();
    }

    void tick() {
        if (application_notice_ == Notice::apply_retrying && Clock::now() >= retry_at_) {
            apply_saved_preferences();
            if (application_notice_ != Notice::apply_retrying) {
                refresh_page();
            }
        }
        if (std::exchange(open_requested_, false)) {
            page_.open();
            refresh_page();
        }
        if (const auto command = page_.poll()) {
            edit(*command);
        }
    }

    void frame_failure(const char* detail) noexcept {
        if (frame_failed_) return;
        frame_failed_ = true;
        char message[384]{};
        std::snprintf(message, sizeof(message), "Vector Tweaks settings failed (%s)", detail);
        log(message);
    }

    bool frame_failed_{};
    const vmod_api& api_;
    bool camera_available_;
    Preferences preferences_;
    uint32_t applied_flags_ = 0;
    int applied_camera_view_ = camera_view_min_percent;
    vmod::Registration frames_;
    vmod::Registration options_;
    vmod::Localization localization_;
    SettingsPage page_;
    Notice save_notice_ = Notice::automatic;
    std::optional<Notice> application_notice_;
    Clock::time_point retry_at_{};
    bool open_requested_ = false;
};

Mod* mod = nullptr;

}
}

extern "C" vmod_status VMOD_CALL vmod_start(const vmod_api* api) noexcept {
    using namespace tweaks;
    if (!supports_tweaks(api)) {
        return VMOD_NOT_SUPPORTED;
    }
    if (mod) {
        return VMOD_DUPLICATE;
    }
    try {
        auto instance = std::make_unique<Mod>(*api);
        if (const auto status = instance->start(); status != VMOD_OK) {
            return status;
        }
        mod = instance.release();
        return VMOD_OK;
    } catch (...) {
        return VMOD_START_FAILED;
    }
}

extern "C" void VMOD_CALL vmod_stop() noexcept {
    delete std::exchange(tweaks::mod, nullptr);
}