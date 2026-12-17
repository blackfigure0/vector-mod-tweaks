#pragma once

#include "preferences.hpp"

#include <vmod/localization.hpp>
#include <vmod/sdk.hpp>

#include <optional>

namespace tweaks {

enum class Notice {
    automatic, saved_live, saved_next_launch, save_failed, apply_retrying, apply_rejected, invalid_camera_view
};

struct EditRequest {
    uint32_t action;
    std::optional<int> camera_view_percent{};
};

std::optional<int> parse_camera_view(std::string_view text) noexcept;

class SettingsPage final {
public:
    SettingsPage(const vmod_api& api, const vmod::Localization& localization) noexcept
        : api_(api), localization_(localization) {}
    ~SettingsPage();
    SettingsPage(const SettingsPage&) = delete;
    SettingsPage& operator=(const SettingsPage&) = delete;

    void open() noexcept { visible_ = true; }
    void close() noexcept;
    bool visible() const noexcept { return visible_; }
    std::optional<EditRequest> poll() noexcept;
    bool show(const Preferences& preferences, Notice notice, bool camera_available);

private:
    static void VMOD_CALL on_action(void* context, uint32_t action, vmod_string) noexcept;

    const vmod_api& api_;
    const vmod::Localization& localization_;
    bool visible_ = false;
    std::optional<EditRequest> command_;
};

}