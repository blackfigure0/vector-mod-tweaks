#include "preferences.hpp"

#include <cstdio>
#include <cstdlib>
#include <string_view>

#define CHECK(expression) do { if (!(expression)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::exit(EXIT_FAILURE); \
} } while (false)

using namespace tweaks;

void print_manifest_settings() {
    std::printf("{");
    const char* separator = "";
    for (const auto& setting : settings) {
        std::printf(R"(%s"%s":{"type":"bool","name":"%s","default":%s})",
                    separator, setting.key.data(), setting.label.data(),
                    setting.enabled_by_default ? "true" : "false");
        separator = ",";
    }
    std::printf(R"(%s"%s":{"type":"int","name":"%s","min":%d,"max":%d,"default":%d}})" "\n",
                separator, camera_view_key.data(), camera_view_name.data(),
                camera_view_min_percent, camera_view_max_percent, camera_view_min_percent);
}

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--manifest-settings") {
        print_manifest_settings();
        return EXIT_SUCCESS;
    }
    CHECK(argc == 1);
    Preferences defaults;
    CHECK(defaults.background_play && !defaults.show_tutorials && defaults.skip_intro && defaults.hide_gameplay_buttons && !defaults.fast_loading);
    auto fast = defaults;
    fast.fast_loading = true;
    CHECK(changed_settings(defaults, fast) == R"({"fast-loading":true})");
    CHECK(changed_settings(fast, defaults) == R"({"fast-loading":false})");
    CHECK(changed_settings(defaults, defaults) == "{}");
    auto updated = defaults;
    updated.background_play = false;
    updated.show_tutorials = true;
    updated.skip_intro = false;
    updated.hide_gameplay_buttons = false;
    CHECK(changed_settings(defaults, updated)
        == R"({"background-play":false,"show-tutorials":true,"skip-intro":false,"hide-gameplay-buttons":false})");
    updated = defaults;
    updated.hide_gameplay_buttons = false;
    CHECK(changed_settings(defaults, updated) == R"({"hide-gameplay-buttons":false})");
    CHECK(changed_settings(updated, defaults) == R"({"hide-gameplay-buttons":true})");
    auto wider = defaults;
    wider.camera_view_percent = 30;
    CHECK(changed_settings(defaults, wider) == R"({"camera-view-percent":30})");
    CHECK(changed_settings(wider, defaults) == R"({"camera-view-percent":0})");
}