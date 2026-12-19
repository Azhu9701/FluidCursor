#include "config.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <sstream>
#include <iomanip>

namespace fc {

namespace {

std::string Trim(const std::string& s) {
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::string ToLower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool ExtractJsonString(const std::string& json, const std::string& key, std::string& out) {
    std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    size_t q1 = json.find('"', pos + 1);
    if (q1 == std::string::npos) return false;
    size_t q2 = json.find('"', q1 + 1);
    if (q2 == std::string::npos) return false;
    out = json.substr(q1 + 1, q2 - q1 - 1);
    return true;
}

bool ExtractJsonFloat(const std::string& json, const std::string& key, float& out) {
    std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    size_t end = pos;
    while (end < json.size() &&
           (std::isdigit(static_cast<unsigned char>(json[end])) ||
            json[end] == '.' || json[end] == '-' || json[end] == '+')) {
        ++end;
    }
    if (end == pos) return false;
    try {
        out = std::stof(json.substr(pos, end - pos));
        return std::isfinite(out);
    } catch (...) {
        return false;
    }
}

bool ExtractJsonBool(const std::string& json, const std::string& key, bool& out) {
    std::string pat = "\"" + key + "\"";
    size_t pos = json.find(pat);
    if (pos == std::string::npos) return false;
    pos = json.find(':', pos + pat.size());
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (json.compare(pos, 4, "true") == 0) {
        out = true;
        return true;
    }
    if (json.compare(pos, 5, "false") == 0) {
        out = false;
        return true;
    }
    return false;
}

bool GetFileLastWriteTime(const std::wstring& path, FILETIME& ft) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        return false;
    }
    ft = data.ftLastWriteTime;
    return true;
}

} // namespace

const wchar_t* PresetDisplayName(ThemePreset preset) {
    switch (preset) {
    case ThemePreset::Mist:     return L"极简雾白 (视频风格)";
    case ThemePreset::Skydive:  return L"Skydive 冰蓝清透";
    case ThemePreset::Obsidian: return L"墨曜暗灰 (高对比)";
    case ThemePreset::Pure:     return L"极轻幽影 (深色专注)";
    }
    return L"极简雾白";
}

std::string PresetKeyName(ThemePreset preset) {
    switch (preset) {
    case ThemePreset::Mist:     return "mist";
    case ThemePreset::Skydive:  return "skydive";
    case ThemePreset::Obsidian: return "obsidian";
    case ThemePreset::Pure:     return "pure";
    }
    return "mist";
}

ThemePreset ParsePresetKey(const std::string& key) {
    std::string k = ToLower(Trim(key));
    if (k == "skydive") return ThemePreset::Skydive;
    if (k == "obsidian") return ThemePreset::Obsidian;
    if (k == "pure") return ThemePreset::Pure;
    return ThemePreset::Mist;
}

ThemeColors AppConfig::ResolveTheme() const {
    ThemeColors t{};
    switch (preset) {
    case ThemePreset::Mist:
        // Matches the sleek translucent cool-mist trail in the reference video,
        // tuned with balanced silver-mist midtone so it looks silky on dark screens
        // AND clearly legible on pure white windows.
        t.arrowFill   = { 0.89f, 0.91f, 0.95f, arrowOpacity };
        t.arrowRim    = { 0.20f, 0.23f, 0.30f, 0.56f };
        t.arrowShadow = { 0.04f, 0.05f, 0.08f, 0.32f };
        t.trailCore   = { 0.66f, 0.70f, 0.76f, 1.0f };
        t.trailEdge   = { 0.16f, 0.19f, 0.25f, 0.22f };
        t.trailAlphaScale = 1.0f;
        t.glowBoost = glowStrength;
        break;

    case ThemePreset::Skydive:
        // OpenAI Skydive inspired luminous ice-blue aura around a clean alabaster/sky dart
        t.arrowFill   = { 0.95f, 0.98f, 1.00f, arrowOpacity };
        t.arrowRim    = { 0.28f, 0.64f, 0.98f, 0.82f };
        t.arrowShadow = { 0.18f, 0.56f, 0.98f, 0.42f };
        t.trailCore   = { 0.72f, 0.89f, 1.00f, 1.0f };
        t.trailEdge   = { 0.22f, 0.62f, 1.00f, 0.48f };
        t.trailAlphaScale = 1.25f;
        t.glowBoost = std::max(glowStrength, 0.42f);
        break;

    case ThemePreset::Obsidian:
        // Modern charcoal ink dart with silk-white edge (Apple/Skydive dark-core aesthetic)
        t.arrowFill   = { 0.13f, 0.14f, 0.18f, std::min(1.0f, arrowOpacity + 0.04f) };
        t.arrowRim    = { 0.96f, 0.97f, 1.00f, 0.90f };
        t.arrowShadow = { 0.02f, 0.03f, 0.06f, 0.34f };
        t.trailCore   = { 0.26f, 0.29f, 0.36f, 1.0f };
        t.trailEdge   = { 0.90f, 0.93f, 0.98f, 0.34f };
        t.trailAlphaScale = 1.15f;
        t.glowBoost = glowStrength * 0.6f;
        break;

    case ThemePreset::Pure:
        // Ultra-minimalist whisper-soft translucent mist closest to raw dark-screen recording
        t.arrowFill   = { 0.82f, 0.84f, 0.88f, std::min(arrowOpacity, 0.82f) };
        t.arrowRim    = { 0.98f, 0.99f, 1.00f, 0.28f };
        t.arrowShadow = { 0.02f, 0.03f, 0.05f, 0.22f };
        t.trailCore   = { 0.76f, 0.79f, 0.84f, 1.0f };
        t.trailEdge   = { 0.08f, 0.10f, 0.14f, 0.10f };
        t.trailAlphaScale = 0.62f;
        t.glowBoost = glowStrength * 0.45f;
        break;
    }
    return t;
}

ConfigManager::ConfigManager(const std::wstring& path) : path_(path) {}

bool ConfigManager::Load() {
    std::ifstream ifs(path_);
    if (!ifs.is_open()) {
        Save();
        return false;
    }
    std::stringstream ss;
    ss << ifs.rdbuf();
    std::string content = ss.str();

    std::string presetStr;
    if (ExtractJsonString(content, "preset", presetStr)) {
        config_.preset = ParsePresetKey(presetStr);
    }
    ExtractJsonFloat(content, "arrowSize", config_.arrowSize);
    ExtractJsonFloat(content, "trailWidth", config_.trailWidth);
    ExtractJsonFloat(content, "trailDurationMs", config_.trailDurationMs);
    ExtractJsonFloat(content, "trailOpacity", config_.trailOpacity);
    ExtractJsonFloat(content, "arrowOpacity", config_.arrowOpacity);
    ExtractJsonFloat(content, "morphStartSpeed", config_.morphStartSpeed);
    ExtractJsonFloat(content, "morphFullSpeed", config_.morphFullSpeed);
    ExtractJsonFloat(content, "morphInMs", config_.morphInMs);
    ExtractJsonFloat(content, "morphOutMs", config_.morphOutMs);
    ExtractJsonBool(content, "hideSystemArrow", config_.hideSystemArrow);
    ExtractJsonBool(content, "pauseInFullscreen", config_.pauseInFullscreen);
    ExtractJsonBool(content, "clickPulse", config_.clickPulse);
    ExtractJsonFloat(content, "glowStrength", config_.glowStrength);
    ExtractJsonString(content, "customColor", config_.customColorHex);
    ExtractJsonString(content, "customAccent", config_.customAccentHex);

    // Clamp to sane bounds
    config_.arrowSize       = std::clamp(config_.arrowSize, 12.0f, 56.0f);
    config_.trailWidth      = std::clamp(config_.trailWidth, 3.0f, 32.0f);
    config_.trailDurationMs = std::clamp(config_.trailDurationMs, 60.0f, 600.0f);
    config_.trailOpacity    = std::clamp(config_.trailOpacity, 0.05f, 1.0f);
    config_.arrowOpacity    = std::clamp(config_.arrowOpacity, 0.2f, 1.0f);
    config_.morphStartSpeed = std::clamp(config_.morphStartSpeed, 40.0f, 1200.0f);
    config_.morphFullSpeed  = std::clamp(config_.morphFullSpeed, config_.morphStartSpeed + 120.0f, 4000.0f);
    config_.morphInMs       = std::clamp(config_.morphInMs, 15.0f, 300.0f);
    config_.morphOutMs      = std::clamp(config_.morphOutMs, 30.0f, 500.0f);
    config_.glowStrength    = std::clamp(config_.glowStrength, 0.0f, 1.0f);

    if (GetFileLastWriteTime(path_, lastWriteTime_)) {
        hasWriteTime_ = true;
    }
    return true;
}

bool ConfigManager::Save() const {
    std::ofstream ofs(path_, std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs << std::fixed << std::setprecision(2);
    ofs << "{\n";
    ofs << "  \"preset\": \"" << PresetKeyName(config_.preset) << "\",\n";
    ofs << "  \"arrowSize\": " << config_.arrowSize << ",\n";
    ofs << "  \"trailWidth\": " << config_.trailWidth << ",\n";
    ofs << "  \"trailDurationMs\": " << config_.trailDurationMs << ",\n";
    ofs << "  \"trailOpacity\": " << config_.trailOpacity << ",\n";
    ofs << "  \"arrowOpacity\": " << config_.arrowOpacity << ",\n";
    ofs << "  \"morphStartSpeed\": " << config_.morphStartSpeed << ",\n";
    ofs << "  \"morphFullSpeed\": " << config_.morphFullSpeed << ",\n";
    ofs << "  \"morphInMs\": " << config_.morphInMs << ",\n";
    ofs << "  \"morphOutMs\": " << config_.morphOutMs << ",\n";
    ofs << "  \"hideSystemArrow\": " << (config_.hideSystemArrow ? "true" : "false") << ",\n";
    ofs << "  \"pauseInFullscreen\": " << (config_.pauseInFullscreen ? "true" : "false") << ",\n";
    ofs << "  \"clickPulse\": " << (config_.clickPulse ? "true" : "false") << ",\n";
    ofs << "  \"glowStrength\": " << config_.glowStrength << ",\n";
    ofs << "  \"customColor\": \"" << config_.customColorHex << "\",\n";
    ofs << "  \"customAccent\": \"" << config_.customAccentHex << "\"\n";
    ofs << "}\n";
    return true;
}

bool ConfigManager::PollHotReload() {
    FILETIME ft{};
    if (!GetFileLastWriteTime(path_, ft)) return false;
    if (!hasWriteTime_ || CompareFileTime(&ft, &lastWriteTime_) != 0) {
        lastWriteTime_ = ft;
        hasWriteTime_ = true;
        return Load();
    }
    return false;
}

void ConfigManager::SetPreset(ThemePreset preset) {
    config_.preset = preset;
    Save();
    GetFileLastWriteTime(path_, lastWriteTime_);
    hasWriteTime_ = true;
}

} // namespace fc
