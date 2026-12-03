#include "Hud.hpp"

// // LEVIBATONE_PLUS_UPGRADE_V1:hud-algorithm-include
#include <algorithm>
#include <cmath>
#include <utility>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#include <pl/ModMenu.hpp>

#include "../core/GameActions.hpp"
#include "../core/GameHooks.hpp"
#include "Bot.hpp"
#include "Settings.hpp"
#include "levibatone/Version.hpp"
#include "levibatone/sdk/world/Actor.hpp"

namespace levibatone::bot {

namespace {

constexpr const char *kModuleId = "levibatone.status";
constexpr const char *kDebugModuleId = "levibatone.debug";
constexpr const char *kStopButtonId = "levibatone.stop";
constexpr const char *kCommandKey = "command";
constexpr const char *kShowKey = "show";
constexpr const char *kFontId = "levibatone.font";

bool gShow = true;
bool gDebugShow = false;
std::string gLastCommand;
sdk::Player *gDebugPlayer = nullptr;

std::vector<unsigned char> readFileBytes(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    return std::vector<unsigned char>(std::istreambuf_iterator<char>(file),
                                      std::istreambuf_iterator<char>());
}

pl::modmenu::DrawCommand textLine(float x, float y, std::string text, std::uint32_t color) {
    pl::modmenu::DrawCommand command;
    command.type = pl::modmenu::DrawCommandType::Text;
    command.x = x;
    command.y = y;
    command.size = 10.0f;
    command.color = color;
    command.text = std::move(text);
    command.fontId = kFontId;
    return command;
}

void onToggle(std::string_view moduleId, bool enabled) {
    (void)moduleId;
    gShow = enabled;
}

void onConfigChanged(std::string_view moduleId, std::string_view key, std::string_view value) {
    (void)moduleId;
// // LEVIBATONE_PLUS_UPGRADE_V1:hud-position-config-callback
    if (key == "hudPreview" || key == "hudPosX" || key == "hudPosY") {
        (void)Settings::get().set(key, value);
        return;
    }
    if (key != kCommandKey) return;
    // Commands must be prefixed with "!" so a restored config value at game
    // start never auto-triggers the bot; repeated values are ignored.
    std::string text(value);
    if (text.size() < 2 || text[0] != '!') return;
    if (text == gLastCommand) return;
    gLastCommand = text;
    for (auto &line : Bot::get().executeCommand(text.substr(1))) {
        Bot::get().log(line);
    }
}

void onStopButton(std::string_view buttonId, pl::modmenu::ButtonEvent event, float value) {
    (void)buttonId;
    (void)value;
    if (event != pl::modmenu::ButtonEvent::Click) return;
    gLastCommand.clear();
    Bot::get().stop();
}

} // namespace

bool Hud::enable(const std::string &modId, const std::string &fontPath) {
    // Register the bundled Minecraft font for overlay text; the HUD renders
    // without it when the file is missing (fallback system font).
    const auto fontData = readFileBytes(fontPath);
    if (!fontData.empty()) {
        pl::modmenu::registerFont(kFontId, fontData);
    }

    if (!pl::modmenu::ModuleBuilder(kModuleId, "LeviBatone")
             .modId(modId)
             .description("Baritone-style pathfinding bot. Type commands prefixed with '!' "
                          "in the command field, e.g. '!goto 100 64 -200' or '!mine iron_ore'.")
             .defaultEnabled(true)
             .onToggle(onToggle)
             .onConfigChanged(onConfigChanged)
// // LEVIBATONE_PLUS_UPGRADE_V1:hud-position-config-fields
             .config(kShowKey, "Show HUD", pl::modmenu::ConfigType::Toggle, "true")
             .config("hudPreview", "Path mini-map", pl::modmenu::ConfigType::Toggle, "true")
             .config("hudPosX", "HUD X position", pl::modmenu::ConfigType::SliderInt, "12", "0", "2400")
             .config("hudPosY", "HUD Y position", pl::modmenu::ConfigType::SliderInt, "12", "0", "1800")
             .config(kCommandKey, "Command (prefix '!')", pl::modmenu::ConfigType::Text, "")
             .registerModule()) {
        return false;
    }

    pl::modmenu::ModuleBuilder(kDebugModuleId, "LeviBatone Debug")
        .modId(modId)
        .description("Live engine probe: turn-delta semantics, state vector, "
                     "actor flag bits. Used to verify offsets for elytra.")
        .defaultEnabled(false)
        .onToggle([](std::string_view, bool enabled) { gDebugShow = enabled; })
        .registerModule();

    return pl::modmenu::ButtonBuilder(kStopButtonId, "Stop Bot")
        .modId(modId)
        .moduleId(kModuleId)
        .label("STOP")
        .androidKeyCode(0)
        .behavior(pl::modmenu::ButtonBehavior::Click)
        .stylePreset(pl::modmenu::ButtonStylePreset::Accent)
        .onEvent(onStopButton)
        .registerButton();
}

void Hud::disable() {
    pl::modmenu::unregisterButton(kStopButtonId);
    pl::modmenu::unregisterModule(kModuleId);
    pl::modmenu::unregisterModule(kDebugModuleId);
}

void Hud::renderDebug(sdk::Player *player) {
    if (!gDebugShow || !player) return;

    std::vector<pl::modmenu::DrawCommand> commands;
    float y = 220.0f;
    auto line = [&](const std::string &text, std::uint32_t color) {
        commands.push_back(textLine(12.0f, y, text, color));
        y += 14.0f;
    };

    const sdk::Vec3 pos = player->position();
    const sdk::Vec2 rot = player->rotation();
    line("pos " + std::to_string(pos.x) + " " + std::to_string(pos.y) + " " + std::to_string(pos.z),
         0xFFFFFFFF);
    line("rot pitch " + std::to_string(rot.x) + " yaw " + std::to_string(rot.y), 0xFFFFFFFF);

    // State vector component: pos at +0, then two more Vec3s (old pos / velocity?).
    if (auto *component = *reinterpret_cast<void ***>(
            reinterpret_cast<std::uintptr_t>(player) + sdk::offsets::Actor::mStateVectorComponent)) {
        for (int i = 0; i < 3; ++i) {
            const sdk::Vec3 v = sdk::field<sdk::Vec3>(component, static_cast<std::size_t>(i) * 12);
            line("vec" + std::to_string(i) + " " + std::to_string(v.x) + " " + std::to_string(v.y) +
                     " " + std::to_string(v.z),
                 i == 2 ? 0xFF55FFFF : 0xFFAAAAAA);
        }
    }

    // Actor data flags (data item id 0, u64 value) — watch which bit moves.
    void *wrapper = sdk::field<void *>(player, sdk::offsets::Actor::mEntityDataProbe);
    if (wrapper) {
        void *component = sdk::field<void *>(wrapper, 0);
        if (component) {
            auto **begin = sdk::field<void **>(component, 0);
            auto **end = sdk::field<void **>(component, sizeof(void *));
            if (begin && end && end > begin) {
                const std::size_t count = static_cast<std::size_t>(end - begin);
                if (count > 0 && begin[0]) {
                    const auto item = reinterpret_cast<std::uintptr_t>(begin[0]);
                    const std::uint8_t type = sdk::field<std::uint8_t>(begin[0], 0x8);
                    const std::uint64_t flags = sdk::field<std::uint64_t>(begin[0], 0xC);
                    line("flags id0 type=" + std::to_string(static_cast<int>(type)) +
                             " items=" + std::to_string(count),
                         0xFFAAAAAA);
                    for (int half = 0; half < 2; ++half) {
                        std::string bits;
                        for (int b = 31; b >= 0; --b) {
                            bits += ((flags >> (half * 32 + b)) & 1ULL) ? '1' : '0';
                        }
                        line((half == 0 ? "f63..32 " : "f31..00 ") + bits, 0xFF55FF55);
                    }
                }
            }
        }
    }

    // Turn-delta semantics probe.
    const core::TurnObservation obs = core::lastTurnObservation();
    if (obs.valid) {
        line("turn arg dP " + std::to_string(obs.arg.x) + " dY " + std::to_string(obs.arg.y),
             0xFFFFFF55);
        line("turn diff " + std::to_string(obs.diff.x) + " " + std::to_string(obs.diff.y),
             0xFFFFFF55);
        const bool same = std::abs(obs.arg.x - obs.diff.x) < 0.01f &&
                          std::abs(obs.arg.y - obs.diff.y) < 0.01f;
        const bool sameMagnitude = std::abs(std::abs(obs.arg.x) - std::abs(obs.diff.x)) < 0.01f &&
                                   std::abs(std::abs(obs.arg.y) - std::abs(obs.diff.y)) < 0.01f;
        line(same ? "verdict: DELTA (arg == rotation change)"
             : sameMagnitude ? "verdict: ABSOLUTE-SET (sign flip?)"
                             : "verdict: unclear (move the camera by touch)",
             same ? 0xFF55FF55 : 0xFFAA5555);
    } else {
        line("turn probe: move the camera by touch", 0xFFAAAAAA);
    }

    pl::modmenu::submitDrawCommands(kDebugModuleId, commands);
}

void Hud::tick(sdk::Player *player) {
    gDebugPlayer = player;
    renderDebug(player);
    if (!gShow) return;

    Bot &bot = Bot::get();
    const auto *goal = bot.goal();
    const auto snap = bot.executorSnapshot();

    std::string status = std::string("LeviBatone ") + std::string(Version);
    status += " - " + bot.modeLabel();
    if (bot.mode() != Bot::Mode::Idle && !bot.executorHasPath() && goal) {
        status += " (finding path)";
    }

    std::string line2 = "path " + std::to_string(snap.edgeIndex) + "/" + std::to_string(snap.edgeCount);
    if (snap.breaking) line2 += " | breaking";
    if (snap.placing) line2 += " | placing";
    if (bot.mode() == Bot::Mode::Mine) {
        line2 += " | mined " + std::to_string(bot.minedCount());
        if (bot.mineRemaining() > 0) line2 += "/" + std::to_string(bot.mineRemaining());
    }

// // LEVIBATONE_PLUS_UPGRADE_V1:hud-visual-panel-and-editor
    const Settings &settings = Settings::get();
    const auto surface = pl::modmenu::getHudSurfaceSize();
    const int maxHudX = surface.width > 300.0f ? static_cast<int>(surface.width - 300.0f) : 0;
    const int maxHudY = surface.height > 180.0f ? static_cast<int>(surface.height - 204.0f) : 0;
    const float hudX = static_cast<float>(std::clamp(settings.getInt("hudPosX", 12), 0, maxHudX));
    const float hudY = static_cast<float>(std::clamp(settings.getInt("hudPosY", 12), 0, maxHudY));
    pl::modmenu::HudEditorElement editor{};
    editor.elementId = "levibatone.status.panel";
    editor.displayName = "LeviBatone Status";
    editor.positionKeyX = "hudPosX";
    editor.positionKeyY = "hudPosY";
    editor.snapGroup = "levibatone";
    editor.x = hudX; editor.y = hudY; editor.width = 280.0f; editor.height = 196.0f;
    editor.gridSize = 8.0f; editor.snapThreshold = 12.0f; editor.gridGap = 4.0f;
    editor.snapFlags = pl::modmenu::HudSnapGrid | pl::modmenu::HudSnapElements | pl::modmenu::HudSnapScreenCenter;
    const std::vector<pl::modmenu::HudEditorElement> editorElements{editor};
    pl::modmenu::submitHudEditorElements(kModuleId, editorElements);
    std::vector<pl::modmenu::DrawCommand> commands;
    commands.reserve(72);
    pl::modmenu::DrawCommand panel{};
    panel.type = pl::modmenu::DrawCommandType::RectFilled; panel.x = hudX - 6.0f; panel.y = hudY - 6.0f;
    panel.w = 288.0f; panel.h = 204.0f; panel.color = 0xB818202C; commands.push_back(panel);
    pl::modmenu::DrawCommand border{};
    border.type = pl::modmenu::DrawCommandType::Rect; border.x = hudX - 6.0f; border.y = hudY - 6.0f;
    border.w = 288.0f; border.h = 204.0f; border.color = 0xFF52657A; commands.push_back(border);
    commands.push_back(textLine(hudX, hudY, status, 0xFF66E6A5));
    commands.push_back(textLine(hudX, hudY + 14.0f, line2, 0xFFFFFFFF));
    const std::string profile = settings.getString("routeProfile", "balanced");
    const bool parkour = settings.getBool("allowParkour", false);
    commands.push_back(textLine(hudX, hudY + 28.0f, "profile " + profile + " | parkour " + (parkour ? "ON" : "OFF"), 0xFF70CFFF));
    std::size_t progressDone = snap.edgeIndex, progressTotal = snap.edgeCount;
    if (bot.mode() == Bot::Mode::Build) { progressDone = bot.buildCursor(); progressTotal = bot.buildCellCount(); }
    const double ratio = progressTotal ? std::clamp(static_cast<double>(progressDone) / static_cast<double>(progressTotal), 0.0, 1.0) : 0.0;
    commands.push_back(textLine(hudX, hudY + 43.0f, "progress " + std::to_string(progressDone) + "/" + std::to_string(progressTotal), 0xFFD4DCE8));
    pl::modmenu::DrawCommand barBg{}; barBg.type = pl::modmenu::DrawCommandType::RectFilled;
    barBg.x = hudX; barBg.y = hudY + 58.0f; barBg.w = 176.0f; barBg.h = 5.0f; barBg.color = 0xFF354153; commands.push_back(barBg);
    pl::modmenu::DrawCommand barFill = barBg; barFill.w = static_cast<float>(176.0 * ratio); barFill.color = 0xFF36C98F; commands.push_back(barFill);
    if (bot.mode() == Bot::Mode::Build) {
        commands.push_back(textLine(hudX, hudY + 70.0f, "placed " + std::to_string(bot.buildPlaced()) + " | broken " + std::to_string(bot.buildBroken()) + " | skipped " + std::to_string(bot.buildSkipped()), 0xFFB8C3D1));
    }
    float y = hudY + 88.0f;
// // LEVIBATONE_PLUS_UPGRADE_V1:hud-message-position
    for (const auto &message : bot.messages()) {
        commands.push_back(textLine(hudX, y, message.text, 0xFFFFD166));
        y += 14.0f;
    }

    commands.push_back(textLine(
        hudX, y + 2.0f,
        std::string("break:") + (settings.getBool("allowBreak") ? "on" : "off") +
            " place:" + (settings.getBool("allowPlace") ? "on" : "off") +
            " sprint:" + (settings.getBool("allowSprint") ? "on" : "off"),
        0xFFAAAAAA));

// // LEVIBATONE_PLUS_UPGRADE_V1:hud-route-mini-map
    if (settings.getBool("hudPreview", true)) {
        const auto route = bot.pathPreview(32);
        const float mapW = 132.0f, mapH = 96.0f;
        const float mapX = surface.width - mapW - 12.0f;
        const float mapY = 12.0f;
        if (route.size() > 1 && surface.width > 440.0f && mapX > hudX + 286.0f) {
            pl::modmenu::DrawCommand mapBg{}; mapBg.type = pl::modmenu::DrawCommandType::RectFilled;
            mapBg.x = mapX; mapBg.y = mapY; mapBg.w = mapW; mapBg.h = mapH; mapBg.color = 0xB818202C; commands.push_back(mapBg);
            pl::modmenu::DrawCommand mapBorder{}; mapBorder.type = pl::modmenu::DrawCommandType::Rect;
            mapBorder.x = mapX; mapBorder.y = mapY; mapBorder.w = mapW; mapBorder.h = mapH; mapBorder.color = 0xFF52657A; commands.push_back(mapBorder);
            int minX = route.front().x, maxX = route.front().x, minZ = route.front().z, maxZ = route.front().z;
            for (const auto &point : route) { minX = std::min(minX, point.x); maxX = std::max(maxX, point.x); minZ = std::min(minZ, point.z); maxZ = std::max(maxZ, point.z); }
            const float spanX = static_cast<float>(std::max(1, maxX - minX));
            const float spanZ = static_cast<float>(std::max(1, maxZ - minZ));
            const float scale = std::min((mapW - 20.0f) / spanX, (mapH - 20.0f) / spanZ);
            const float offsetX = (mapW - spanX * scale) * 0.5f;
            const float offsetY = (mapH - spanZ * scale) * 0.5f;
            auto screenPoint = [&](const BlockPos &point) { return std::pair<float, float>{mapX + offsetX + 10.0f + (point.x - minX) * scale, mapY + offsetY + 10.0f + (point.z - minZ) * scale}; };
            for (std::size_t i = 1; i < route.size(); ++i) {
                const auto [x1, y1] = screenPoint(route[i - 1]); const auto [x2, y2] = screenPoint(route[i]);
                pl::modmenu::DrawCommand segment{}; segment.type = pl::modmenu::DrawCommandType::Line;
                segment.x = x1; segment.y = y1; segment.x3 = x2; segment.y3 = y2; segment.size = 2.0f; segment.color = 0xFF62D8A8; commands.push_back(segment);
            }
            const auto [sx, sy] = screenPoint(route.front()); const auto [gx, gy] = screenPoint(route.back());
            pl::modmenu::DrawCommand startDot{}; startDot.type = pl::modmenu::DrawCommandType::CircleFilled; startDot.x = sx; startDot.y = sy; startDot.size = 4.0f; startDot.color = 0xFF60A5FA; commands.push_back(startDot);
            pl::modmenu::DrawCommand goalDot{}; goalDot.type = pl::modmenu::DrawCommandType::CircleFilled; goalDot.x = gx; goalDot.y = gy; goalDot.size = 4.0f; goalDot.color = 0xFFFFC857; commands.push_back(goalDot);
            commands.push_back(textLine(mapX + 6.0f, mapY + mapH - 13.0f, "PATH PREVIEW", 0xFFD4DCE8));
        }
    }
    pl::modmenu::submitDrawCommands(kModuleId, commands);
}

}
