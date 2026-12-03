#include "Hud.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <span>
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
std::string gPendingCommand;
std::string gModId;

std::vector<unsigned char> readFileBytes(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    return std::vector<unsigned char>(std::istreambuf_iterator<char>(file),
                                      std::istreambuf_iterator<char>());
}

pl::modmenu::DrawCommand textLine(float x, float y, std::string text,
                                  std::uint32_t color, float size = 10.0f) {
    pl::modmenu::DrawCommand command;
    command.type = pl::modmenu::DrawCommandType::Text;
    command.x = x;
    command.y = y;
    command.size = size;
    command.color = color;
    command.text = std::move(text);
    command.fontId = kFontId;
    return command;
}

float clampHudX(float x, const pl::modmenu::HudSurfaceSize &surface, float margin = 4.0f) {
    if (surface.width <= 0.0f) return std::max(margin, x);
    return std::clamp(x, margin, std::max(margin, surface.width - margin));
}

float clampHudY(float y, const pl::modmenu::HudSurfaceSize &surface, float margin = 4.0f) {
    if (surface.height <= 0.0f) return std::max(margin, y);
    return std::clamp(y, margin, std::max(margin, surface.height - margin));
}

bool settingBool(std::string_view value) {
    return value == "true" || value == "1" || value == "on" || value == "yes";
}

bool registerStartStopButton(const std::string &modId) {
    pl::modmenu::unregisterButton(kStopButtonId);
    const Settings &settings = Settings::get();
    if (!settings.getBool("showStartStopButton", true)) return true;

    const float width = static_cast<float>(std::clamp(settings.getDouble("stopButtonWidth", 1.4), 0.6, 4.0));
    const float height = static_cast<float>(std::clamp(settings.getDouble("stopButtonHeight", 1.0), 0.6, 2.0));
    return pl::modmenu::ButtonBuilder(kStopButtonId, "Start / Stop Bot")
        .modId(modId)
        .moduleId(kModuleId)
        .label("START / STOP")
        .androidKeyCode(0)
        .behavior(pl::modmenu::ButtonBehavior::Click)
        .stylePreset(pl::modmenu::ButtonStylePreset::Accent)
        .sizeScale(width, height)
        .onEvent([](std::string_view buttonId, pl::modmenu::ButtonEvent event, float value) {
            (void)buttonId;
            (void)value;
            if (event != pl::modmenu::ButtonEvent::Click) return;

            Bot &bot = Bot::get();
            if (bot.mode() != Bot::Mode::Idle || bot.executorHasPath()) {
                bot.stop();
                bot.log("bot stopped");
                return;
            }

            std::string command = gPendingCommand;
            const auto first = command.find_first_not_of(" \t\r\n");
            if (first == std::string::npos) {
                bot.log("enter a command, then press START");
                return;
            }
            command.erase(0, first);
            const auto last = command.find_last_not_of(" \t\r\n");
            if (last != std::string::npos) command.erase(last + 1);
            if (!command.empty() && command.front() == '!') command.erase(0, 1);
            if (command.empty()) {
                bot.log("enter a command, then press START");
                return;
            }

            for (const auto &line : bot.executeCommand(command)) bot.log(line);
        })
        .registerButton();
}
void submitEditorElements();

void onToggle(std::string_view moduleId, bool enabled) {
    (void)moduleId;
    gShow = enabled;
}

void onConfigChanged(std::string_view moduleId, std::string_view key, std::string_view value) {
    (void)moduleId;
    if (key == kCommandKey) {
        // Editing the text field only stages a command. The floating
        // START / STOP button is the only entry point that runs it.
        gPendingCommand = std::string(value);
        return;
    }
    if (key == kShowKey) {
        gShow = settingBool(value);
        return;
    }

    const auto feedback = Settings::get().set(key, value);
    for (const auto &line : feedback) Bot::get().log(line);

    if (key == "stopButtonWidth" || key == "stopButtonHeight" ||
        key == "showStartStopButton") {
        // Preloader exposes button size controls; its floating-button position
        // is managed by the launcher's button placement UI.
        registerStartStopButton(gModId);
    }
    if (key == "hudX" || key == "hudY" || key == "hudWidth" || key == "hudHeight" ||
        key == "debugX" || key == "debugY" || key == "debugWidth" || key == "debugHeight") {
        submitEditorElements();
    }
}

void submitEditorElements() {
    const Settings &settings = Settings::get();
    const std::array<pl::modmenu::HudEditorElement, 1> statusElements{{
        {
            .elementId = "status",
            .displayName = "LeviBatone status",
            .positionKeyX = "hudX",
            .positionKeyY = "hudY",
            .snapGroup = "levibatone",
            .x = static_cast<float>(settings.getInt("hudX", 12)),
            .y = static_cast<float>(settings.getInt("hudY", 12)),
            .width = static_cast<float>(std::clamp(settings.getInt("hudWidth", 300), 120, 1200)),
            .height = static_cast<float>(std::clamp(settings.getInt("hudHeight", 80), 40, 500)),
            .gridSize = 8.0f,
            .snapThreshold = 12.0f,
            .gridGap = 4.0f,
            .snapFlags = pl::modmenu::HudSnapGrid | pl::modmenu::HudSnapScreenCenter
        }
    }};
    const std::array<pl::modmenu::HudEditorElement, 1> debugElements{{
        {
            .elementId = "debug",
            .displayName = "LeviBatone debug",
            .positionKeyX = "debugX",
            .positionKeyY = "debugY",
            .snapGroup = "levibatone",
            .x = static_cast<float>(settings.getInt("debugX", 12)),
            .y = static_cast<float>(settings.getInt("debugY", 220)),
            .width = static_cast<float>(std::clamp(settings.getInt("debugWidth", 360), 120, 1200)),
            .height = static_cast<float>(std::clamp(settings.getInt("debugHeight", 220), 40, 700)),
            .gridSize = 8.0f,
            .snapThreshold = 12.0f,
            .gridGap = 4.0f,
            .snapFlags = pl::modmenu::HudSnapGrid | pl::modmenu::HudSnapScreenCenter
        }
    }};
    pl::modmenu::submitHudEditorElements(
        kModuleId, std::span<const pl::modmenu::HudEditorElement>(statusElements.data(), statusElements.size()));
    pl::modmenu::submitHudEditorElements(
        kDebugModuleId, std::span<const pl::modmenu::HudEditorElement>(debugElements.data(), debugElements.size()));
}

} // namespace

bool Hud::enable(const std::string &modId, const std::string &fontPath) {
    gModId = modId;
    const auto fontData = readFileBytes(fontPath);
    if (!fontData.empty()) pl::modmenu::registerFont(kFontId, fontData);

    auto status = pl::modmenu::ModuleBuilder(kModuleId, "LeviBatone");
    status.modId(modId)
        .description("Type a command, then press the START / STOP HUD button. Editing the command never runs it.")
        .defaultEnabled(true)
        .onToggle(onToggle)
        .onConfigChanged(onConfigChanged)
        .config(kShowKey, "Show HUD", pl::modmenu::ConfigType::Toggle, "true")
        .config(kCommandKey, "Command (type first, then press START)", pl::modmenu::ConfigType::Text, "")
        .config("hudX", "HUD X position", pl::modmenu::ConfigType::SliderInt, "12", "0", "4096")
        .config("hudY", "HUD Y position", pl::modmenu::ConfigType::SliderInt, "12", "0", "4096")
        .config("hudScale", "HUD text scale", pl::modmenu::ConfigType::SliderFloat, "1.0", "0.6", "2.5")
        .config("hudWidth", "HUD width", pl::modmenu::ConfigType::SliderInt, "300", "120", "1200")
        .config("hudHeight", "HUD height", pl::modmenu::ConfigType::SliderInt, "80", "40", "500")
        .config("hudShowCommandOutput", "Show command output at top-right", pl::modmenu::ConfigType::Toggle, "true")
        .config("showStartStopButton", "Show Start / Stop HUD button", pl::modmenu::ConfigType::Toggle, "true")
        .config("stopButtonWidth", "Start / Stop button width", pl::modmenu::ConfigType::SliderFloat, "1.4", "0.6", "4.0")
        .config("stopButtonHeight", "Start / Stop button height", pl::modmenu::ConfigType::SliderFloat, "1.0", "0.6", "2.0");
    if (!status.registerModule()) return false;

    auto debug = pl::modmenu::ModuleBuilder(kDebugModuleId, "LeviBatone Debug");
    debug.modId(modId)
        .description("Customizable live position, rotation, state-vector, actor-flag, and turn-delta probe.")
        .defaultEnabled(false)
        .onToggle([](std::string_view, bool enabled) { gDebugShow = enabled; })
        .onConfigChanged(onConfigChanged)
        .config("debugX", "Debug X position", pl::modmenu::ConfigType::SliderInt, "12", "0", "4096")
        .config("debugY", "Debug Y position", pl::modmenu::ConfigType::SliderInt, "220", "0", "4096")
        .config("debugScale", "Debug text scale", pl::modmenu::ConfigType::SliderFloat, "1.0", "0.6", "2.5")
        .config("debugWidth", "Debug width", pl::modmenu::ConfigType::SliderInt, "360", "120", "1200")
        .config("debugHeight", "Debug height", pl::modmenu::ConfigType::SliderInt, "220", "40", "700")
        .config("debugShowPosition", "Show position", pl::modmenu::ConfigType::Toggle, "true")
        .config("debugShowRotation", "Show rotation", pl::modmenu::ConfigType::Toggle, "true")
        .config("debugShowStateVector", "Show state vector", pl::modmenu::ConfigType::Toggle, "true")
        .config("debugShowActorFlags", "Show actor flags", pl::modmenu::ConfigType::Toggle, "true")
        .config("debugShowTurnProbe", "Show turn-delta probe", pl::modmenu::ConfigType::Toggle, "true");
    if (!debug.registerModule()) {
        pl::modmenu::unregisterModule(kModuleId);
        return false;
    }

    submitEditorElements();
    return registerStartStopButton(modId);
}

void Hud::disable() {
    gModId.clear();
    pl::modmenu::unregisterButton(kStopButtonId);
    pl::modmenu::unregisterModule(kModuleId);
    pl::modmenu::unregisterModule(kDebugModuleId);
}

void Hud::renderDebug(sdk::Player *player) {
    if (!gDebugShow || !player) return;

    const Settings &settings = Settings::get();
    const auto surface = pl::modmenu::getHudSurfaceSize();
    const float scale = static_cast<float>(std::clamp(settings.getDouble("debugScale", 1.0), 0.6, 2.5));
    const float x = clampHudX(static_cast<float>(settings.getInt("debugX", 12)), surface);
    float y = clampHudY(static_cast<float>(settings.getInt("debugY", 220)), surface);
    const float step = 14.0f * scale;

    std::vector<pl::modmenu::DrawCommand> commands;
    commands.reserve(24);
    auto line = [&](const std::string &text, std::uint32_t color) {
        commands.push_back(textLine(x, y, text, color, 10.0f * scale));
        y += step;
    };

    if (settings.getBool("debugShowPosition", true)) {
        const sdk::Vec3 pos = player->position();
        line("pos " + std::to_string(pos.x) + " " + std::to_string(pos.y) + " " + std::to_string(pos.z),
             0xFFFFFFFF);
    }
    if (settings.getBool("debugShowRotation", true)) {
        const sdk::Vec2 rot = player->rotation();
        line("rot pitch " + std::to_string(rot.x) + " yaw " + std::to_string(rot.y), 0xFFFFFFFF);
    }

    if (settings.getBool("debugShowStateVector", true)) {
        auto **componentPtr = reinterpret_cast<void **>(
            reinterpret_cast<std::uintptr_t>(player) + sdk::offsets::Actor::mStateVectorComponent);
        void *stateComponent = componentPtr ? *componentPtr : nullptr;
        if (stateComponent) {
            for (int i = 0; i < 3; ++i) {
                const sdk::Vec3 v = sdk::field<sdk::Vec3>(stateComponent, static_cast<std::size_t>(i) * 12);
                line("vec" + std::to_string(i) + " " + std::to_string(v.x) + " " +
                         std::to_string(v.y) + " " + std::to_string(v.z),
                     i == 2 ? 0xFF55FFFF : 0xFFAAAAAA);
            }
        }
    }

    if (settings.getBool("debugShowActorFlags", true)) {
        void *wrapper = sdk::field<void *>(player, sdk::offsets::Actor::mEntityDataProbe);
        if (wrapper) {
            void *component = sdk::field<void *>(wrapper, 0);
            if (component) {
                auto **begin = sdk::field<void **>(component, 0);
                auto **end = sdk::field<void **>(component, sizeof(void *));
                if (begin && end && end > begin) {
                    const std::size_t count = static_cast<std::size_t>(end - begin);
                    if (count > 0 && begin[0]) {
                        const std::uint64_t flags = sdk::field<std::uint64_t>(begin[0], 0xC);
                        line("actor flags items=" + std::to_string(count), 0xFFAAAAAA);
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
    }

    if (settings.getBool("debugShowTurnProbe", true)) {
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
    }

    pl::modmenu::submitDrawCommands(kDebugModuleId, commands);
}

void Hud::tick(sdk::Player *player) {
    renderDebug(player);
    if (!gShow || !player) return;

    Bot &bot = Bot::get();
    const auto *goal = bot.goal();
    const auto snap = bot.executorSnapshot();
    const Settings &settings = Settings::get();
    const auto surface = pl::modmenu::getHudSurfaceSize();

    const float scale = static_cast<float>(std::clamp(settings.getDouble("hudScale", 1.0), 0.6, 2.5));
    const float x = clampHudX(static_cast<float>(settings.getInt("hudX", 12)), surface);
    const float y = clampHudY(static_cast<float>(settings.getInt("hudY", 12)), surface);
    const float step = 14.0f * scale;

    std::string status = std::string("LeviBatone ") + std::string(Version);
    status += " - " + bot.modeLabel();
    if (bot.mode() != Bot::Mode::Idle && !bot.executorHasPath() && goal) status += " (finding path)";

    std::string pathLine = "path " + std::to_string(snap.edgeIndex) + "/" + std::to_string(snap.edgeCount);
    if (snap.breaking) pathLine += " | breaking";
    if (snap.placing) pathLine += " | placing";
    if (bot.mode() == Bot::Mode::Mine) {
        pathLine += " | mined " + std::to_string(bot.minedCount());
        if (bot.mineRemaining() > 0) pathLine += "/" + std::to_string(bot.mineRemaining());
    }

    std::vector<pl::modmenu::DrawCommand> commands;
    commands.reserve(16);
    commands.push_back(textLine(x, y, status, 0xFF55FF55, 10.0f * scale));
    commands.push_back(textLine(x, y + step, pathLine, 0xFFFFFFFF, 10.0f * scale));
    commands.push_back(textLine(
        x, y + step * 2.0f,
        std::string("break:") + (settings.getBool("allowBreak") ? "on" : "off") +
            " place:" + (settings.getBool("allowPlace") ? "on" : "off") +
            " sprint:" + (settings.getBool("allowSprint") ? "on" : "off") +
            " parkour:" + (settings.getBool("allowParkour") ? "on" : "off"),
        0xFFAAAAAA, 10.0f * scale));

    if (settings.getBool("hudShowCommandOutput", true)) {
        const float outputX = surface.width > 0.0f
                                  ? clampHudX(surface.width - 210.0f, surface)
                                  : 230.0f;
        float outputY = 12.0f;
        commands.push_back(textLine(outputX, outputY, "LeviBatone output", 0xFF55FF55, 10.0f * scale));
        outputY += step;
        int shown = 0;
        for (const auto &message : bot.messages()) {
            if (shown >= 5) break;
            commands.push_back(textLine(outputX, outputY, message.text, 0xFFFFFF00, 10.0f * scale));
            outputY += step;
            ++shown;
        }
    }

    pl::modmenu::submitDrawCommands(kModuleId, commands);
}

}
