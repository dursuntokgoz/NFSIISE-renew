#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "win32/dinput.hpp"
#include "win32/wsock32.hpp"

namespace nfs::app {

constexpr int DISPLAY_MODE_INTEGER_SCALING = 0;
constexpr int DISPLAY_MODE_BILINEAR_640X480 = 1;
constexpr int DISPLAY_MODE_ASPECT_4_3 = 2;
constexpr int DISPLAY_MODE_WIDESCREEN = 3;

struct GraphicsConfig
{
    std::string renderMode = "enhanced"; /* "classic", "enhanced", or "remaster" */
    float renderScale = 1.0F;            /* 1.0 .. 2.0 */
    bool fxaa = true;
    bool bloom = true;
    float bloomIntensity = 0.30F;        /* 0.0 .. 1.0 */
    bool sharpen = true;
    float sharpenIntensity = 0.30F;      /* 0.0 .. 1.0 */
    bool motionBlur = true;
    float motionBlurIntensity = 0.35F;   /* 0.0 .. 1.0 */
    std::string toneMapping = "aces";    /* "none", "aces", or "reinhard" */
    int anisotropy = 8;                  /* 1, 2, 4, 8, or 16 */
    bool hdTextures = true;
    bool dumpTextures = false;
};

struct Config
{
    std::string language = "auto";
    std::string renderer = "auto";
    bool startFullscreen = true;
    bool vsync = true;
    int displayMode = DISPLAY_MODE_ASPECT_4_3;
    bool trackWindowFocus = false;
    GraphicsConfig graphics{};
    win32::JoystickConfig joystick{};
    win32::NetworkSettings network{};
};

const Config& config();

std::filesystem::path configPath();

/* Builds the canonical TOML text for a configuration. */
std::string serializeConfig(const Config& config);

/* Parses TOML text on top of the C++ defaults. Missing keys keep the defaults;
 * invalid or unknown values append a message to warnings and keep the default
 * value. Throws std::runtime_error on a TOML syntax error. */
Config parseConfig(std::string_view text, std::vector<std::string>& warnings);

/* Always reads configPath(); when the file is missing it writes the canonical
 * defaults. When an existing file has missing or unknown keys it is rewritten
 * in canonical form; otherwise the file is left untouched. Applies the result
 * to the wrapper globals. A syntax error shows a message box and exits. */
void loadConfig();

/* Toggles video.display_mode between 4:3 aspect fit and experimental
 * widescreen and persists it to configPath(). Returns the new display mode,
 * or -1 if the config cannot be read or written. */
int toggleWidescreenDisplayMode();

/* Maps supported language names to the game's internal 0..5 index. */
int languageIndexFromName(std::string_view name);

/* Maps an ISO-639 locale (e.g. "de_DE") to the game's index, or -1. */
int languageIndexFromLocale(std::string_view locale);

/* Resolves "auto" from the system locale; unsupported languages fall back
 * to English (index 0). */
int resolveLanguageIndex(std::string_view language);

}

extern "C" std::int32_t getLanguage_wrap();
