#include "app/config.hpp"

#include "app/wrapper.hpp"
#include "win32/path.hpp"

#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>

namespace nfs::app {

namespace {

constexpr std::string_view CONFIG_HEADER = "# NFS II SE configuration\n"
                                            "# This file is created with defaults when missing; edit and restart the game.\n"
                                            "#\n"
                                            "# language: auto (system language, English fallback), english, german, french, spanish, italian or swedish\n"
                                            "# video.renderer: auto, opengl2 or gles2\n"
                                            "# video.start_fullscreen: start in desktop fullscreen (Alt+Enter toggles)\n"
                                            "# video.full_hd: render internally at native Full HD (minimum 1920x1080 on desktop, native pixels on 1440p/4K/mobile)\n"
                                            "# video.display_mode: 0 = integer scaling 640x480, 1 = bilinear scaled 640x480 (4:3), 2 = 4:3 aspect fit, 3 = Full HD widescreen hor+ (default, fills 16:9 / 20:9 / 21:9)\n"
                                            "# graphics.render_mode: classic (original GL2 look), enhanced (Next-Gen GL 3.3 / GLES 3.0 lighting/SSAO/SSR/Bloom/ACES/AF/HD), remaster (3D PBR when available)\n"
                                            "# graphics.render_scale: internal supersampling multiplier (1.0 .. 2.0)\n"
                                            "# graphics.tone_mapping: none, aces or reinhard\n"
                                            "# graphics.anisotropy: 1, 2, 4, 8 or 16\n"
                                            "# network.port: TCP port used for network play\n"
                                            "\n";

Config g_config{};

constexpr std::array<std::string_view, 6> LANGUAGE_NAMES = {
    "english",
    "german",
    "french",
    "spanish",
    "italian",
    "swedish",
};

constexpr std::array<std::string_view, 6> LANGUAGE_LOCALE_CODES = {
    "en",
    "de",
    "fr",
    "es",
    "it",
    "sv",
};

char asciiLower(char character)
{
    if (character >= 'A' && character <= 'Z')
    {
        return static_cast<char>(character - 'A' + 'a');
    }
    return character;
}

bool localePrimaryMatches(std::string_view locale, std::string_view code)
{
    const std::size_t separator = locale.find_first_of("_-");
    std::string_view primary = separator == std::string_view::npos ? locale : locale.substr(0, separator);
    if (primary.size() != code.size())
    {
        return false;
    }
    for (std::size_t index = 0; index < code.size(); ++index)
    {
        if (asciiLower(primary[index]) != code[index])
        {
            return false;
        }
    }
    return true;
}

int systemLanguageIndex()
{
    int localeCount = 0;
    SDL_Locale** locales = SDL_GetPreferredLocales(&localeCount);
    int result = 0;
    if (locales != nullptr)
    {
        if (localeCount > 0 && locales[0] != nullptr && locales[0]->language != nullptr)
        {
            const int index = languageIndexFromLocale(locales[0]->language);
            if (index >= 0)
            {
                result = index;
            }
        }
        SDL_free(locales);
    }
    return result;
}

std::string joined(std::string_view section, std::string_view key)
{
    if (section.empty())
    {
        return std::string(key);
    }

    std::string result(section);
    result += '.';
    result += key;
    return result;
}

void warn(std::vector<std::string>& warnings, std::string message)
{
    warnings.push_back(std::move(message));
}

void warnUnknownKeys(const toml::table& table, std::string_view section, std::initializer_list<std::string_view> known, std::vector<std::string>& warnings)
{
    for (const auto& entry : table)
    {
        const std::string_view key = entry.first.str();
        bool found = false;
        for (const std::string_view candidate : known)
        {
            if (key == candidate)
            {
                found = true;
                break;
            }
        }

        if (!found)
        {
            warn(warnings, joined(section, key) + ": unknown key");
        }
    }
}

const toml::table* section(const toml::table& table, std::string_view name, std::vector<std::string>& warnings)
{
    const toml::node* node = table.get(name);
    if (node == nullptr)
    {
        return nullptr;
    }

    const toml::table* result = node->as_table();
    if (result == nullptr)
    {
        warn(warnings, std::string(name) + ": expected table");
    }
    return result;
}

std::int64_t readInt(const toml::table& table, std::string_view key, std::int64_t fallback, std::string_view sectionName, std::vector<std::string>& warnings)
{
    const toml::node* node = table.get(key);
    if (node == nullptr)
    {
        return fallback;
    }

    if (const auto value = node->value<std::int64_t>())
    {
        return *value;
    }

    warn(warnings, joined(sectionName, key) + ": expected integer");
    return fallback;
}

std::int64_t readIntRange(const toml::table& table, std::string_view key, std::int64_t fallback, std::int64_t minimum, std::int64_t maximum, std::string_view sectionName, std::vector<std::string>& warnings)
{
    const std::int64_t value = readInt(table, key, fallback, sectionName, warnings);
    if (value < minimum || value > maximum)
    {
        warn(warnings, joined(sectionName, key) + ": expected " + std::to_string(minimum) + ".." + std::to_string(maximum));
        return fallback;
    }
    return value;
}

float readFloatRange(const toml::table& table, std::string_view key, float fallback, float minimum, float maximum, std::string_view sectionName, std::vector<std::string>& warnings)
{
    const toml::node* node = table.get(key);
    if (node == nullptr)
    {
        return fallback;
    }

    std::optional<double> raw = node->value<double>();
    if (!raw)
    {
        if (const auto intVal = node->value<std::int64_t>())
        {
            raw = static_cast<double>(*intVal);
        }
    }
    if (!raw)
    {
        warn(warnings, joined(sectionName, key) + ": expected number");
        return fallback;
    }

    const float value = static_cast<float>(*raw);
    if (!(value >= minimum && value <= maximum))
    {
        warn(warnings, joined(sectionName, key) + ": out of range");
        return fallback;
    }
    return value;
}

bool readBool(const toml::table& table, std::string_view key, bool fallback, std::string_view sectionName, std::vector<std::string>& warnings)
{
    const toml::node* node = table.get(key);
    if (node == nullptr)
    {
        return fallback;
    }

    if (const auto value = node->value<bool>())
    {
        return *value;
    }

    warn(warnings, joined(sectionName, key) + ": expected boolean");
    return fallback;
}

std::string readString(const toml::table& table, std::string_view key, std::string_view fallback, std::string_view sectionName, std::vector<std::string>& warnings)
{
    const toml::node* node = table.get(key);
    if (node == nullptr)
    {
        return std::string(fallback);
    }

    if (const auto value = node->value<std::string_view>())
    {
        return std::string(*value);
    }

    warn(warnings, joined(sectionName, key) + ": expected string");
    return std::string(fallback);
}

std::optional<std::vector<std::int32_t>> readIntArray(const toml::table& table, std::string_view key, std::string_view sectionName, std::vector<std::string>& warnings)
{
    const toml::node* node = table.get(key);
    if (node == nullptr)
    {
        return std::nullopt;
    }

    const toml::array* array = node->as_array();
    if (array == nullptr)
    {
        warn(warnings, joined(sectionName, key) + ": expected array");
        return std::nullopt;
    }

    std::vector<std::int32_t> result;
    result.reserve(array->size());
    for (const auto& element : *array)
    {
        const auto value = element.value<std::int64_t>();
        if (!value || !std::in_range<std::int32_t>(*value))
        {
            warn(warnings, joined(sectionName, key) + ": expected an array of integers");
            return std::nullopt;
        }
        result.push_back(static_cast<std::int32_t>(*value));
    }
    return result;
}

void applyIntArray(const toml::table& table, std::string_view key, std::string_view sectionName, std::span<std::int32_t> output, std::vector<std::string>& warnings)
{
    const std::optional<std::vector<std::int32_t>> values = readIntArray(table, key, sectionName, warnings);
    if (!values)
    {
        return;
    }

    if (values->size() != output.size())
    {
        warn(warnings, joined(sectionName, key) + ": expected " + std::to_string(output.size()) + " integers");
        return;
    }

    std::copy(values->begin(), values->end(), output.begin());
}

void applyJoystick(const toml::table& table, win32::JoystickConfig& config, std::size_t index, std::vector<std::string>& warnings)
{
    const std::string path = "input.joystick." + std::to_string(index);
    warnUnknownKeys(table, path, {"axes", "dpad_buttons", "esc_button", "reset_button"}, warnings);

    applyIntArray(table, "axes", path, std::span<std::int32_t>(config.axes[index].data(), config.axes[index].size()), warnings);
    applyIntArray(table, "dpad_buttons", path, std::span<std::int32_t>(config.dpadButtons[index].data(), config.dpadButtons[index].size()), warnings);

    config.escapeButton[index] = static_cast<std::int32_t>(readIntRange(table, "esc_button", config.escapeButton[index], -1, 31, path, warnings));
    config.resetButton[index] = static_cast<std::int32_t>(readIntRange(table, "reset_button", config.resetButton[index], -1, 31, path, warnings));
}

toml::array intArray(std::span<const std::int32_t> values)
{
    toml::array result;
    for (const std::int32_t value : values)
    {
        result.push_back(static_cast<std::int64_t>(value));
    }
    return result;
}

toml::table joystickTable(const win32::JoystickConfig& config, std::size_t index)
{
    toml::table result;
    result.insert_or_assign("axes", intArray(config.axes[index]));
    result.insert_or_assign("dpad_buttons", intArray(config.dpadButtons[index]));
    result.insert_or_assign("esc_button", static_cast<std::int64_t>(config.escapeButton[index]));
    result.insert_or_assign("reset_button", static_cast<std::int64_t>(config.resetButton[index]));
    return result;
}

toml::table configTable(const Config& config)
{
    toml::table root;
    root.insert_or_assign("language", config.language);

    toml::table video;
    video.insert_or_assign("display_mode", static_cast<std::int64_t>(config.displayMode));
    video.insert_or_assign("full_hd", config.fullHd);
    video.insert_or_assign("renderer", config.renderer);
    video.insert_or_assign("start_fullscreen", config.startFullscreen);
    video.insert_or_assign("vsync", config.vsync);
    root.insert_or_assign("video", std::move(video));

    toml::table graphics;
    graphics.insert_or_assign("anisotropy", static_cast<std::int64_t>(config.graphics.anisotropy));
    graphics.insert_or_assign("bloom", config.graphics.bloom);
    graphics.insert_or_assign("bloom_intensity", static_cast<double>(config.graphics.bloomIntensity));
    graphics.insert_or_assign("dump_textures", config.graphics.dumpTextures);
    graphics.insert_or_assign("exposure", static_cast<double>(config.graphics.exposure));
    graphics.insert_or_assign("fxaa", config.graphics.fxaa);
    graphics.insert_or_assign("hd_textures", config.graphics.hdTextures);
    graphics.insert_or_assign("motion_blur", config.graphics.motionBlur);
    graphics.insert_or_assign("motion_blur_intensity", static_cast<double>(config.graphics.motionBlurIntensity));
    graphics.insert_or_assign("msaa", static_cast<std::int64_t>(config.graphics.msaa));
    graphics.insert_or_assign("per_pixel_lighting", config.graphics.perPixelLighting);
    graphics.insert_or_assign("render_mode", config.graphics.renderMode);
    graphics.insert_or_assign("render_scale", static_cast<double>(config.graphics.renderScale));
    graphics.insert_or_assign("sharpen", config.graphics.sharpen);
    graphics.insert_or_assign("sharpen_intensity", static_cast<double>(config.graphics.sharpenIntensity));
    graphics.insert_or_assign("ssao", config.graphics.ssao);
    graphics.insert_or_assign("ssao_intensity", static_cast<double>(config.graphics.ssaoIntensity));
    graphics.insert_or_assign("ssr", config.graphics.ssr);
    graphics.insert_or_assign("ssr_intensity", static_cast<double>(config.graphics.ssrIntensity));
    graphics.insert_or_assign("tone_mapping", config.graphics.toneMapping);
    root.insert_or_assign("graphics", std::move(graphics));

    toml::table joystick;
    joystick.insert_or_assign("0", joystickTable(config.joystick, 0));
    joystick.insert_or_assign("1", joystickTable(config.joystick, 1));

    toml::table input;
    input.insert_or_assign("deadzone", config.joystick.applyDeadzone);
    input.insert_or_assign("disable_axes_in_menu", config.joystick.disableAxesInMenu);
    input.insert_or_assign("joystick", std::move(joystick));
    input.insert_or_assign("track_window_focus", config.trackWindowFocus);
    root.insert_or_assign("input", std::move(input));

    toml::table network;
    network.insert_or_assign("port", static_cast<std::int64_t>(config.network.port));
    root.insert_or_assign("network", std::move(network));

    return root;
}

bool sameSchema(const toml::table& existing, const toml::table& canonical)
{
    if (existing.size() != canonical.size())
    {
        return false;
    }

    for (const auto& [key, expectedNode] : canonical)
    {
        const toml::node* actualNode = existing.get(key);
        if (actualNode == nullptr)
        {
            return false;
        }

        const toml::table* expectedTable = expectedNode.as_table();
        const toml::table* actualTable = actualNode->as_table();
        if (expectedTable == nullptr)
        {
            if (actualTable != nullptr)
            {
                return false;
            }
        }
        else if (actualTable == nullptr || !sameSchema(*actualTable, *expectedTable))
        {
            return false;
        }
    }
    return true;
}

void applyRoot(const toml::table& root, Config& config, std::vector<std::string>& warnings)
{
    warnUnknownKeys(root, "", {"language", "video", "graphics", "input", "network"}, warnings);

    const std::string defaultLanguage = config.language;
    config.language = readString(root, "language", config.language, "", warnings);
    if (config.language != "auto" && languageIndexFromName(config.language) < 0)
    {
        warn(warnings, "language: unknown language \"" + config.language + "\" (expected auto, english, german, french, spanish, italian or swedish)");
        config.language = defaultLanguage;
    }

    if (const toml::table* video = section(root, "video", warnings))
    {
        warnUnknownKeys(*video, "video", {"renderer", "start_fullscreen", "vsync", "full_hd", "display_mode"}, warnings);

        const std::string defaultRenderer = config.renderer;
        config.renderer = readString(*video, "renderer", config.renderer, "video", warnings);
        if (config.renderer != "auto" && config.renderer != "opengl2" && config.renderer != "gles2")
        {
            warn(warnings, "video.renderer: unknown renderer \"" + config.renderer + "\" (expected auto, opengl2 or gles2)");
            config.renderer = defaultRenderer;
        }

        config.startFullscreen = readBool(*video, "start_fullscreen", config.startFullscreen, "video", warnings);
        config.vsync = readBool(*video, "vsync", config.vsync, "video", warnings);
        config.fullHd = readBool(*video, "full_hd", config.fullHd, "video", warnings);
        config.displayMode = static_cast<int>(readIntRange(
            *video,
            "display_mode",
            config.displayMode,
            DISPLAY_MODE_INTEGER_SCALING,
            DISPLAY_MODE_WIDESCREEN,
            "video",
            warnings));
    }

    if (const toml::table* graphics = section(root, "graphics", warnings))
    {
        warnUnknownKeys(
            *graphics,
            "graphics",
            {"render_mode", "render_scale", "msaa", "per_pixel_lighting", "ssao", "ssao_intensity", "ssr", "ssr_intensity", "fxaa", "bloom", "bloom_intensity", "sharpen", "sharpen_intensity", "motion_blur", "motion_blur_intensity", "exposure", "tone_mapping", "anisotropy", "hd_textures", "dump_textures"},
            warnings);

        const std::string defaultMode = config.graphics.renderMode;
        config.graphics.renderMode = readString(*graphics, "render_mode", config.graphics.renderMode, "graphics", warnings);
        if (config.graphics.renderMode != "classic" &&
            config.graphics.renderMode != "enhanced" &&
            config.graphics.renderMode != "remaster")
        {
            warn(warnings, "graphics.render_mode: unknown mode \"" + config.graphics.renderMode + "\" (expected classic, enhanced or remaster)");
            config.graphics.renderMode = defaultMode;
        }

        config.graphics.renderScale = readFloatRange(*graphics, "render_scale", config.graphics.renderScale, 1.0F, 2.0F, "graphics", warnings);

        const int defaultMsaa = config.graphics.msaa;
        const int parsedMsaa = static_cast<int>(readIntRange(*graphics, "msaa", defaultMsaa, 0, 8, "graphics", warnings));
        if (parsedMsaa == 0 || parsedMsaa == 2 || parsedMsaa == 4 || parsedMsaa == 8)
        {
            config.graphics.msaa = parsedMsaa;
        }
        else
        {
            warn(warnings, "graphics.msaa: expected 0, 2, 4 or 8");
            config.graphics.msaa = defaultMsaa;
        }

        config.graphics.perPixelLighting = readBool(*graphics, "per_pixel_lighting", config.graphics.perPixelLighting, "graphics", warnings);
        config.graphics.ssao = readBool(*graphics, "ssao", config.graphics.ssao, "graphics", warnings);
        config.graphics.ssaoIntensity = readFloatRange(*graphics, "ssao_intensity", config.graphics.ssaoIntensity, 0.0F, 1.0F, "graphics", warnings);
        config.graphics.ssr = readBool(*graphics, "ssr", config.graphics.ssr, "graphics", warnings);
        config.graphics.ssrIntensity = readFloatRange(*graphics, "ssr_intensity", config.graphics.ssrIntensity, 0.0F, 1.0F, "graphics", warnings);
        config.graphics.fxaa = readBool(*graphics, "fxaa", config.graphics.fxaa, "graphics", warnings);
        config.graphics.bloom = readBool(*graphics, "bloom", config.graphics.bloom, "graphics", warnings);
        config.graphics.bloomIntensity = readFloatRange(*graphics, "bloom_intensity", config.graphics.bloomIntensity, 0.0F, 1.0F, "graphics", warnings);
        config.graphics.sharpen = readBool(*graphics, "sharpen", config.graphics.sharpen, "graphics", warnings);
        config.graphics.sharpenIntensity = readFloatRange(*graphics, "sharpen_intensity", config.graphics.sharpenIntensity, 0.0F, 1.0F, "graphics", warnings);
        config.graphics.motionBlur = readBool(*graphics, "motion_blur", config.graphics.motionBlur, "graphics", warnings);
        config.graphics.motionBlurIntensity = readFloatRange(*graphics, "motion_blur_intensity", config.graphics.motionBlurIntensity, 0.0F, 1.0F, "graphics", warnings);
        config.graphics.exposure = readFloatRange(*graphics, "exposure", config.graphics.exposure, 0.5F, 1.8F, "graphics", warnings);

        const std::string defaultToneMapping = config.graphics.toneMapping;
        config.graphics.toneMapping = readString(*graphics, "tone_mapping", config.graphics.toneMapping, "graphics", warnings);
        if (config.graphics.toneMapping != "none" &&
            config.graphics.toneMapping != "aces" &&
            config.graphics.toneMapping != "reinhard")
        {
            warn(warnings, "graphics.tone_mapping: unknown tone_mapping \"" + config.graphics.toneMapping + "\" (expected none, aces or reinhard)");
            config.graphics.toneMapping = defaultToneMapping;
        }

        const int defaultAniso = config.graphics.anisotropy;
        const int parsedAniso = static_cast<int>(readIntRange(*graphics, "anisotropy", defaultAniso, 1, 16, "graphics", warnings));
        if (parsedAniso == 1 || parsedAniso == 2 || parsedAniso == 4 || parsedAniso == 8 || parsedAniso == 16)
        {
            config.graphics.anisotropy = parsedAniso;
        }
        else
        {
            warn(warnings, "graphics.anisotropy: expected 1, 2, 4, 8 or 16");
            config.graphics.anisotropy = defaultAniso;
        }

        config.graphics.hdTextures = readBool(*graphics, "hd_textures", config.graphics.hdTextures, "graphics", warnings);
        config.graphics.dumpTextures = readBool(*graphics, "dump_textures", config.graphics.dumpTextures, "graphics", warnings);
    }

    if (const toml::table* input = section(root, "input", warnings))
    {
        warnUnknownKeys(*input, "input", {"track_window_focus", "deadzone", "disable_axes_in_menu", "joystick"}, warnings);

        config.trackWindowFocus = readBool(*input, "track_window_focus", config.trackWindowFocus, "input", warnings);
        config.joystick.applyDeadzone = readBool(*input, "deadzone", config.joystick.applyDeadzone, "input", warnings);
        config.joystick.disableAxesInMenu = readBool(*input, "disable_axes_in_menu", config.joystick.disableAxesInMenu, "input", warnings);

        if (const toml::table* joystick = section(*input, "joystick", warnings))
        {
            warnUnknownKeys(*joystick, "input.joystick", {"0", "1"}, warnings);
            if (const toml::table* first = section(*joystick, "0", warnings))
            {
                applyJoystick(*first, config.joystick, 0, warnings);
            }
            if (const toml::table* second = section(*joystick, "1", warnings))
            {
                applyJoystick(*second, config.joystick, 1, warnings);
            }
        }
    }

    if (const toml::table* network = section(root, "network", warnings))
    {
        warnUnknownKeys(*network, "network", {"port"}, warnings);

        config.network.port = static_cast<std::uint16_t>(readIntRange(*network, "port", config.network.port, 1, 65535, "network", warnings));
    }
}

void applyConfig(const Config& config)
{
    g_startFullscreen = config.startFullscreen;
    g_vsync = config.vsync ? 1 : 0;
    g_displayMode = config.displayMode;
    g_trackWindowFocus = config.trackWindowFocus;

    if (!setRendererRequest(config.renderer))
    {
        std::fprintf(stderr, "config: unsupported renderer '%s', using auto\n", config.renderer.c_str());
        setRendererRequest("auto");
    }

    nfs::win32::joystickConfig() = config.joystick;
    nfs::win32::setNetworkSettings(config.network);
}

std::optional<std::string> readConfigFile(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        return std::nullopt;
    }

    std::string text(std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{});
    if (file.bad())
    {
        return std::nullopt;
    }
    return text;
}

bool writeConfigFile(const std::filesystem::path& path, std::string_view text)
{
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file)
    {
        return false;
    }
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.flush();
    return static_cast<bool>(file);
}

Config parseConfigText(std::string_view text, std::vector<std::string>& warnings, bool* schemaMatches, bool* hasFullHdKey = nullptr)
{
    Config config{};

    toml::table root;
    try
    {
        root = toml::parse(text);
    }
    catch (const toml::parse_error& error)
    {
        throw std::runtime_error(std::string("TOML parse error: ") + error.what());
    }

    if (hasFullHdKey != nullptr)
    {
        const toml::table* videoTable = root.get_as<toml::table>("video");
        *hasFullHdKey = videoTable != nullptr && videoTable->get("full_hd") != nullptr;
    }

    applyRoot(root, config, warnings);
    if (schemaMatches != nullptr)
    {
        *schemaMatches = sameSchema(root, configTable(config));
    }
    return config;
}

}

const Config& config()
{
    return g_config;
}

int languageIndexFromName(std::string_view name)
{
    for (std::size_t index = 0; index < LANGUAGE_NAMES.size(); ++index)
    {
        if (name == LANGUAGE_NAMES[index])
        {
            return static_cast<int>(index);
        }
    }
    return -1;
}

int languageIndexFromLocale(std::string_view locale)
{
    for (std::size_t index = 0; index < LANGUAGE_LOCALE_CODES.size(); ++index)
    {
        if (localePrimaryMatches(locale, LANGUAGE_LOCALE_CODES[index]))
        {
            return static_cast<int>(index);
        }
    }
    return -1;
}

int resolveLanguageIndex(std::string_view language)
{
    if (language.empty() || language == "auto")
    {
        return systemLanguageIndex();
    }
    const int index = languageIndexFromName(language);
    return index >= 0 ? index : 0;
}

std::filesystem::path configPath()
{
    return nfs::win32::resolvePath(nfs::win32::settingsDirectory() / "nfs2se.toml");
}

std::string serializeConfig(const Config& config)
{
    std::ostringstream stream;
    stream << CONFIG_HEADER << configTable(config) << '\n';
    return stream.str();
}

Config parseConfig(std::string_view text, std::vector<std::string>& warnings)
{
    return parseConfigText(text, warnings, nullptr);
}

void loadConfig()
{
    std::vector<std::string> warnings;
    const std::filesystem::path path = configPath();

    std::error_code error;
    const bool exists = std::filesystem::exists(path, error);
    Config loaded{};
    if (!exists)
    {
        if (!writeConfigFile(path, serializeConfig(loaded)))
        {
            warn(warnings, "cannot create " + nfs::win32::pathToUtf8(path) + ", using built-in defaults");
        }
    }
    else if (const std::optional<std::string> fileText = readConfigFile(path))
    {
        bool schemaMatches = true;
        bool hasFullHdKey = false;
        try
        {
            loaded = parseConfigText(*fileText, warnings, &schemaMatches, &hasFullHdKey);
        }
        catch (const std::runtime_error& parseError)
        {
            const std::string message = "Cannot parse configuration file \"" + nfs::win32::pathToUtf8(path) + "\":\n" + parseError.what();
            std::fprintf(stderr, "config: %s\n", message.c_str());
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Need For Speed II SE", message.c_str(), nullptr);
            std::exit(1);
        }
        /* One-time migration for configs generated before Full HD widescreen became default. */
        if (!hasFullHdKey && loaded.displayMode == DISPLAY_MODE_ASPECT_4_3)
        {
            loaded.displayMode = DISPLAY_MODE_WIDESCREEN;
            schemaMatches = false;
        }
        if (!schemaMatches && !writeConfigFile(path, serializeConfig(loaded)))
        {
            warn(warnings, "cannot update " + nfs::win32::pathToUtf8(path));
        }
    }
    else
    {
        warn(warnings, "cannot read " + nfs::win32::pathToUtf8(path) + ", using built-in defaults");
    }

    g_config = loaded;
    for (const std::string& message : warnings)
    {
        std::fprintf(stderr, "config: %s\n", message.c_str());
    }
    applyConfig(g_config);
}

int toggleWidescreenDisplayMode()
{
    Config updated{};
    const std::filesystem::path path = configPath();
    std::error_code error;
    if (std::filesystem::exists(path, error))
    {
        const std::optional<std::string> text = readConfigFile(path);
        if (!text)
        {
            return -1;
        }
        std::vector<std::string> warnings;
        try
        {
            updated = parseConfigText(*text, warnings, nullptr);
        }
        catch (const std::runtime_error&)
        {
            return -1;
        }
    }

    const int newMode = updated.displayMode == DISPLAY_MODE_WIDESCREEN ? DISPLAY_MODE_ASPECT_4_3 : DISPLAY_MODE_WIDESCREEN;
    updated.displayMode = newMode;
    if (!writeConfigFile(path, serializeConfig(updated)))
    {
        return -1;
    }

    return newMode;
}

}

extern "C" std::int32_t getLanguage_wrap()
{
    return nfs::app::resolveLanguageIndex(nfs::app::config().language);
}
