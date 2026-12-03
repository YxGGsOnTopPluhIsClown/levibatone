#include "Settings.hpp"

#include <charconv>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <utility>

namespace levibatone::bot {

namespace {

const std::unordered_map<std::string, std::string> kDefaults{
    {"command", ""},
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
    {"schematicSkipAir", "false"},
    {"schematicMaxBlocks", "100000"},
    {"schematicPlaceCooldownTicks", "4"},
    {"allowParkour", "false"},
    {"parkourMaxJumpBlocks", "4"},
    {"hudX", "12"},
    {"hudY", "12"},
    {"hudScale", "1.0"},
    {"hudWidth", "300"},
    {"hudHeight", "80"},
    {"hudShowCommandOutput", "true"},
    {"hudVisible", "true"},
    {"showStartStopButton", "true"}, // retained for settings-file migration
    {"showStopButton", "true"},
    {"showPauseResumeButton", "true"},
    {"pauseButtonWidth", "2.4"},
    {"pauseButtonHeight", "1.0"},
    {"debugEnabled", "false"},
    {"hudAccentColor", "#55FF55"},
    {"hudTextColor", "#FFFFFF"},
    {"hudInfoColor", "#AAAAAA"},
    {"hudOutputColor", "#FFFF00"},
    {"debugTextColor", "#FFFFFF"},
    {"stopButtonWidth", "1.4"},
    {"stopButtonHeight", "1.0"},
    {"debugX", "12"},
    {"debugY", "220"},
    {"debugScale", "1.0"},
    {"debugWidth", "360"},
    {"debugHeight", "220"},
    {"debugShowPosition", "true"},
    {"debugShowRotation", "true"},
    {"debugShowStateVector", "true"},
    {"debugShowActorFlags", "true"},
    {"debugShowTurnProbe", "true"},
    {"allowDiagonalAscend", "false"},
    {"allowDiagonalDescend", "false"},
    {"moduleVisualEnabled", "false"},
    {"moduleHudEnabled", "false"},
    {"modulePathfindEnabled", "false"},
    {"moduleParkourEnabled", "false"},
    {"moduleSchematicEnabled", "false"},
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
    // Parkour movement is unavailable until its LeviLauncher module is enabled.
    if (key == "allowParkour" || key == "allowDiagonalAscend" ||
        key == "allowDiagonalDescend") {
        const auto moduleIt = mValues.find("moduleParkourEnabled");
        if (moduleIt == mValues.end() || !parseBool(moduleIt->second)) return false;
    }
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

double Settings::getDouble(std::string_view key, double fallback) const {
    const auto it = mValues.find(std::string(key));
    if (it == mValues.end()) return fallback;
    std::string text(it->second);
    char *end = nullptr;
    const double parsed = std::strtod(text.c_str(), &end);
    return (end && *end == '\0') ? parsed : fallback;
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

    const bool isBool = value == "true" || value == "false";
    const bool isNumber = [&] {
        double parsed = 0.0;
        std::string text(value);
        char *end = nullptr;
        parsed = std::strtod(text.c_str(), &end);
        return end && *end == '\0' && end != text.c_str();
    }();
    const bool isColor = [&] {
        if ((value.size() != 7 && value.size() != 9) || value.front() != '#') return false;
        for (std::size_t i = 1; i < value.size(); ++i) {
            if (!std::isxdigit(static_cast<unsigned char>(value[i]))) return false;
        }
        return true;
    }();
    const bool isCommandText = keyText == "command" && value.size() <= 256 &&
        value.find_first_of("\\r\\n") == std::string_view::npos;
    if (!isBool && !isNumber && !isColor && !isCommandText) {
        return {std::string("invalid value: ") + std::string(value)};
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
