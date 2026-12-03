#include "Settings.hpp"

// // LEVIBATONE_PLUS_UPGRADE_V1:settings-cctype-include
#include <charconv>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <utility>
#include <fstream>
#include <sstream>

namespace levibatone::bot {

namespace {

const std::unordered_map<std::string, std::string> kDefaults{
    {"allowBreak", "true"},
    {"allowPlace", "true"},
    {"allowSprint", "true"},
    {"allowDownward", "true"},
    {"maxFallHeightNoWater", "3"},
    {"costHeuristic", "3.563"},
    {"blockPlacementPenalty", "20"},
    {"blockBreakAdditionalPenalty", "2"},
    {"jumpPenalty", "2"},
    {"walkOnWaterOnePenalty", "3"},
    {"mineGoalUpdateInterval", "5"},
    {"movementTimeoutTicks", "100"},
    {"maxNodes", "15000"},
    {"primaryTimeoutMs", "300"},
    {"failureTimeoutMs", "1500"},
    {"mineScanRadius", "24"},
    {"followRadius", "3"},
    {"followRange", "30"},
    {"followUpdateInterval", "10"},
    {"exploreForBlocks", "true"},
    {"farmReplant", "true"},
// // LEVIBATONE_PLUS_UPGRADE_V1:settings-upgrade-defaults
    {"allowParkour", "false"},
    {"allowDiagonal", "true"},
    {"allowDiagonalAscend", "false"},
    {"allowDiagonalDescend", "false"},
    {"parkourMinLength", "2"},
    {"parkourMaxLength", "4"},
    {"parkourRequiresSprint", "true"},
    {"avoidHazards", "true"},
    {"hazardPenalty", "80"},
    {"mineScanBudget", "16000"},
    {"mineTargetLimit", "64"},
    {"mineMinY", "-64"},
    {"mineMaxY", "320"},
    {"mineInclude", ""},
    {"mineExclude", ""},
    {"minePriority", "diamond_ore,deepslate_diamond_ore,emerald_ore,gold_ore,iron_ore"},
    {"buildRotation", "0"},
    {"buildMirrorX", "false"},
    {"buildMirrorZ", "false"},
    {"buildLayerStart", "0"},
    {"buildLayerEnd", "32767"},
    {"buildSkipAir", "true"},
    {"buildBottomUp", "true"},
    {"buildMaxCells", "100000"},
    {"hudPreview", "true"},
    {"hudPosX", "12"},
    {"hudPosY", "12"},
    {"routeProfile", "balanced"},
};

bool parseBool(std::string_view value) {
    return value == "true" || value == "1" || value == "on" || value == "yes";
}

std::string boolToString(bool value) { return value ? "true" : "false"; }

} // namespace

Settings &Settings::get() {
    static Settings instance;
    return instance;
}

Settings::Settings() : mValues(kDefaults) {}

bool Settings::getBool(std::string_view key, bool fallback) const {
    const auto it = mValues.find(std::string(key));
    return it == mValues.end() ? fallback : parseBool(it->second);
}

int Settings::getInt(std::string_view key, int fallback) const {
    const auto it = mValues.find(std::string(key));
    if (it == mValues.end()) return fallback;
    int result = fallback;
    const auto [ptr, ec] = std::from_chars(it->second.data(), it->second.data() + it->second.size(), result);
    return ec == std::errc{} ? result : fallback;
}

// // LEVIBATONE_PLUS_UPGRADE_V1:settings-get-string-implementation
double Settings::getDouble(std::string_view key, double fallback) const {
    const auto it = mValues.find(std::string(key));
    if (it == mValues.end()) return fallback;
    std::string text(it->second);
    char *end = nullptr;
    const double parsed = std::strtod(text.c_str(), &end);
    return (end && *end == '\0' && std::isfinite(parsed)) ? parsed : fallback;
}

std::string Settings::getString(std::string_view key, std::string fallback) const {
    const auto it = mValues.find(std::string(key));
    return it == mValues.end() ? std::move(fallback) : it->second;
}

bool Settings::has(std::string_view key) const {
    return mValues.find(std::string(key)) != mValues.end();
}

std::vector<std::string> Settings::set(std::string_view key, std::string_view value) {
    std::string keyText(key);
    const auto it = mValues.find(keyText);
    if (it == mValues.end()) {
        return {std::string("unknown setting: ") + keyText};
    }

// // LEVIBATONE_PLUS_UPGRADE_V1:settings-allow-filter-text
    const bool isBool = value == "true" || value == "false" || value == "1" || value == "0" ||
                        value == "on" || value == "off" || value == "yes" || value == "no";
    const bool isNumber = [&] {
        if (value.empty()) return false;
        std::string text(value);
        char *end = nullptr;
        const double parsed = std::strtod(text.c_str(), &end);
        return end && *end == '\0' && end != text.c_str() && std::isfinite(parsed);
    }();
    const bool isTextSetting = keyText == "routeProfile" || keyText == "mineInclude" ||
                               keyText == "mineExclude" || keyText == "minePriority";
    const bool safeText = value.size() <= 256 &&
        std::all_of(value.begin(), value.end(), [](unsigned char c) {
            return std::isalnum(c) || c == '_' || c == '-' || c == ':' || c == ',' ||
                   c == ';' || c == '.' || c == ' ';
        });
    if ((!isBool && !isNumber && !isTextSetting) || (isTextSetting && !safeText) ||
        (!isTextSetting && value.empty())) {
        return {std::string("invalid value: ") + std::string(value)};
    }
    if (keyText == "routeProfile" && value != "safe" && value != "balanced" &&
        value != "fast" && value != "parkour") {
        return {"routeProfile must be safe, balanced, fast, or parkour"};
    }
    if (keyText == "buildRotation" && value != "0" && value != "90" &&
        value != "180" && value != "270") {
        return {"buildRotation must be 0, 90, 180, or 270"};
    }

    it->second = std::string(value);
    persist();
    return {keyText + " = " + it->second};
}

void Settings::loadStore(const std::filesystem::path &path) {
    mStorePath = path;
    std::ifstream file(path);
    if (!file) return;
    std::string line;
    while (std::getline(file, line)) {
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = line.substr(0, eq);
        std::string value = line.substr(eq + 1);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
        const auto it = mValues.find(key);
        if (it != mValues.end() && !value.empty()) it->second = value;
    }
}

void Settings::persist() const {
    if (mStorePath.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(mStorePath.parent_path(), ec);
    std::ofstream file(mStorePath, std::ios::trunc);
    if (!file) return;
    for (const auto &[key, value] : mValues) {
        file << key << " = " << value << '\n';
    }
}

std::vector<std::string> Settings::list() const {
    std::vector<std::string> lines;
    lines.reserve(mValues.size());
    for (const auto &[key, value] : mValues) {
        lines.push_back(key + " = " + value);
    }
    return lines;
}

}
