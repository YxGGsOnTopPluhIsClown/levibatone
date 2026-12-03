#!/usr/bin/env python3
"""Apply the LeviBatone Plus upgrade to a clean sang765/levibatone checkout.

The patcher is deliberately exact and idempotent: it refuses to patch files when
required upstream anchors are missing, and it never edits SDK signatures/offsets.
"""
from __future__ import annotations
import argparse
from pathlib import Path
import re
import sys
import shutil
import tempfile

MARKER = "// LEVIBATONE_PLUS_UPGRADE_V1"


def replace_once(text: str, old: str, new: str, label: str) -> str:
    marker = f"// {MARKER}:{label}"
    if marker in text:
        return text
    count = text.count(old)
    if count != 1:
        raise RuntimeError(f"{label}: expected exactly one upstream anchor, found {count}")
    return text.replace(old, marker + "\n" + new, 1)


def patch_settings_hpp(root: Path) -> None:
    p = root / "src/bot/Settings.hpp"
    s = p.read_text(encoding="utf-8")
    s = replace_once(
        s,
        "#include <string>\n#include <unordered_map>",
        "#include <string>\n#include <string_view>\n#include <unordered_map>",
        "settings-string-view-include",
    )
    s = replace_once(
        s,
        "    double getDouble(std::string_view key, double fallback = 0.0) const;\n",
        "    double getDouble(std::string_view key, double fallback = 0.0) const;\n"
        "    std::string getString(std::string_view key, std::string fallback = {}) const;\n",
        "settings-get-string",
    )
    p.write_text(s, encoding="utf-8")


def patch_settings_cpp(root: Path) -> None:
    p = root / "src/bot/Settings.cpp"
    s = p.read_text(encoding="utf-8")
    s = replace_once(
        s,
        "#include <charconv>\n#include <cstdlib>",
        "#include <charconv>\n#include <algorithm>\n#include <cctype>\n#include <cmath>\n#include <cstdlib>\n#include <utility>",
        "settings-cctype-include",
    )
    s = replace_once(
        s,
        '    {"allowParkour", "false"},\n    {"allowDiagonalAscend", "false"},\n    {"allowDiagonalDescend", "false"},\n',
        '    {"allowParkour", "false"},\n'
        '    {"allowDiagonal", "true"},\n'
        '    {"allowDiagonalAscend", "false"},\n'
        '    {"allowDiagonalDescend", "false"},\n'
        '    {"parkourMinLength", "2"},\n'
        '    {"parkourMaxLength", "4"},\n'
        '    {"parkourRequiresSprint", "true"},\n'
        '    {"avoidHazards", "true"},\n'
        '    {"hazardPenalty", "80"},\n'
        '    {"mineScanBudget", "16000"},\n'
        '    {"mineTargetLimit", "64"},\n'
        '    {"mineMinY", "-64"},\n'
        '    {"mineMaxY", "320"},\n'
        '    {"mineInclude", ""},\n'
        '    {"mineExclude", ""},\n'
        '    {"minePriority", "diamond_ore,deepslate_diamond_ore,emerald_ore,gold_ore,iron_ore"},\n'
        '    {"buildRotation", "0"},\n'
        '    {"buildMirrorX", "false"},\n'
        '    {"buildMirrorZ", "false"},\n'
        '    {"buildLayerStart", "0"},\n'
        '    {"buildLayerEnd", "32767"},\n'
        '    {"buildSkipAir", "true"},\n'
        '    {"buildBottomUp", "true"},\n'
        '    {"buildMaxCells", "100000"},\n'
        '    {"hudPreview", "true"},\n'
        '    {"hudPosX", "12"},\n'
        '    {"hudPosY", "12"},\n'
        '    {"routeProfile", "balanced"},\n',
        "settings-upgrade-defaults",
    )
    s = replace_once(
        s,
        'double Settings::getDouble(std::string_view key, double fallback) const {\n'
        '    const auto it = mValues.find(std::string(key));\n'
        '    if (it == mValues.end()) return fallback;\n'
        '    std::string text(it->second);\n'
        '    char *end = nullptr;\n'
        '    const double parsed = std::strtod(text.c_str(), &end);\n'
        "    return (end && *end == '\\0') ? parsed : fallback;\n"
        '}\n',
        'double Settings::getDouble(std::string_view key, double fallback) const {\n'
        '    const auto it = mValues.find(std::string(key));\n'
        '    if (it == mValues.end()) return fallback;\n'
        '    std::string text(it->second);\n'
        '    char *end = nullptr;\n'
        '    const double parsed = std::strtod(text.c_str(), &end);\n'
        "    return (end && *end == '\\0' && std::isfinite(parsed)) ? parsed : fallback;\n"
        '}\n\n'
        'std::string Settings::getString(std::string_view key, std::string fallback) const {\n'
        '    const auto it = mValues.find(std::string(key));\n'
        '    return it == mValues.end() ? std::move(fallback) : it->second;\n'
        '}\n',
        "settings-get-string-implementation",
    )
    old = '''    const bool isBool = value == "true" || value == "false";
    const bool isNumber = [&] {
        double parsed = 0.0;
        std::string text(value);
        char *end = nullptr;
        parsed = std::strtod(text.c_str(), &end);
        return end && *end == '\\0' && end != text.c_str();
    }();
    (void)isNumber;
    if (!isBool && !isNumber) {
        return {std::string("invalid value: ") + std::string(value)};
    }
'''
    new = '''    const bool isBool = value == "true" || value == "false" || value == "1" || value == "0" ||
                        value == "on" || value == "off" || value == "yes" || value == "no";
    const bool isNumber = [&] {
        if (value.empty()) return false;
        std::string text(value);
        char *end = nullptr;
        const double parsed = std::strtod(text.c_str(), &end);
        return end && *end == '\\0' && end != text.c_str() && std::isfinite(parsed);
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
'''
    s = replace_once(s, old, new, "settings-allow-filter-text")
    p.write_text(s, encoding="utf-8")



def patch_executor_hpp(root: Path) -> None:
    p = root / "src/bot/Executor.hpp"
    s = p.read_text(encoding="utf-8")
    s = replace_once(
        s,
        "    Snapshot snapshot() const;\n",
        "    Snapshot snapshot() const;\n"
        "    std::vector<BlockPos> previewNodes(std::size_t maxPoints = 24) const;\n",
        "executor-path-preview-declaration",
    )
    p.write_text(s, encoding="utf-8")


def patch_executor_cpp(root: Path) -> None:
    p = root / "src/bot/Executor.cpp"
    s = p.read_text(encoding="utf-8")
    s = replace_once(
        s,
        "Executor::Snapshot Executor::snapshot() const {\n"
        "    Snapshot snap;\n"
        "    if (mPath) {\n"
        "        snap.edgeIndex = mEdgeIndex;\n"
        "        snap.edgeCount = mPath->edges.size();\n"
        "    }\n"
        "    snap.breaking = mBreakingNow;\n"
        "    snap.placing = mPlacingNow;\n"
        "    snap.stuckTicks = mStuckTicks;\n"
        "    return snap;\n"
        "}\n",
        "Executor::Snapshot Executor::snapshot() const {\n"
        "    Snapshot snap;\n"
        "    if (mPath) {\n"
        "        snap.edgeIndex = mEdgeIndex;\n"
        "        snap.edgeCount = mPath->edges.size();\n"
        "    }\n"
        "    snap.breaking = mBreakingNow;\n"
        "    snap.placing = mPlacingNow;\n"
        "    snap.stuckTicks = mStuckTicks;\n"
        "    return snap;\n"
        "}\n\n"
        "std::vector<BlockPos> Executor::previewNodes(std::size_t maxPoints) const {\n"
        "    std::vector<BlockPos> points;\n"
        "    if (!mPath || maxPoints < 2 || mEdgeIndex >= mPath->edges.size()) return points;\n"
        "    const auto &edges = mPath->edges;\n"
        "    points.push_back(mEdgeIndex == 0 ? mPath->start : edges[mEdgeIndex - 1].dest);\n"
        "    const std::size_t remaining = edges.size() - mEdgeIndex;\n"
        "    const std::size_t stride = std::max<std::size_t>(1, (remaining + maxPoints - 2) / (maxPoints - 1));\n"
        "    for (std::size_t i = mEdgeIndex; i < edges.size() && points.size() < maxPoints; i += stride) {\n"
        "        points.push_back(edges[i].dest);\n"
        "    }\n"
        "    const BlockPos &goal = edges.back().dest;\n"
        "    if (points.back().x != goal.x || points.back().y != goal.y || points.back().z != goal.z) {\n"
        "        if (points.size() == maxPoints) points.back() = goal;\n"
        "        else points.push_back(goal);\n"
        "    }\n"
        "    return points;\n"
        "}\n",
        "executor-path-preview-implementation",
    )
    p.write_text(s, encoding="utf-8")

def patch_pathfinder(root: Path) -> None:
    p = root / "src/bot/Pathfinder.cpp"
    s = p.read_text(encoding="utf-8")
    s = replace_once(
        s,
        'MovementCandidate walkEdge(const World &world, const BlockPos &from, int dx, int dz, bool diagonal) {\n'
        '    MovementCandidate candidate;\n',
        'MovementCandidate walkEdge(const World &world, const BlockPos &from, int dx, int dz, bool diagonal) {\n'
        '    MovementCandidate candidate;\n'
        '    if (diagonal && !settings().getBool("allowDiagonal", true)) return candidate;\n',
        "pathfinder-diagonal-toggle",
    )
    s = replace_once(
        s,
        '    if (dangerousAt(world, {dest.x + 1, dest.y, dest.z}) || dangerousAt(world, {dest.x - 1, dest.y, dest.z}) ||\n'
        '        dangerousAt(world, {dest.x, dest.y, dest.z + 1}) || dangerousAt(world, {dest.x, dest.y, dest.z - 1})) {\n'
        '        cost += 50.0;\n'
        '    }\n',
        '    if (settings().getBool("avoidHazards", true) &&\n'
        '        (dangerousAt(world, {dest.x + 1, dest.y, dest.z}) || dangerousAt(world, {dest.x - 1, dest.y, dest.z}) ||\n'
        '         dangerousAt(world, {dest.x, dest.y, dest.z + 1}) || dangerousAt(world, {dest.x, dest.y, dest.z - 1}))) {\n'
        '        cost += std::clamp(settings().getDouble("hazardPenalty", 80.0), 0.0, 10000.0);\n'
        '    }\n',
        "pathfinder-configurable-hazard-cost",
    )
    s = replace_once(
        s,
        '    const int maxLen = sprint ? 4 : 3;\n'
        '    for (int len = 2; len <= maxLen; ++len) {\n',
        '    const bool requiresSprint = settings().getBool("parkourRequiresSprint", true);\n'
        '    if (requiresSprint && !sprint) return candidate;\n'
        '    const int minLen = std::clamp(settings().getInt("parkourMinLength", 2), 2, 4);\n'
        '    const int configuredMax = std::clamp(settings().getInt("parkourMaxLength", 4), 2, 4);\n'
        '    const int maxLen = sprint ? configuredMax : std::min(configuredMax, 2);\n'
        '    for (int len = minLen; len <= maxLen; ++len) {\n',
        "pathfinder-configurable-parkour-distance",
    )
    s = replace_once(
        s,
        'MovementCandidate ascendEdge(const World &world, const BlockPos &from, int dx, int dz, bool diagonal) {\n'
        '    MovementCandidate candidate;\n',
        'MovementCandidate ascendEdge(const World &world, const BlockPos &from, int dx, int dz, bool diagonal) {\n'
        '    MovementCandidate candidate;\n'
        '    if (diagonal && !settings().getBool("allowDiagonal", true)) return candidate;\n',
        "pathfinder-diagonal-ascend-toggle",
    )
    s = replace_once(
        s,
        'MovementCandidate descendEdge(const World &world, const BlockPos &from, int dx, int dz, int maxFall,\n'
        '                              bool diagonal) {\n'
        '    MovementCandidate candidate;\n',
        'MovementCandidate descendEdge(const World &world, const BlockPos &from, int dx, int dz, int maxFall,\n'
        '                              bool diagonal) {\n'
        '    MovementCandidate candidate;\n'
        '    if (diagonal && !settings().getBool("allowDiagonal", true)) return candidate;\n',
        "pathfinder-diagonal-descend-toggle",
    )
    p.write_text(s, encoding="utf-8")


def patch_bot_hpp(root: Path) -> None:
    p = root / "src/bot/Bot.hpp"
    s = p.read_text(encoding="utf-8")
    s = replace_once(
        s,
        '#include <memory>\n#include <mutex>',
        '#include <map>\n#include <memory>\n#include <mutex>',
        "bot-build-material-map-include",
    )
    s = replace_once(
        s,
        '    int mineRemaining() const { return mMineRemaining; }\n',
        '    int mineRemaining() const { return mMineRemaining; }\n'
        '    int buildPlaced() const { return mBuildPlaced; }\n'
        '    int buildBroken() const { return mBuildBroken; }\n'
        '    int buildSkipped() const { return mBuildSkipped; }\n'
        '    std::size_t buildCursor() const { return mBuildCursor; }\n'
        '    std::size_t buildCellCount() const { return mBuildCells.size(); }\n'
        '    const std::map<std::string, int> &buildMaterials() const { return mBuildMaterials; }\n'
        '    std::vector<BlockPos> pathPreview(std::size_t maxPoints = 24) const { return mExecutor.previewNodes(maxPoints); }\n',
        "bot-build-stat-getters",
    )
    s = replace_once(
        s,
        '    std::string mBuildFile;\n',
        '    std::string mBuildFile;\n'
        '    std::map<std::string, int> mBuildMaterials;\n',
        "bot-build-material-map-member",
    )
    s = replace_once(
        s,
        '    bool loadBuild(const std::string &file, const BlockPos &origin);\n',
        '    bool loadBuild(const std::string &file, const BlockPos &origin);\n'
        '    void applyBuildOptions(const BlockPos &origin);\n',
        "bot-build-transform-declaration",
    )
    p.write_text(s, encoding="utf-8")


def patch_bot_cpp(root: Path) -> None:
    p = root / "src/bot/Bot.cpp"
    s = p.read_text(encoding="utf-8")
    s = replace_once(
        s,
        '#include <fstream>\n',
        '#include <fstream>\n#include <utility>\n',
        "bot-utility-include",
    )
    s = replace_once(
        s,
        'double distSq(const BlockPos &a, const BlockPos &b) {\n'
        '    const double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;\n'
        '    return dx * dx + dy * dy + dz * dz;\n'
        '}\n',
        'double distSq(const BlockPos &a, const BlockPos &b) {\n'
        '    const double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;\n'
        '    return dx * dx + dy * dy + dz * dz;\n'
        '}\n\n'
        'std::vector<std::string> splitFilterList(const std::string &value) {\n'
        '    std::vector<std::string> out;\n'
        '    std::string token;\n'
        '    auto flush = [&] {\n'
        '        const auto first = token.find_first_not_of(" \\t");\n'
        '        const auto last = token.find_last_not_of(" \\t");\n'
        '        if (first != std::string::npos) {\n'
        '            std::string item = token.substr(first, last - first + 1);\n'
        '            std::transform(item.begin(), item.end(), item.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });\n'
        '            if (item.rfind("minecraft:", 0) == 0) item.erase(0, 10);\n'
        '            if (!item.empty()) out.push_back(std::move(item));\n'
        '        }\n'
        '        token.clear();\n'
        '    };\n'
        '    for (char c : value) { if (c == \',\' || c == \';\') flush(); else token.push_back(c); }\n'
        '    flush();\n'
        '    return out;\n'
        '}\n\n'
        'bool matchesFilterList(const std::string &fullName, const std::vector<std::string> &terms) {\n'
        '    return std::any_of(terms.begin(), terms.end(), [&](const std::string &term) {\n'
        '        return World::nameMatches(fullName, term);\n'
        '    });\n'
        '}\n\n'
        'int blockPriority(const World &world, const BlockPos &pos, const std::vector<std::string> &priority) {\n'
        '    const void *block = world.getBlock(pos);\n'
        '    const std::string *name = block ? static_cast<const sdk::Block *>(block)->fullName() : nullptr;\n'
        '    if (!name) return static_cast<int>(priority.size());\n'
        '    for (std::size_t i = 0; i < priority.size(); ++i) {\n'
        '        if (World::nameMatches(*name, priority[i])) return static_cast<int>(i);\n'
        '    }\n'
        '    return static_cast<int>(priority.size());\n'
        '}\n',
        "bot-filter-helpers",
    )
    # Add profile / minefilter / buildinfo commands immediately before help.
    s = replace_once(
        s,
        '    if (command == "help") {\n',
        '''    if (command == "profile") {
        if (args.size() != 2) return {"usage: profile <safe|balanced|fast|parkour>"};
        const std::string profile = toLower(args[1]);
        std::vector<std::pair<std::string, std::string>> updates;
        if (profile == "safe") updates = {{"allowParkour","false"},{"parkourMinLength","2"},{"parkourMaxLength","2"},{"parkourRequiresSprint","true"},{"maxFallHeightNoWater","2"},{"avoidHazards","true"},{"hazardPenalty","240"},{"routeProfile","safe"}};
        else if (profile == "balanced") updates = {{"allowParkour","false"},{"parkourMinLength","2"},{"parkourMaxLength","4"},{"parkourRequiresSprint","true"},{"maxFallHeightNoWater","3"},{"avoidHazards","true"},{"hazardPenalty","80"},{"routeProfile","balanced"}};
        else if (profile == "fast") updates = {{"allowParkour","true"},{"parkourMinLength","2"},{"parkourMaxLength","3"},{"parkourRequiresSprint","true"},{"maxFallHeightNoWater","4"},{"avoidHazards","true"},{"hazardPenalty","60"},{"routeProfile","fast"}};
        else if (profile == "parkour") updates = {{"allowParkour","true"},{"parkourMinLength","2"},{"parkourMaxLength","4"},{"parkourRequiresSprint","true"},{"maxFallHeightNoWater","2"},{"avoidHazards","true"},{"hazardPenalty","180"},{"routeProfile","parkour"}};
        else return {"unknown profile (use safe, balanced, fast, parkour)"};
        std::vector<std::string> result;
        for (const auto &[key, value] : updates) {
            auto lines = Settings::get().set(key, value);
            result.insert(result.end(), lines.begin(), lines.end());
        }
        log("route profile: " + profile);
        result.push_back("profile applied: " + profile);
        return result;
    }

    if (command == "minefilter") {
        if (args.size() < 2) return {"usage: minefilter <include|exclude|priority|show|clear> [comma-separated-blocks]"};
        const std::string action = toLower(args[1]);
        const auto joinTail = [&]() {
            std::string value;
            for (std::size_t i = 2; i < args.size(); ++i) { if (!value.empty()) value += ' '; value += args[i]; }
            return value;
        };
        if (action == "show") return {"include=" + Settings::get().getString("mineInclude"),
                                        "exclude=" + Settings::get().getString("mineExclude"),
                                        "priority=" + Settings::get().getString("minePriority")};
        if (action == "clear") {
            Settings::get().set("mineInclude", "");
            Settings::get().set("mineExclude", "");
            return {"mining filters reset"};
        }
        if (action != "include" && action != "exclude" && action != "priority") return {"unknown minefilter action"};
        if (args.size() < 3) return {"usage: minefilter " + action + " <comma-separated-blocks>"};
        const std::string key = action == "include" ? "mineInclude" : action == "exclude" ? "mineExclude" : "minePriority";
        return Settings::get().set(key, joinTail());
    }

    if (command == "buildinfo") {
        if (mMode != Mode::Build) return {"no build task is active"};
        feedback = {"file: " + mBuildFile,
                    "progress: " + std::to_string(mBuildCursor) + "/" + std::to_string(mBuildCells.size()),
                    "placed: " + std::to_string(mBuildPlaced) + " broken: " + std::to_string(mBuildBroken) + " skipped: " + std::to_string(mBuildSkipped),
                    "rotation: " + std::to_string(Settings::get().getInt("buildRotation", 0)) + " (block states are not rotated)"};
        for (const auto &[block, count] : mBuildMaterials) feedback.push_back(block + " x" + std::to_string(count));
        return feedback;
    }

    if (command == "help") {
''',
        "bot-profile-filter-buildinfo-commands",
    )
    # Scan settings and filters are captured before starting the worker.
    s = replace_once(
        s,
        '    const int radius = std::clamp(Settings::get().getInt("mineScanRadius", 24), 4, 64);\n'
        '    const int blockBudget = 16000; // hard cap on getBlock calls per scan\n'
        '    const std::uint32_t generation = mGeneration;\n\n'
        '    mScanComputing = true;\n'
        '    std::thread([this, feet, target, blacklist, radius, blockBudget, generation, cropMode]() {\n',
        '    const int radius = std::clamp(Settings::get().getInt("mineScanRadius", 24), 4, 64);\n'
        '    const int blockBudget = std::clamp(Settings::get().getInt("mineScanBudget", 16000), 1024, 100000);\n'
        '    const std::size_t targetLimit = static_cast<std::size_t>(std::clamp(Settings::get().getInt("mineTargetLimit", 64), 1, 512));\n'
        '    const int minY = std::clamp(Settings::get().getInt("mineMinY", -64), -64, 320);\n'
        '    const int maxY = std::clamp(Settings::get().getInt("mineMaxY", 320), minY, 320);\n'
        '    const auto include = splitFilterList(Settings::get().getString("mineInclude"));\n'
        '    const auto exclude = splitFilterList(Settings::get().getString("mineExclude"));\n'
        '    const auto priority = splitFilterList(Settings::get().getString("minePriority"));\n'
        '    const std::uint32_t generation = mGeneration;\n\n'
        '    mScanComputing = true;\n'
        '    std::thread([this, feet, target, blacklist, radius, blockBudget, targetLimit, minY, maxY, include, exclude, priority, generation, cropMode]() {\n',
        "bot-mining-scan-settings",
    )
    s = replace_once(
        s,
        '                        if (!name) continue;\n'
        '                        if (cropMode ? !World::isCropName(*name) : !World::nameMatches(*name, target)) continue;\n'
        '                        if (std::find(blacklist.begin(), blacklist.end(), pos) != blacklist.end()) continue;\n'
        '                        result.matches.push_back(pos);\n',
        '                        if (!name) continue;\n'
        '                        if (cropMode ? !World::isCropName(*name) : !World::nameMatches(*name, target)) continue;\n'
        '                        if (!cropMode && (pos.y < minY || pos.y > maxY)) continue;\n'
        '                        if (!cropMode && !include.empty() && !matchesFilterList(*name, include)) continue;\n'
        '                        if (!cropMode && matchesFilterList(*name, exclude)) continue;\n'
        '                        if (std::find(blacklist.begin(), blacklist.end(), pos) != blacklist.end()) continue;\n'
        '                        result.matches.push_back(pos);\n',
        "bot-mining-filters",
    )
    s = replace_once(
        s,
        '        std::sort(result.matches.begin(), result.matches.end(),\n'
        '                  [&feet](const BlockPos &a, const BlockPos &b) { return distSq(a, feet) < distSq(b, feet); });\n'
        '        result.valid = true;\n',
        '        std::stable_sort(result.matches.begin(), result.matches.end(),\n'
        '                  [&feet, &world, &priority](const BlockPos &a, const BlockPos &b) {\n'
        '                      const int pa = blockPriority(world, a, priority);\n'
        '                      const int pb = blockPriority(world, b, priority);\n'
        '                      if (pa != pb) return pa < pb;\n'
        '                      return distSq(a, feet) < distSq(b, feet);\n'
        '                  });\n'
        '        if (result.matches.size() > targetLimit) result.matches.resize(targetLimit);\n'
        '        result.valid = true;\n',
        "bot-mining-priority-order",
    )
    # Apply geometric build transforms for both supported file formats.
    s = replace_once(
        s,
        '        for (auto &cell : cells) {\n'
        '            mBuildCells.push_back({BlockPos{origin.x + cell.pos.x, origin.y + cell.pos.y,\n'
        '                                            origin.z + cell.pos.z},\n'
        '                                   cell.name});\n'
        '        }\n'
        '        return !mBuildCells.empty();\n',
        '        for (auto &cell : cells) {\n'
        '            mBuildCells.push_back({BlockPos{origin.x + cell.pos.x, origin.y + cell.pos.y,\n'
        '                                            origin.z + cell.pos.z},\n'
        '                                   cell.name});\n'
        '        }\n'
        '        applyBuildOptions(origin);\n'
        '        return !mBuildCells.empty();\n',
        "bot-build-transform-litematic-call",
    )
    s = replace_once(
        s,
        '    return !mBuildCells.empty();\n}\n\nvoid Bot::beginDirectPlace',
        '    applyBuildOptions(origin);\n'
        '    return !mBuildCells.empty();\n'
        '}\n\n'
        'void Bot::applyBuildOptions(const BlockPos &origin) {\n'
        '    const Settings &settings = Settings::get();\n'
        '    const int layerStart = std::clamp(settings.getInt("buildLayerStart", 0), 0, 32767);\n'
        '    const int layerEnd = std::clamp(settings.getInt("buildLayerEnd", 32767), layerStart, 32767);\n'
        '    const int rotation = settings.getInt("buildRotation", 0);\n'
        '    const std::size_t maxCells = static_cast<std::size_t>(std::clamp(settings.getInt("buildMaxCells", 100000), 1, 200000));\n'
        '    const bool mirrorX = settings.getBool("buildMirrorX", false);\n'
        '    const bool mirrorZ = settings.getBool("buildMirrorZ", false);\n'
        '    const bool skipAir = settings.getBool("buildSkipAir", true);\n'
        '    int minX = 0, maxX = 0, minZ = 0, maxZ = 0;\n'
        '    if (!mBuildCells.empty()) {\n'
        '        minX = maxX = mBuildCells.front().pos.x - origin.x;\n'
        '        minZ = maxZ = mBuildCells.front().pos.z - origin.z;\n'
        '        for (const auto &cell : mBuildCells) {\n'
        '            const int x = cell.pos.x - origin.x, z = cell.pos.z - origin.z;\n'
        '            minX = std::min(minX, x); maxX = std::max(maxX, x);\n'
        '            minZ = std::min(minZ, z); maxZ = std::max(maxZ, z);\n'
        '        }\n'
        '    }\n'
        '    mBuildCells.erase(std::remove_if(mBuildCells.begin(), mBuildCells.end(), [&](const BuildCell &cell) {\n'
        '        const int y = cell.pos.y - origin.y;\n'
        '        return y < layerStart || y > layerEnd || (skipAir && World::nameMatches(cell.name, "air"));\n'
        '    }), mBuildCells.end());\n'
        '    for (auto &cell : mBuildCells) {\n'
        '        int u = cell.pos.x - origin.x - minX, v = cell.pos.z - origin.z - minZ;\n'
        '        const int y = cell.pos.y - origin.y;\n'
        '        const int width = maxX - minX, depth = maxZ - minZ;\n'
        '        if (mirrorX) u = width - u;\n'
        '        if (mirrorZ) v = depth - v;\n'
        '        int rx = u, rz = v;\n'
        '        switch (rotation) {\n'
        '        case 90: rx = depth - v; rz = u; break;\n'
        '        case 180: rx = width - u; rz = depth - v; break;\n'
        '        case 270: rx = v; rz = width - u; break;\n'
        '        default: break;\n'
        '        }\n'
        '        cell.pos = {origin.x + rx, origin.y + y, origin.z + rz};\n'
        '    }\n'
        '    const bool bottomUp = settings.getBool("buildBottomUp", true);\n'
        '    std::stable_sort(mBuildCells.begin(), mBuildCells.end(), [bottomUp](const BuildCell &a, const BuildCell &b) {\n'
        '        if (a.pos.y != b.pos.y) return bottomUp ? a.pos.y < b.pos.y : a.pos.y > b.pos.y;\n'
        '        if (a.pos.x != b.pos.x) return a.pos.x < b.pos.x;\n'
        '        return a.pos.z < b.pos.z;\n'
        '    });\n'
        '    if (mBuildCells.size() > maxCells) { mBuildCells.resize(maxCells); log("build cell limit reached; remaining cells omitted"); }\n'
        '    mBuildMaterials.clear();\n'
        '    for (const auto &cell : mBuildCells) ++mBuildMaterials[cell.name];\n'
        '}\n\n'
        'void Bot::beginDirectPlace',
        "bot-build-transform-implementation",
    )
    # Help includes all the added controls.
    s = replace_once(
        s,
        '            "settings - list settings",\n',
        '            "settings - list settings",\n'
        '            "profile safe|balanced|fast|parkour - apply a route preset",\n'
        '            "minefilter include|exclude|priority|show|clear [blocks]",\n'
        '            "buildinfo - show schematic progress and counts",\n'
        '            "set buildRotation 0|90|180|270 - rotate schematic positions",\n',
        "bot-help-upgrade-commands",
    )
    p.write_text(s, encoding="utf-8")


def patch_hud_cpp(root: Path) -> None:
    p = root / "src/bot/Hud.cpp"
    s = p.read_text(encoding="utf-8")
    s = replace_once(
        s,
        '#include <cmath>\n',
        '#include <algorithm>\n#include <cmath>\n#include <utility>\n',
        "hud-algorithm-include",
    )
    s = replace_once(
        s,
        '    if (key != kCommandKey) return;\n'
        '    // Commands must be prefixed with "!" so a restored config value at game\n',
        '    if (key == "hudPreview" || key == "hudPosX" || key == "hudPosY") {\n'
        '        (void)Settings::get().set(key, value);\n'
        '        return;\n'
        '    }\n'
        '    if (key != kCommandKey) return;\n'
        '    // Commands must be prefixed with "!" so a restored config value at game\n',
        "hud-position-config-callback",
    )
    s = replace_once(
        s,
        '             .config(kShowKey, "Show HUD", pl::modmenu::ConfigType::Toggle, "true")\n'
        "             .config(kCommandKey, \"Command (prefix '!')\", pl::modmenu::ConfigType::Text, \"\")\n",
        '             .config(kShowKey, "Show HUD", pl::modmenu::ConfigType::Toggle, "true")\n'
        '             .config("hudPreview", "Path mini-map", pl::modmenu::ConfigType::Toggle, "true")\n'
        '             .config("hudPosX", "HUD X position", pl::modmenu::ConfigType::SliderInt, "12", "0", "2400")\n'
        '             .config("hudPosY", "HUD Y position", pl::modmenu::ConfigType::SliderInt, "12", "0", "1800")\n'
        "             .config(kCommandKey, \"Command (prefix '!')\", pl::modmenu::ConfigType::Text, \"\")\n",
        "hud-position-config-fields",
    )
    s = replace_once(
        s,
        '    std::vector<pl::modmenu::DrawCommand> commands;\n'
        '    commands.reserve(10);\n'
        '    commands.push_back(textLine(12.0f, 12.0f, status, 0xFF55FF55));\n'
        '    commands.push_back(textLine(12.0f, 26.0f, line2, 0xFFFFFFFF));\n\n'
        '    float y = 40.0f;\n',
        '    const Settings &settings = Settings::get();\n'
        '    const auto surface = pl::modmenu::getHudSurfaceSize();\n'
        '    const int maxHudX = surface.width > 300.0f ? static_cast<int>(surface.width - 300.0f) : 0;\n'
        '    const int maxHudY = surface.height > 180.0f ? static_cast<int>(surface.height - 204.0f) : 0;\n'
        '    const float hudX = static_cast<float>(std::clamp(settings.getInt("hudPosX", 12), 0, maxHudX));\n'
        '    const float hudY = static_cast<float>(std::clamp(settings.getInt("hudPosY", 12), 0, maxHudY));\n'
        '    pl::modmenu::HudEditorElement editor{};\n'
        '    editor.elementId = "levibatone.status.panel";\n'
        '    editor.displayName = "LeviBatone Status";\n'
        '    editor.positionKeyX = "hudPosX";\n'
        '    editor.positionKeyY = "hudPosY";\n'
        '    editor.snapGroup = "levibatone";\n'
        '    editor.x = hudX; editor.y = hudY; editor.width = 280.0f; editor.height = 196.0f;\n'
        '    editor.gridSize = 8.0f; editor.snapThreshold = 12.0f; editor.gridGap = 4.0f;\n'
        '    editor.snapFlags = pl::modmenu::HudSnapGrid | pl::modmenu::HudSnapElements | pl::modmenu::HudSnapScreenCenter;\n'
        '    const std::vector<pl::modmenu::HudEditorElement> editorElements{editor};\n'
        '    pl::modmenu::submitHudEditorElements(kModuleId, editorElements);\n'
        '    std::vector<pl::modmenu::DrawCommand> commands;\n'
        '    commands.reserve(72);\n'
        '    pl::modmenu::DrawCommand panel{};\n'
        '    panel.type = pl::modmenu::DrawCommandType::RectFilled; panel.x = hudX - 6.0f; panel.y = hudY - 6.0f;\n'
        '    panel.w = 288.0f; panel.h = 204.0f; panel.color = 0xB818202C; commands.push_back(panel);\n'
        '    pl::modmenu::DrawCommand border{};\n'
        '    border.type = pl::modmenu::DrawCommandType::Rect; border.x = hudX - 6.0f; border.y = hudY - 6.0f;\n'
        '    border.w = 288.0f; border.h = 204.0f; border.color = 0xFF52657A; commands.push_back(border);\n'
        '    commands.push_back(textLine(hudX, hudY, status, 0xFF66E6A5));\n'
        '    commands.push_back(textLine(hudX, hudY + 14.0f, line2, 0xFFFFFFFF));\n'
        '    const std::string profile = settings.getString("routeProfile", "balanced");\n'
        '    const bool parkour = settings.getBool("allowParkour", false);\n'
        '    commands.push_back(textLine(hudX, hudY + 28.0f, "profile " + profile + " | parkour " + (parkour ? "ON" : "OFF"), 0xFF70CFFF));\n'
        '    std::size_t progressDone = snap.edgeIndex, progressTotal = snap.edgeCount;\n'
        '    if (bot.mode() == Bot::Mode::Build) { progressDone = bot.buildCursor(); progressTotal = bot.buildCellCount(); }\n'
        '    const double ratio = progressTotal ? std::clamp(static_cast<double>(progressDone) / static_cast<double>(progressTotal), 0.0, 1.0) : 0.0;\n'
        '    commands.push_back(textLine(hudX, hudY + 43.0f, "progress " + std::to_string(progressDone) + "/" + std::to_string(progressTotal), 0xFFD4DCE8));\n'
        '    pl::modmenu::DrawCommand barBg{}; barBg.type = pl::modmenu::DrawCommandType::RectFilled;\n'
        '    barBg.x = hudX; barBg.y = hudY + 58.0f; barBg.w = 176.0f; barBg.h = 5.0f; barBg.color = 0xFF354153; commands.push_back(barBg);\n'
        '    pl::modmenu::DrawCommand barFill = barBg; barFill.w = static_cast<float>(176.0 * ratio); barFill.color = 0xFF36C98F; commands.push_back(barFill);\n'
        '    if (bot.mode() == Bot::Mode::Build) {\n'
        '        commands.push_back(textLine(hudX, hudY + 70.0f, "placed " + std::to_string(bot.buildPlaced()) + " | broken " + std::to_string(bot.buildBroken()) + " | skipped " + std::to_string(bot.buildSkipped()), 0xFFB8C3D1));\n'
        '    }\n'
        '    float y = hudY + 88.0f;\n',
        "hud-visual-panel-and-editor",
    )
    s = replace_once(
        s,
        '    for (const auto &message : bot.messages()) {\n'
        '        commands.push_back(textLine(12.0f, y, message.text, 0xFFFFFF00));\n'
        '        y += 14.0f;\n'
        '    }\n\n'
        '    const Settings &settings = Settings::get();\n'
        '    commands.push_back(textLine(\n'
        '        12.0f, y + 2.0f,\n',
        '    for (const auto &message : bot.messages()) {\n'
        '        commands.push_back(textLine(hudX, y, message.text, 0xFFFFD166));\n'
        '        y += 14.0f;\n'
        '    }\n\n'
        '    commands.push_back(textLine(\n'
        '        hudX, y + 2.0f,\n',
        "hud-message-position",
    )
    # The status panel and route mini-map are layered before the final draw submission.
    s = replace_once(
        s,
        '    pl::modmenu::submitDrawCommands(kModuleId, commands);\n',
        '    if (settings.getBool("hudPreview", true)) {\n'
        '        const auto route = bot.pathPreview(32);\n'
        '        const float mapW = 132.0f, mapH = 96.0f;\n'
        '        const float mapX = surface.width - mapW - 12.0f;\n'
        '        const float mapY = 12.0f;\n'
        '        if (route.size() > 1 && surface.width > 440.0f && mapX > hudX + 286.0f) {\n'
        '            pl::modmenu::DrawCommand mapBg{}; mapBg.type = pl::modmenu::DrawCommandType::RectFilled;\n'
        '            mapBg.x = mapX; mapBg.y = mapY; mapBg.w = mapW; mapBg.h = mapH; mapBg.color = 0xB818202C; commands.push_back(mapBg);\n'
        '            pl::modmenu::DrawCommand mapBorder{}; mapBorder.type = pl::modmenu::DrawCommandType::Rect;\n'
        '            mapBorder.x = mapX; mapBorder.y = mapY; mapBorder.w = mapW; mapBorder.h = mapH; mapBorder.color = 0xFF52657A; commands.push_back(mapBorder);\n'
        '            int minX = route.front().x, maxX = route.front().x, minZ = route.front().z, maxZ = route.front().z;\n'
        '            for (const auto &point : route) { minX = std::min(minX, point.x); maxX = std::max(maxX, point.x); minZ = std::min(minZ, point.z); maxZ = std::max(maxZ, point.z); }\n'
        '            const float spanX = static_cast<float>(std::max(1, maxX - minX));\n'
        '            const float spanZ = static_cast<float>(std::max(1, maxZ - minZ));\n'
        '            const float scale = std::min((mapW - 20.0f) / spanX, (mapH - 20.0f) / spanZ);\n'
        '            const float offsetX = (mapW - spanX * scale) * 0.5f;\n'
        '            const float offsetY = (mapH - spanZ * scale) * 0.5f;\n'
        '            auto screenPoint = [&](const BlockPos &point) { return std::pair<float, float>{mapX + offsetX + 10.0f + (point.x - minX) * scale, mapY + offsetY + 10.0f + (point.z - minZ) * scale}; };\n'
        '            for (std::size_t i = 1; i < route.size(); ++i) {\n'
        '                const auto [x1, y1] = screenPoint(route[i - 1]); const auto [x2, y2] = screenPoint(route[i]);\n'
        '                pl::modmenu::DrawCommand segment{}; segment.type = pl::modmenu::DrawCommandType::Line;\n'
        '                segment.x = x1; segment.y = y1; segment.x3 = x2; segment.y3 = y2; segment.size = 2.0f; segment.color = 0xFF62D8A8; commands.push_back(segment);\n'
        '            }\n'
        '            const auto [sx, sy] = screenPoint(route.front()); const auto [gx, gy] = screenPoint(route.back());\n'
        '            pl::modmenu::DrawCommand startDot{}; startDot.type = pl::modmenu::DrawCommandType::CircleFilled; startDot.x = sx; startDot.y = sy; startDot.size = 4.0f; startDot.color = 0xFF60A5FA; commands.push_back(startDot);\n'
        '            pl::modmenu::DrawCommand goalDot{}; goalDot.type = pl::modmenu::DrawCommandType::CircleFilled; goalDot.x = gx; goalDot.y = gy; goalDot.size = 4.0f; goalDot.color = 0xFFFFC857; commands.push_back(goalDot);\n'
        '            commands.push_back(textLine(mapX + 6.0f, mapY + mapH - 13.0f, "PATH PREVIEW", 0xFFD4DCE8));\n'
        '        }\n'
        '    }\n'
        '    pl::modmenu::submitDrawCommands(kModuleId, commands);\n',
        "hud-route-mini-map",
    )
    p.write_text(s, encoding="utf-8")


def patch_version(root: Path) -> None:
    p = root / "include/levibatone/Version.hpp"
    s = p.read_text(encoding="utf-8")
    old_version = 'inline constexpr std::string_view Version = "1.6.0";'
    new_version = 'inline constexpr std::string_view Version = "1.7.0-plus";'
    if new_version not in s:
        if s.count(old_version) != 1:
            raise RuntimeError("version header: expected LeviBatone 1.6.0 version marker")
        s = s.replace(old_version, new_version, 1)
    old_description = 'Baritone-style pathfinding bot for Minecraft Bedrock: goto, mine, A* pathing with walk/diagonal/ascend/descend/pillar movements, block breaking and placing.'
    new_description = 'Enhanced Baritone-style Bedrock pathfinding with configurable parkour profiles, filtered mining, schematic transforms, and an expanded HUD.'
    if new_description not in s:
        if s.count(old_description) != 1:
            raise RuntimeError("version header: expected the upstream description")
        s = s.replace(old_description, new_description, 1)
    p.write_text(s, encoding="utf-8")

    manifest = root / "levimod.json"
    if manifest.exists():
        data = manifest.read_text(encoding="utf-8")
        if '"version": "1.7.0-plus"' not in data:
            if data.count('"version": "1.6.0"') != 1:
                raise RuntimeError("levimod.json: expected upstream version 1.6.0")
            data = data.replace('"version": "1.6.0"', '"version": "1.7.0-plus"', 1)
        new_manifest_description = 'A* pathing with configurable parkour profiles, filtered mining, schematic rotation/mirroring/layer slicing, build progress HUD, block breaking and placing.'
        if new_manifest_description not in data:
            old_manifest_description = 'A* pathing with walk/diagonal/ascend/descend/pillar/bridge/ladder/swim/parkour movements, block breaking and placing.'
            if data.count(old_manifest_description) != 1:
                raise RuntimeError("levimod.json: expected upstream description")
            data = data.replace(old_manifest_description, new_manifest_description, 1)
        manifest.write_text(data, encoding="utf-8")


def apply(root: Path) -> None:
    required = ["src/bot/Settings.hpp", "src/bot/Settings.cpp", "src/bot/Pathfinder.cpp",
                "src/bot/Bot.hpp", "src/bot/Bot.cpp", "src/bot/Executor.hpp", "src/bot/Executor.cpp",
                "src/bot/Hud.cpp", "include/levibatone/Version.hpp"]
    missing = [p for p in required if not (root / p).is_file()]
    if missing:
        raise RuntimeError("not a LeviBatone source checkout; missing: " + ", ".join(missing))
    manifest_rel = "levimod.json"
    staged = list(required) + ([manifest_rel] if (root / manifest_rel).is_file() else [])
    with tempfile.TemporaryDirectory(prefix="levibatone-plus-") as tmp:
        stage = Path(tmp)
        for rel in staged:
            dest = stage / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(root / rel, dest)
        for func in (patch_settings_hpp, patch_settings_cpp, patch_pathfinder,
                     patch_executor_hpp, patch_executor_cpp, patch_bot_hpp,
                     patch_bot_cpp, patch_hud_cpp, patch_version):
            func(stage)
        # Only publish changes after every required anchor has been validated.
        for rel in staged:
            source = stage / rel
            dest = root / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(source, dest)
    print("LeviBatone Plus upgrades applied.")
    print("Next: run the source build for Android arm64 and verify against the exact Bedrock build.")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("repo", type=Path, help="path to a clean LeviBatone checkout")
    args = parser.parse_args()
    try:
        apply(args.repo.resolve())
    except Exception as exc:
        print(f"upgrade failed: {exc}", file=sys.stderr)
        return 1
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
