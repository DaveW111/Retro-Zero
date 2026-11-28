#ifndef CP0_APP_SETTINGS_H
#define CP0_APP_SETTINGS_H

#include <array>
#include <cstddef>
#include <string>

#include <linux/input.h>

// Describes one configurable frontend input binding.
struct BindAction {
    const char *label;
    const char *env_name;
    const char *cfg_key;
    int default_key;
};

constexpr std::size_t kBindActionCount = 18;
extern const std::array<BindAction, kBindActionCount> kBindActions;

// Video view mode applied when a game starts.
enum class DefaultViewMode {
    Fullscreen,
    Aspect4x3,
    Aspect4x3SS, // 4:3, supersampled (area-averaged) instead of pixel-skipping
    Aspect3x2,
    Aspect3x2SS, // 3:2, supersampled
    Original,    // 1:1 pixels, centered; cropped if larger than the panel
};

// Persistent launcher settings mirrored to env vars before starting a core.
struct AppConfig {
    DefaultViewMode default_view_mode = DefaultViewMode::Fullscreen;
    int volume_percent = 30;
    int brightness_percent = 70;
    std::array<int, kBindActionCount> binds {};
};

// Restores built-in defaults for settings and key bindings.
void reset_app_config_defaults(AppConfig &config);

// Loads ~/.cp0-libretro.cfg when present.
void load_app_config_file(AppConfig &config);

// Saves the current launcher settings to ~/.cp0-libretro.cfg.
void save_app_config_file(const AppConfig &config);

// Publishes settings as CP0_* environment variables for the runtime/backend.
void apply_app_config_env(const AppConfig &config);

// Applies the saved brightness immediately while still in the launcher UI.
void apply_brightness_now_from_config(const AppConfig &config);

// Saves settings and applies both environment variables and live brightness.
void persist_and_apply_app_config(const AppConfig &config);

// Value stored in the config file / CP0_DEFAULT_VIEW_MODE ("fullscreen", "4:3", "4:3ss").
const char *view_mode_config_value(DefaultViewMode mode);

// Parses a config/env value; unknown values fall back to Fullscreen.
DefaultViewMode parse_view_mode(const std::string &value);

// Label shown in the settings UI.
const char *view_mode_label(DefaultViewMode mode);

// Steps to the next (+1) or previous (-1) view mode, wrapping around.
DefaultViewMode cycle_view_mode(DefaultViewMode mode, int direction);

// Converts Linux key codes to compact labels shown in the settings UI.
std::string key_name_for_code(int code);

#endif // CP0_APP_SETTINGS_H
