#pragma once

#include <string>
#include <cstdint>
#include <Windows.h>

namespace fc {

enum class ThemePreset : int {
    Mist = 0,      // Minimalist frosted translucent silver-white (matches reference video)
    Skydive = 1,   // OpenAI Skydive inspired crisp ice-blue & white glow
    Obsidian = 2,  // High-contrast dark ink with soft white rim (great for light apps)
    Pure = 3       // Ultra-subtle ghost mist for dark mode focus
};

struct ColorRGBA {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;
};

struct ThemeColors {
    ColorRGBA arrowFill;       // Main arrow interior color
    ColorRGBA arrowRim;        // Subtle high-contrast outline / specular rim
    ColorRGBA arrowShadow;     // Soft drop shadow / halo for readability on any background
    ColorRGBA trailCore;       // Main trail ribbon color (RGB, alpha controlled separately)
    ColorRGBA trailEdge;       // Subtle contrast edge / outer glow tint of trail
    float trailAlphaScale = 1.0f;
    float glowBoost = 0.0f;
};

struct AppConfig {
    ThemePreset preset = ThemePreset::Mist;

    // Geometry in logical DIPs (automatically scaled by monitor DPI)
    float arrowSize = 22.0f;        // Overall Skydive dart length in DIPs
    float trailWidth = 10.5f;       // Trail head diameter in DIPs
    float trailDurationMs = 175.0f; // Trail lifetime in milliseconds
    float trailOpacity = 0.42f;     // Peak trail opacity [0.05..1.0]
    float arrowOpacity = 0.94f;     // Rest arrow opacity [0.2..1.0]

    // Velocity-driven morph tuning (logical DIPs/sec)
    float morphStartSpeed = 240.0f; // Below this: crisp arrow for accurate clicking
    float morphFullSpeed = 1050.0f; // Above this: fully morphed into fluid trail
    float morphInMs = 42.0f;        // Fast melt into trail on swipe
    float morphOutMs = 105.0f;      // Smooth, natural bloom back to arrow on stop

    // Behavior toggles
    bool hideSystemArrow = true;
    bool pauseInFullscreen = true;
    bool clickPulse = true;
    float glowStrength = 0.18f;

    // Optional custom hex overrides
    std::string customColorHex = "#DCE4F0";
    std::string customAccentHex = "#7EC8FF";

    ThemeColors ResolveTheme() const;
};

class ConfigManager {
public:
    explicit ConfigManager(const std::wstring& path);

    bool Load();
    bool Save() const;
    // Returns true if file timestamp changed and config was reloaded
    bool PollHotReload();

    const AppConfig& Get() const { return config_; }
    AppConfig& Mutable() { return config_; }
    const std::wstring& Path() const { return path_; }

    void SetPreset(ThemePreset preset);

private:
    std::wstring path_;
    AppConfig config_;
    FILETIME lastWriteTime_{};
    bool hasWriteTime_ = false;
};

const wchar_t* PresetDisplayName(ThemePreset preset);
std::string PresetKeyName(ThemePreset preset);
ThemePreset ParsePresetKey(const std::string& key);

} // namespace fc
