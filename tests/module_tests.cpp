#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <vmod/localization.hpp>
#include <vmod/sdk.hpp>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <map>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#define CHECK(expression) do { if (!(expression)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::exit(EXIT_FAILURE); \
} } while (false)

namespace {

std::filesystem::path resource_root;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

vmod_status VMOD_CALL resource_path(void*, vmod_string resource, char* output, uint32_t capacity, uint32_t* size) {
    const std::u8string_view relative(reinterpret_cast<const char8_t*>(resource.data), resource.size);
    const auto file = resource_root / std::filesystem::path(relative);
    if (resource_root.empty() || !std::filesystem::is_regular_file(file)) return VMOD_NOT_FOUND;
    const auto text = file.u8string();
    *size = static_cast<uint32_t>(text.size() + 1);
    if (capacity < *size) return VMOD_BUFFER_TOO_SMALL;
    std::memcpy(output, text.c_str(), *size);
    return VMOD_OK;
}

constexpr auto capabilities = VMOD_CAP_TWEAKS | VMOD_CAP_SKIP_INTRO | VMOD_CAP_GAMEPLAY_BUTTONS
    | VMOD_CAP_FAST_LOADING | VMOD_CAP_SAVE_SETTINGS | VMOD_CAP_STYLED_MENU | VMOD_CAP_MENU_LAYOUT;
constexpr auto default_flags = VMOD_TWEAK_BACKGROUND_PLAY | VMOD_TWEAK_HIDE_TUTORIALS | VMOD_TWEAK_SKIP_INTRO | VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS;
constexpr auto live_confirmation = "Settings saved and applied.";
constexpr auto launch_confirmation = "Settings saved. The change takes effect on the next launch.";
constexpr auto retrying_notice = "Settings saved, but could not be applied. Retrying.";
constexpr auto rejected_notice = "Settings saved, but could not be applied. Try restarting the game.";

struct Host {
    std::map<std::string, std::string> settings;
    uint32_t flags = 0;
    unsigned calls = 0;
    unsigned saves = 0;
    int camera_view = 0;
    bool refuse_camera = false;
    vmod_status patch_result = VMOD_OK;
    Clock::time_point last_apply;
    bool refuse_save = false;
    bool refuse_options = false;
    bool refuse_page = false;
    bool visible = false;
    vmod_event_callback frame = nullptr;
    void* frame_context = nullptr;
    vmod_callback open = nullptr;
    void* open_context = nullptr;
    vmod_menu_callback action = nullptr;
    void* page_context = nullptr;
    std::map<uint32_t, std::string> labels;
    std::map<uint32_t, uint32_t> control_kinds;
    std::map<uint32_t, std::string> row_captions;
    std::string language = "eng";
    bool refuse_language = false;
    std::string title;
    std::vector<std::string> texts;
    std::vector<std::string> logs;
    std::string saved_json;

    bool has_text(std::string_view text) const {
        return std::ranges::find(texts, text) != texts.end();
    }

    static vmod_status VMOD_CALL menu_language(void* context, char* output) {
        const auto& host = *static_cast<Host*>(context);
        if (host.refuse_language) return VMOD_NOT_FOUND;
        CHECK(host.language.size() < 5);
        std::memset(output, 0, 5);
        std::memcpy(output, host.language.data(), host.language.size());
        return VMOD_OK;
    }

    void tick() const {
        CHECK(frame);
        constexpr vmod_event event{sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1};
        frame(frame_context, &event);
    }

    void show() const {
        CHECK(open);
        open(open_context);
        tick();
    }

    void click(uint32_t command, std::string_view text = {}) const {
        CHECK(visible && action);
        action(page_context, command, vmod::view(text));
        tick();
    }

    static vmod_status VMOD_CALL get_setting(void* context, vmod_string key, char* buffer,
                                             uint32_t capacity, uint32_t* size) {
        const auto& host = *static_cast<Host*>(context);
        const std::string name(key.data, key.size);
        CHECK(name == "background-play" || name == "show-tutorials" || name == "skip-intro"
            || name == "hide-gameplay-buttons" || name == "fast-loading" || name == "camera-view-percent");
        const auto found = host.settings.find(name);
        if (found == host.settings.end()) return VMOD_NOT_FOUND;
        *size = static_cast<uint32_t>(found->second.size() + 1);
        if (capacity < *size) return VMOD_BUFFER_TOO_SMALL;
        std::memcpy(buffer, found->second.c_str(), *size);
        return VMOD_OK;
    }

    static vmod_status VMOD_CALL save(void* context, vmod_string input) {
        auto& host = *static_cast<Host*>(context);
        ++host.saves;
        if (host.refuse_save) return VMOD_START_FAILED;
        const std::string json(input.data, input.size);
        host.saved_json = json;
        CHECK(json.find("unlock-profiles") == std::string::npos);
        for (const auto key : {"background-play", "show-tutorials", "skip-intro", "hide-gameplay-buttons",
                               "fast-loading", "camera-view-percent"}) {
            const auto prefix = '"' + std::string(key) + "\":";
            const auto offset = json.find(prefix);
            if (offset == std::string::npos) continue;
            const auto begin = offset + prefix.size();
            const auto end = json.find_first_of(",}", begin);
            auto value = json.substr(begin, end - begin);
            host.settings[key] = value;
        }
        return VMOD_OK;
    }

    static vmod_status VMOD_CALL subscribe(void* context, uint32_t kind, vmod_event_callback callback,
                                          void* userdata, vmod_token* token) {
        auto& host = *static_cast<Host*>(context);
        CHECK(kind == VMOD_EVENT_FRAME);
        host.frame = callback;
        host.frame_context = userdata;
        *token = 1;
        return VMOD_OK;
    }

    static vmod_status VMOD_CALL add_menu_entry(void* context, const vmod_menu_entry* entry,
                                              vmod_callback callback, void* userdata, vmod_token* token) {
        auto& host = *static_cast<Host*>(context);
        CHECK(entry->screen == VMOD_MENU_SCREEN_OPTIONS && entry->position == 1 && entry->artwork == VMOD_MENU_ART_RESOURCE);
        CHECK(std::string_view(entry->id.data, entry->id.size) == "tweaks");
        CHECK(std::string_view(entry->label.data, entry->label.size) == "Tweaks");
        if (host.refuse_options) return VMOD_LIMIT;
        host.open = callback;
        host.open_context = userdata;
        *token = 2;
        return VMOD_OK;
    }

    static vmod_status VMOD_CALL remove(void* context, vmod_token token) {
        auto& host = *static_cast<Host*>(context);
        CHECK(token == 1 || token == 2);
        if (token == 1) host.frame = nullptr;
        else host.open = nullptr;
        return VMOD_OK;
    }

    static vmod_status VMOD_CALL set_tweaks(void* context, uint32_t flags, vmod_string profile) {
        auto& host = *static_cast<Host*>(context);
        CHECK(profile.size == 0);
        ++host.calls;
        host.last_apply = Clock::now();
        if (host.patch_result != VMOD_OK) return host.patch_result;
        host.flags = flags;
        return VMOD_OK;
    }

    static vmod_status VMOD_CALL surface(void*, vmod_menu_surface* output) {
        *output = {VMOD_MENU_SCREEN_OPTIONS, 1360, 768, 0, 0, 0, 1};
        return VMOD_OK;
    }

    static vmod_status VMOD_CALL show_page(void* context, const vmod_styled_menu_page* page) {
        auto& host = *static_cast<Host*>(context);
        if (page && host.refuse_page) return VMOD_START_FAILED;
        host.visible = page != nullptr;
        host.action = page ? page->callback : nullptr;
        host.page_context = page ? page->userdata : nullptr;
        host.labels.clear();
        host.control_kinds.clear();
        host.row_captions.clear();
        host.texts.clear();
        if (page) {
            host.title.assign(page->title.data, page->title.size);
            float previous_row = 0;
            for (uint32_t index = 0; index < page->count; ++index) {
                const auto& control = page->controls[index];
                if (control.text.size) {
                    const std::string_view text(control.text.data, control.text.size);
                    host.texts.emplace_back(text);
                    CHECK(text.find("Active game profile") == std::string_view::npos);
                    CHECK(text.find("Unlock") == std::string_view::npos);
                }
                if ((control.action >= 1 && control.action <= 3) || control.action == 6 || control.action == 7) {
                    CHECK(index > 0);
                    const auto& caption = page->controls[index - 1];
                    CHECK(caption.kind == VMOD_MENU_LABEL && caption.y == control.y);
                    host.row_captions.emplace(control.action, std::string(caption.text.data, caption.text.size));
                    CHECK(control.width == page->controls[1].width && control.height == page->controls[1].height);
                    CHECK(control.y - control.height / (2.f * 768.f) >= .31f);
                    CHECK(control.y + control.height / (2.f * 768.f) <= .70f);
                    CHECK(control.y - previous_row > control.height / 768.f);
                    previous_row = control.y;
                }
                if (control.kind != VMOD_MENU_LABEL) {
                    CHECK((control.action >= 1 && control.action <= 3) || (control.action >= 5 && control.action <= 8));
                    host.labels[control.action] = control.text.size
                        ? std::string(control.text.data, control.text.size) : std::string{};
                    host.control_kinds[control.action] = control.kind;
                }
            }
        }
        return VMOD_OK;
    }

    vmod_api api() {
        return {
            .abi_version = VMOD_ABI_VERSION, .size = sizeof(vmod_api), .capabilities = capabilities,
            .context = this,
            .log = [](void* context, vmod_string message) {
                static_cast<Host*>(context)->logs.emplace_back(message.data, message.size);
                return static_cast<vmod_status>(VMOD_OK);
            },
            .get_setting = get_setting, .resource_path = resource_path, .subscribe = subscribe, .remove = remove,
            .save_settings = save,
            .set_tweaks = set_tweaks,
            .get_menu_language = menu_language,
            .show_styled_menu_page = show_page, .get_menu_surface = surface,
            .register_menu_art = [](void*, const vmod_menu_artwork* image, uint32_t* output) -> vmod_status {
                CHECK(std::string_view(image->resource.data, image->resource.size) == "ui/tweaks.png");
                *output = VMOD_MENU_ART_RESOURCE;
                return VMOD_OK;
            },
            .add_menu_entry = add_menu_entry,
            .set_camera_view_percent = [](void* context, int32_t percent) -> vmod_status {
                auto& host = *static_cast<Host*>(context);
                if (host.refuse_camera) return VMOD_NOT_SUPPORTED;
                host.camera_view = percent;
                return VMOD_OK;
            }
        };
    }
};

void startup_failures(vmod_start_fn start, Host& host, const vmod_api& api) {
    CHECK(start(nullptr) == VMOD_NOT_SUPPORTED);
    auto old_api = api;
    old_api.abi_version = 0;
    CHECK(start(&old_api) == VMOD_NOT_SUPPORTED);
    old_api = api;
    old_api.size = offsetof(vmod_api, add_menu_entry) + sizeof(api.add_menu_entry) - 1;
    CHECK(start(&old_api) == VMOD_NOT_SUPPORTED);
    constexpr uint64_t required[] = {VMOD_CAP_TWEAKS, VMOD_CAP_SKIP_INTRO, VMOD_CAP_GAMEPLAY_BUTTONS,
        VMOD_CAP_FAST_LOADING, VMOD_CAP_SAVE_SETTINGS, VMOD_CAP_STYLED_MENU, VMOD_CAP_MENU_LAYOUT};
    for (const auto capability : required) {
        old_api = api;
        old_api.capabilities &= ~capability;
        CHECK(start(&old_api) == VMOD_NOT_SUPPORTED);
    }
    const auto check_missing = [&](auto field) {
        auto incomplete = api;
        incomplete.*field = nullptr;
        CHECK(start(&incomplete) == VMOD_NOT_SUPPORTED);
    };
    check_missing(&vmod_api::get_setting);
    check_missing(&vmod_api::subscribe);
    check_missing(&vmod_api::remove);
    check_missing(&vmod_api::set_tweaks);
    check_missing(&vmod_api::save_settings);
    check_missing(&vmod_api::get_menu_surface);
    check_missing(&vmod_api::show_styled_menu_page);
    check_missing(&vmod_api::register_menu_art);
    check_missing(&vmod_api::add_menu_entry);
    host.refuse_options = true;
    CHECK(start(&api) == VMOD_LIMIT && !host.frame && !host.open);
    host.refuse_options = false;
    host.patch_result = VMOD_DUPLICATE;
    CHECK(start(&api) == VMOD_DUPLICATE && !host.frame && !host.open);
    host.patch_result = VMOD_OK;
}

void settings_page(vmod_start_fn start, vmod_stop_fn stop) {
    Host host;
    auto api = host.api();
    api.size = offsetof(vmod_api, add_menu_entry) + sizeof(api.add_menu_entry);
    CHECK(!api.add_options_button && !(api.capabilities & VMOD_CAP_OPTIONS_UI));
    CHECK(start(&api) == VMOD_OK && start(&api) == VMOD_DUPLICATE);
    CHECK(host.flags == default_flags);
    host.show();
    CHECK(host.title == "Tweaks");
    CHECK(host.visible && host.labels[3] == "On" && host.labels.size() == 6 && !host.labels.contains(4));
    host.click(4);
    CHECK(host.saves == 0 && host.visible);
    const auto calls = host.calls;
    host.refuse_save = true;
    host.click(1);
    CHECK(host.flags == default_flags && host.calls == calls && host.labels[1] == "On");
    CHECK(host.has_text("Could not save settings. Your previous settings are unchanged."));
    host.refuse_save = false;
    host.click(1);
    CHECK(host.flags == (VMOD_TWEAK_HIDE_TUTORIALS | VMOD_TWEAK_SKIP_INTRO | VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS));
    CHECK(host.settings["background-play"] == "false" && host.labels[1] == "Off");
    host.click(5);
    CHECK(!host.visible);
    host.show();
    CHECK(host.labels[1] == "Off");
    host.action(host.page_context, 0, {});
    host.visible = false;
    host.tick();
    host.refuse_page = true;
    host.show();
    CHECK(!host.visible);
    host.refuse_page = false;
    host.show();
    stop();
    stop();
    CHECK(host.flags == 0 && !host.frame && !host.open && !host.visible);
    host.settings["show-tutorials"] = "true";
    host.settings["skip-intro"] = "false";
    host.settings["hide-gameplay-buttons"] = "false";
    const auto stopped_calls = host.calls;
    CHECK(start(&api) == VMOD_OK && host.flags == 0);
    stop();
    CHECK(host.calls == stopped_calls);
}

void each_row_saves_one_preference_and_applies_its_flag(vmod_start_fn start, vmod_stop_fn stop) {
    struct Row {
        uint32_t action;
        const char* caption;
        const char* key;
        bool enabled_by_default;
        uint32_t flag;
        const char* confirmation;
    };
    constexpr Row rows[] = {
        {1, "Play without automatic pausing", "background-play", true, VMOD_TWEAK_BACKGROUND_PLAY, live_confirmation},
        {2, "Show tutorial prompts", "show-tutorials", false, VMOD_TWEAK_HIDE_TUTORIALS, live_confirmation},
        {3, "Skip the startup intro and logo", "skip-intro", true, VMOD_TWEAK_SKIP_INTRO, launch_confirmation},
        {6, "Hide pause and restart buttons", "hide-gameplay-buttons", true, VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS, live_confirmation},
        {7, "Fast loading", "fast-loading", false, VMOD_TWEAK_FAST_LOADING, launch_confirmation},
    };
    Host host;
    auto api = host.api();
    CHECK(start(&api) == VMOD_OK);
    host.show();
    const auto verify_edit = [&](const Row& row, bool enabled, uint32_t flags) {
        host.click(row.action);
        const std::string_view value = enabled ? "true" : "false";
        CHECK(host.saved_json == "{\"" + std::string(row.key) + "\":" + std::string(value) + "}");
        CHECK(host.settings[row.key] == value && host.labels[row.action] == (enabled ? "On" : "Off"));
        CHECK(host.flags == flags && host.has_text(row.confirmation));
    };
    for (const auto& row : rows) {
        CHECK(host.row_captions[row.action] == row.caption);
        CHECK(host.labels[row.action] == (row.enabled_by_default ? "On" : "Off"));
        verify_edit(row, !row.enabled_by_default, default_flags ^ row.flag);
        verify_edit(row, row.enabled_by_default, default_flags);
    }
    CHECK(host.saves == 2 * std::size(rows) && host.calls == 1 + host.saves);
    stop();
}

void fast_loading_persists_across_restart(vmod_start_fn start, vmod_stop_fn stop) {
    Host host;
    auto api = host.api();
    CHECK(start(&api) == VMOD_OK);
    host.show();
    CHECK(host.labels[7] == "Off" && host.has_text("Fast loading"));
    host.refuse_save = true;
    host.click(7);
    CHECK(host.labels[7] == "Off" && host.flags == default_flags && !host.settings.contains("fast-loading"));
    host.refuse_save = false;
    host.click(7);
    CHECK(host.labels[7] == "On" && host.settings["fast-loading"] == "true");
    CHECK(host.flags == (default_flags | VMOD_TWEAK_FAST_LOADING) && host.has_text(launch_confirmation));
    host.click(5);
    host.show();
    CHECK(host.labels[7] == "On");
    stop();
    CHECK(host.flags == 0);
    CHECK(start(&api) == VMOD_OK && host.flags == (default_flags | VMOD_TWEAK_FAST_LOADING));
    host.show();
    host.click(7);
    CHECK(host.settings["fast-loading"] == "false" && host.flags == default_flags);
    stop();
}

void camera_view_accepts_direct_input_and_preserves_the_previous_value_after_errors(vmod_start_fn start, vmod_stop_fn stop) {
    Host host;
    host.language = "rus";
    auto api = host.api();
    api.capabilities |= VMOD_CAP_CAMERA_VIEW;
    const auto short_table = [&] {
        auto truncated = api;
        truncated.size = offsetof(vmod_api, set_camera_view_percent);
        return truncated;
    }();
    CHECK(start(&short_table) == VMOD_OK);
    host.show();
    CHECK(!host.has_text("Обзор камеры (0–30%)"));
    stop();
    auto previous = api;
    previous.capabilities &= ~VMOD_CAP_CAMERA_VIEW;
    host.settings["camera-view-percent"] = "23";
    CHECK(start(&previous) == VMOD_OK && host.camera_view == 0);
    host.show();
    CHECK(!host.labels.contains(8) && host.labels[7] == "Выкл.");
    host.click(7);
    CHECK(host.settings["fast-loading"] == "true" && host.settings["camera-view-percent"] == "23");
    stop();
    host.settings.clear();
    host.saves = 0;
    CHECK(start(&api) == VMOD_OK && host.camera_view == 0);
    host.show();
    CHECK(host.has_text("Обзор камеры (0–30%)") && host.labels[8] == "0" && host.control_kinds[8] == VMOD_MENU_EDIT);
    for (const auto invalid : {"", "-1", "31", "12.5", "15%", "word"}) {
        host.click(8, invalid);
        CHECK(host.saves == 0 && host.labels[8] == "0" && host.has_text("Введите целое число от 0 до 30."));
    }
    host.refuse_save = true;
    host.click(8, "18");
    CHECK(host.camera_view == 0 && host.labels[8] == "0");
    host.refuse_save = false;
    host.refuse_camera = true;
    host.click(8, "30");
    CHECK(host.settings["camera-view-percent"] == "30" && host.camera_view == 0 && host.labels[8] == "30");
    host.refuse_camera = false;
    const auto deadline = Clock::now() + 3s;
    while (host.camera_view != 30 && Clock::now() < deadline) {
        std::this_thread::sleep_for(5ms);
        host.tick();
    }
    CHECK(host.camera_view == 30);
    const auto saves = host.saves;
    host.click(8, "30");
    CHECK(host.saves == saves);
    stop();
    host.camera_view = 0;
    CHECK(start(&api) == VMOD_OK && host.camera_view == 30);
    host.show();
    host.click(8, "0");
    CHECK(host.settings["camera-view-percent"] == "0" && host.camera_view == 0 && host.labels[8] == "0");
    stop();
}

void wait_for_retry(Host& host, std::chrono::milliseconds frame_interval) {
    const auto calls = host.calls;
    const auto previous_attempt = host.last_apply;
    const auto deadline = previous_attempt + 3s;
    while (host.calls == calls && Clock::now() < deadline) {
        std::this_thread::sleep_for(frame_interval);
        host.tick();
    }
    const auto elapsed = host.last_apply - previous_attempt;
    CHECK(host.calls == calls + 1 && elapsed >= 1s && elapsed < 1s + frame_interval + 350ms);
    std::printf("Retry after %lld ms at a nominal %lld ms callback interval.\n",
                static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()),
                static_cast<long long>(frame_interval.count()));
}

void retries_follow_elapsed_time_and_recover(vmod_start_fn start, vmod_stop_fn stop,
                                             std::chrono::milliseconds frame_interval) {
    Host host;
    auto api = host.api();
    CHECK(start(&api) == VMOD_OK);
    host.show();
    host.patch_result = VMOD_DUPLICATE;
    host.click(7);
    CHECK(host.has_text(retrying_notice) && host.flags == default_flags);
    CHECK(host.settings["fast-loading"] == "true" && host.labels[7] == "On" && host.saves == 1);
    CHECK(host.logs.size() == 1);
    wait_for_retry(host, frame_interval);
    CHECK(host.has_text(retrying_notice) && host.logs.size() == 1 && host.flags == default_flags);
    host.patch_result = VMOD_OK;
    wait_for_retry(host, frame_interval);
    CHECK(host.flags == (default_flags | VMOD_TWEAK_FAST_LOADING) && host.saves == 1);
    CHECK(!host.has_text(retrying_notice) && host.has_text(launch_confirmation));
    stop();
}

void rejected_application_stays_saved_without_retry(vmod_start_fn start, vmod_stop_fn stop) {
    Host host;
    auto api = host.api();
    CHECK(start(&api) == VMOD_OK);
    host.show();
    host.patch_result = VMOD_NOT_SUPPORTED;
    host.click(6);
    CHECK(host.settings["hide-gameplay-buttons"] == "false" && host.flags == default_flags);
    CHECK(host.has_text(rejected_notice) && !host.has_text(retrying_notice) && host.logs.size() == 1);
    const auto calls = host.calls;
    std::this_thread::sleep_until(host.last_apply + 1100ms);
    host.tick();
    CHECK(host.calls == calls && host.logs.size() == 1 && host.has_text(rejected_notice));
    host.patch_result = VMOD_OK;
    host.click(1);
    CHECK(host.flags == (default_flags & ~(VMOD_TWEAK_BACKGROUND_PLAY | VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS)));
    CHECK(host.has_text(live_confirmation) && !host.has_text(rejected_notice));
    stop();
}

void legacy_unlock_settings_are_ignored(vmod_start_fn start, vmod_stop_fn stop, Host& host, const vmod_api& api) {
    host.settings.clear();
    const auto legacy_profiles = std::string(64, 'a') + ":01";
    host.settings["unlock-profiles"] = legacy_profiles;
    CHECK(!api.get_game_profile);
    CHECK(start(&api) == VMOD_OK && host.flags == default_flags);
    const auto calls = host.calls;
    for (unsigned index = 0; index < 120; ++index) host.tick();
    CHECK(host.calls == calls);
    host.show();
    CHECK(host.visible && host.labels.size() == 6 && !host.labels.contains(4));
    const auto saves = host.saves;
    host.click(4);
    CHECK(host.visible && host.saves == saves && host.calls == calls);
    host.click(1);
    CHECK(host.flags == (VMOD_TWEAK_HIDE_TUTORIALS | VMOD_TWEAK_SKIP_INTRO | VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS));
    CHECK(host.settings["unlock-profiles"] == legacy_profiles);
    stop();
    CHECK(host.flags == 0 && !host.frame && !host.open && !host.visible);
}

void settings_follow_language_without_changing_preferences(vmod_start_fn start, vmod_stop_fn stop) {
    Host host;
    host.language = "rus";
    auto api = host.api();
    CHECK(start(&api) == VMOD_OK);
    host.show();
    CHECK(host.title == "Дополнительно");
    CHECK(host.labels[1] == "Вкл." && host.labels[2] == "Выкл." && host.labels[3] == "Вкл.");
    for (const auto text : {"Без автоматической паузы", "Подсказки обучения", "Пропуск заставки и логотипа", "Назад",
         "Изменения сохраняются автоматически."}) {
        CHECK(host.has_text(text));
    }
    host.click(7);
    CHECK(host.has_text("Настройки сохранены. Изменение вступит в силу при следующем запуске."));
    host.click(7);
    host.refuse_save = true;
    host.click(1);
    CHECK(host.labels[1] == "Вкл." && host.flags == default_flags);
    CHECK(host.has_text("Не удалось сохранить настройки.\nПредыдущие значения не изменены."));
    host.refuse_save = false;
    host.patch_result = VMOD_DUPLICATE;
    host.click(1);
    CHECK(host.labels[1] == "Выкл.");
    CHECK(host.has_text("Настройки сохранены, но пока не применены.\nПовторяем попытку."));
    const auto settings = host.settings;
    const auto calls = host.calls;
    const auto saves = host.saves;
    host.language = "eng";
    host.click(5);
    host.show();
    CHECK(host.title == "Tweaks" && host.labels[1] == "Off");
    CHECK(host.has_text("Back") && host.has_text(retrying_notice));
    host.language = "rus";
    host.click(5);
    host.show();
    CHECK(host.title == "Дополнительно" && host.labels[1] == "Выкл.");
    CHECK(host.settings == settings && host.calls == calls && host.saves == saves);
    host.refuse_language = true;
    host.click(5);
    host.show();
    CHECK(host.title == "Tweaks" && host.labels[1] == "Off");
    host.refuse_language = false;
    host.language = "ger";
    host.click(5);
    host.show();
    CHECK(host.title == "Tweaks" && host.labels[1] == "Off");
    host.patch_result = VMOD_OK;
    stop();
    host.language = "rus";
    api.get_menu_language = nullptr;
    CHECK(start(&api) == VMOD_OK);
    host.show();
    CHECK(host.title == "Tweaks" && host.labels[1] == "Off");
    stop();
}

}

void shipped_locales_cover_every_english_text() {
    std::vector<std::string> problems;
    const auto localization = vmod::Localization::load_directory(resource_root / "locales", problems);
    CHECK(problems.empty());
    const auto* english = localization.find_language("eng");
    CHECK(english && !english->empty());
    for (const auto& [source, text] : *english) CHECK(source == text);
    for (const auto& language : localization.language_codes()) {
        CHECK(vmod::language_coverage(localization, language).unknown.empty());
    }
    CHECK(vmod::language_coverage(localization, "rus").missing.empty());
}

void missing_locale_files_keep_english_text(vmod_start_fn start, vmod_stop_fn stop) {
    const auto shipped_resources = std::exchange(resource_root, std::filesystem::path{});
    Host host;
    host.language = "rus";
    auto api = host.api();
    CHECK(start(&api) == VMOD_OK);
    host.show();
    CHECK(host.title == "Tweaks" && host.has_text("Fast loading") && host.has_text("Back"));
    stop();
    resource_root = shipped_resources;
}

int wmain(int argc, wchar_t** argv) {
    CHECK(argc == 3);
    resource_root = argv[2];
    shipped_locales_cover_every_english_text();
    const auto dll = LoadLibraryW(argv[1]);
    CHECK(dll);
    const auto start = reinterpret_cast<vmod_start_fn>(GetProcAddress(dll, "vmod_start"));
    const auto stop = reinterpret_cast<vmod_stop_fn>(GetProcAddress(dll, "vmod_stop"));
    CHECK(start && stop);
    Host host;
    auto api = host.api();
    startup_failures(start, host, api);
    settings_page(start, stop);
    each_row_saves_one_preference_and_applies_its_flag(start, stop);
    fast_loading_persists_across_restart(start, stop);
    retries_follow_elapsed_time_and_recover(start, stop, 5ms);
    retries_follow_elapsed_time_and_recover(start, stop, 100ms);
    rejected_application_stays_saved_without_retry(start, stop);
    camera_view_accepts_direct_input_and_preserves_the_previous_value_after_errors(start, stop);
    legacy_unlock_settings_are_ignored(start, stop, host, api);
    settings_follow_language_without_changing_preferences(start, stop);
    missing_locale_files_keep_english_text(start, stop);
    FreeLibrary(dll);
}