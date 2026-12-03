#include "Hud.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cctype>
#include <charconv>
#include <fstream>
#include <initializer_list>
#include <mutex>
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
constexpr const char *kVisualModuleId = "levibatone.visual";
constexpr const char *kHudModuleId = "levibatone.hud";
constexpr const char *kPathfindModuleId = "levibatone.pathfind";
constexpr const char *kParkourModuleId = "levibatone.parkour";
constexpr const char *kSchematicModuleId = "levibatone.schematic";
constexpr const char *kHudStopButtonId = "levibatone.hud.stop";
constexpr const char *kHudPauseButtonId = "levibatone.hud.pause";
constexpr const char *kStartCommandKey = "startCommand";
constexpr const char *kCommandKey = "command";
constexpr const char *kShowKey = "show";
constexpr const char *kFontId = "levibatone.font";
constexpr const char *kBotOutputPlaceholder = "LEVIBATONE_BOT_OUTPUT_SLOT_8F5A";

std::mutex gBotOutputMutex;
std::string gSchemaTemplate;
std::string gLastBotOutputText;
std::string gRuntimeDiagnostics = "Runtime: waiting for native hook scan";
std::atomic<bool> gBotOutputDirty{true};

bool gShow = true;
bool gRuntimeReady = false;
std::string gPendingCommand;
std::string gModId;
pl::modmenu::ModuleBuilder *gSchemaBackingModule = nullptr;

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

std::string jsonEscape(std::string_view value) {
    std::string escaped;
    escaped.reserve(value.size() + 16);
    for (unsigned char ch : value) {
        switch (ch) {
            case '"': escaped += "\\\""; break;
            case '\\': escaped += "\\\\"; break;
            case '\b': escaped += "\\b"; break;
            case '\f': escaped += "\\f"; break;
            case '\n': escaped += "\\n"; break;
            case '\r': escaped += "\\r"; break;
            case '\t': escaped += "\\t"; break;
            default:
                if (ch < 0x20) {
                    static constexpr char hex[] = "0123456789ABCDEF";
                    escaped += "\\u00";
                    escaped += hex[(ch >> 4) & 0x0F];
                    escaped += hex[ch & 0x0F];
                } else {
                    escaped += static_cast<char>(ch);
                }
                break;
        }
    }
    return escaped;
}

std::string runtimeDiagnosticsSnapshot() {
    std::lock_guard<std::mutex> lock(gBotOutputMutex);
    return gRuntimeDiagnostics;
}

std::string makeBotOutputDescription() {
    std::string output = runtimeDiagnosticsSnapshot();
    const Settings &settings = Settings::get();
    const auto state = [](bool enabled) { return enabled ? "ON" : "OFF"; };

    output += "\nModules: Visual ";
    output += state(settings.getBool("moduleVisualEnabled"));
    output += " | HUD ";
    output += state(settings.getBool("moduleHudEnabled"));
    output += " | Pathfind ";
    output += state(settings.getBool("modulePathfindEnabled"));
    output += " | Parkour ";
    output += state(settings.getBool("moduleParkourEnabled"));
    output += " | Schematics ";
    output += state(settings.getBool("moduleSchematicEnabled"));

    const auto messages = Bot::get().messages();
    if (messages.empty()) {
        output += "\nNo bot output yet. Enter 'status' and press START to inspect runtime hooks.";
    } else {
        output += "\nRecent bot output:";
        const std::size_t first = messages.size() > 5 ? messages.size() - 5 : 0;
        for (std::size_t i = first; i < messages.size(); ++i) {
            output += "\n> ";
            output += messages[i].text;
        }
    }

    constexpr std::size_t kMaxOutputChars = 1800;
    if (output.size() > kMaxOutputChars) {
        output.resize(kMaxOutputChars);
        output += "\n... output truncated";
    }
    return output;
}

void refreshBotOutputSchema() {
    std::string schemaTemplate;
    {
        std::lock_guard<std::mutex> lock(gBotOutputMutex);
        schemaTemplate = gSchemaTemplate;
    }
    if (schemaTemplate.empty()) return;

    const std::string output = makeBotOutputDescription();
    {
        std::lock_guard<std::mutex> lock(gBotOutputMutex);
        if (output == gLastBotOutputText) return;
    }

    const std::string placeholder(kBotOutputPlaceholder);
    const auto position = schemaTemplate.find(placeholder);
    if (position == std::string::npos) return;
    schemaTemplate.replace(position, placeholder.size(), jsonEscape(output));

    if (pl::modmenu::setConfigSchemaJson(kModuleId, schemaTemplate)) {
        std::lock_guard<std::mutex> lock(gBotOutputMutex);
        gLastBotOutputText = output;
    }
}

void submitEditorElements();

void startPendingCommand() {
    Bot &bot = Bot::get();
    if (!gShow) {
        bot.log("enable LeviBatone in Modules before using commands");
        return;
    }

    std::string command = gPendingCommand;
    const auto first = command.find_first_not_of(" \\t\\r\\n");
    if (first == std::string::npos) {
        bot.log("enter a command above, then press START");
        return;
    }
    command.erase(0, first);
    const auto last = command.find_last_not_of(" \\t\\r\\n");
    if (last != std::string::npos) command.erase(last + 1);
    if (!command.empty() && command.front() == '!') command.erase(0, 1);
    if (command.empty()) {
        bot.log("enter a command above, then press START");
        return;
    }

    std::string commandName = command;
    const auto space = commandName.find_first_of(" \\t");
    if (space != std::string::npos) commandName.erase(space);
    std::transform(commandName.begin(), commandName.end(), commandName.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });

    // Read-only diagnostics and help must work even while native game hooks
    // are unavailable, so the user can see exactly why gameplay commands stop.
    const bool diagnosticCommand =
        commandName == "status" || commandName == "settings" || commandName == "help";
    if (!gRuntimeReady && !diagnosticCommand) {
        bot.log("START blocked: native Minecraft hooks are not ready. Run 'status' to see which hooks are missing.");
        return;
    }
    if (gRuntimeReady && !diagnosticCommand &&
        (bot.mode() != Bot::Mode::Idle || bot.executorHasPath())) {
        bot.log("a task is already active; use the STOP HUD button before starting another");
        return;
    }

    for (const auto &line : bot.executeCommand(command)) bot.log(line);
}

bool registerHudActionButtons(const std::string &modId) {
    pl::modmenu::unregisterButton(kHudStopButtonId);
    pl::modmenu::unregisterButton(kHudPauseButtonId);

    const Settings &settings = Settings::get();
    if (!settings.getBool("moduleHudEnabled", false)) return true;

    bool ok = true;
    if (settings.getBool("showStopButton", true)) {
        const float width = static_cast<float>(
            std::clamp(settings.getDouble("stopButtonWidth", 1.4), 0.6, 4.0));
        const float height = static_cast<float>(
            std::clamp(settings.getDouble("stopButtonHeight", 1.0), 0.6, 2.0));
        const bool registered = pl::modmenu::ButtonBuilder(kHudStopButtonId, "Stop LeviBatone")
            .modId(modId)
            .moduleId(kModuleId)
            .label("STOP")
            .androidKeyCode(0)
            .behavior(pl::modmenu::ButtonBehavior::Click)
            .stylePreset(pl::modmenu::ButtonStylePreset::Accent)
            .sizeScale(width, height)
            .onEvent([](std::string_view buttonId, pl::modmenu::ButtonEvent event, float value) {
                (void)buttonId;
                (void)value;
                if (event != pl::modmenu::ButtonEvent::Click) return;
                Bot &bot = Bot::get();
                const Settings &settings = Settings::get();
                if (!settings.getBool("moduleHudEnabled", false) ||
                    !settings.getBool("showStopButton", true)) {
                    bot.log("STOP button is OFF in LeviBatone > HUD");
                    return;
                }
                const bool active = bot.mode() != Bot::Mode::Idle || bot.executorHasPath();
                bot.stop();
                bot.log(active ? "bot stopped" : "nothing to stop");
            })
            .registerButton();
        ok = registered && ok;
    }

    if (settings.getBool("showPauseResumeButton", true)) {
        const float width = static_cast<float>(
            std::clamp(settings.getDouble("pauseButtonWidth", 2.4), 0.6, 4.0));
        const float height = static_cast<float>(
            std::clamp(settings.getDouble("pauseButtonHeight", 1.0), 0.6, 2.0));
        const bool registered = pl::modmenu::ButtonBuilder(kHudPauseButtonId, "Pause / Resume LeviBatone")
            .modId(modId)
            .moduleId(kModuleId)
            .label("PAUSE / RESUME")
            .androidKeyCode(0)
            .behavior(pl::modmenu::ButtonBehavior::Click)
            .stylePreset(pl::modmenu::ButtonStylePreset::Accent)
            .sizeScale(width, height)
            .onEvent([](std::string_view buttonId, pl::modmenu::ButtonEvent event, float value) {
                (void)buttonId;
                (void)value;
                if (event != pl::modmenu::ButtonEvent::Click) return;
                Bot &bot = Bot::get();
                const Settings &settings = Settings::get();
                if (!settings.getBool("moduleHudEnabled", false) ||
                    !settings.getBool("showPauseResumeButton", true)) {
                    bot.log("PAUSE / RESUME button is OFF in LeviBatone > HUD");
                    return;
                }
                if (bot.isPaused()) bot.resume();
                else bot.pause();
            })
            .registerButton();
        ok = registered && ok;
    }
    return ok;
}

void submitEditorElements();

void onToggle(std::string_view moduleId, bool enabled) {
    (void)moduleId;
    gShow = enabled;

    // LeviLauncher refreshes external floating buttons when the parent module
    // changes state. Re-register before the parent module becomes visible again.
    if (enabled) {
        registerHudActionButtons(gModId);
    } else {
        pl::modmenu::unregisterButton(kHudStopButtonId);
        pl::modmenu::unregisterButton(kHudPauseButtonId);
        if (Bot::get().mode() != Bot::Mode::Idle || Bot::get().executorHasPath()) {
            Bot::get().stop();
            Bot::get().log("LeviBatone disabled; active task stopped");
        }
    }
}

void onModuleToggle(std::string_view moduleId, bool enabled) {
    const char *settingKey = nullptr;
    if (moduleId == kVisualModuleId) settingKey = "moduleVisualEnabled";
    else if (moduleId == kHudModuleId) settingKey = "moduleHudEnabled";
    else if (moduleId == kPathfindModuleId) settingKey = "modulePathfindEnabled";
    else if (moduleId == kParkourModuleId) settingKey = "moduleParkourEnabled";
    else if (moduleId == kSchematicModuleId) settingKey = "moduleSchematicEnabled";

    if (settingKey) {
        const auto feedback = Settings::get().set(settingKey, enabled ? "true" : "false");
        for (const auto &line : feedback) Bot::get().log(line);
    }

    if (moduleId == kHudModuleId) {
        registerHudActionButtons(gModId);
    } else if (!enabled && moduleId == kPathfindModuleId) {
        if (Bot::get().mode() != Bot::Mode::Idle && Bot::get().mode() != Bot::Mode::Build) {
            Bot::get().stop();
            Bot::get().log("Pathfind disabled; active path task stopped");
        }
    } else if (!enabled && moduleId == kSchematicModuleId) {
        if (Bot::get().mode() == Bot::Mode::Build) {
            Bot::get().stop();
            Bot::get().log("Schematics disabled; active build stopped");
        }
    }
}

void addSchemaNode(pl::modmenu::ConfigSchemaBuilder &schema,
                   const Settings &settings,
                   const std::string &category,
                   const std::string &key,
                   const std::string &title,
                   pl::modmenu::ConfigControlTypeV2 type,
                   const std::string &defaultValue,
                   const std::string &minValue = {},
                   const std::string &maxValue = {},
                   const std::string &step = {},
                   const std::string &description = {}) {
    pl::modmenu::ConfigNodeV2 node;
    node.id = key;
    node.key = key;
    node.category = category;
    node.title = title;
    node.description = description;
    node.type = type;
    node.defaultValue = defaultValue;
    node.minValue = minValue;
    node.maxValue = maxValue;
    node.step = step;
    if (type == pl::modmenu::ConfigControlTypeV2::Color) node.colorAlpha = false;

    if (key == kCommandKey) {
        node.placeholder = "goto 100 64 -200 | mine iron_ore | follow | build list";
        node.maxLength = 256;
    }

    // Values belong to ModuleBuilder's V1 config entries, not to this static V2
    // schema. Launcher rebuilds UnifiedMod when the menu is reopened; a
    // current_value embedded here would otherwise overwrite the latest value
    // with the value from the first registration.
    node.currentValue.clear();
    node.hasCurrentValue = false;

    // Keep one backing entry for each V2 setting. SetRegisteredModuleConfig()
    // updates this current_value before calling onConfigChanged(), so the
    // Launcher can restore it when it recreates the module view.
    if (gSchemaBackingModule && !key.empty() && key != kCommandKey) {
        pl::modmenu::ConfigType legacyType = pl::modmenu::ConfigType::Text;
        switch (type) {
            case pl::modmenu::ConfigControlTypeV2::Toggle:
                legacyType = pl::modmenu::ConfigType::Toggle;
                break;
            case pl::modmenu::ConfigControlTypeV2::SliderInt:
                legacyType = pl::modmenu::ConfigType::SliderInt;
                break;
            case pl::modmenu::ConfigControlTypeV2::SliderFloat:
                legacyType = pl::modmenu::ConfigType::SliderFloat;
                break;
            case pl::modmenu::ConfigControlTypeV2::Color:
                legacyType = pl::modmenu::ConfigType::Color;
                break;
            case pl::modmenu::ConfigControlTypeV2::Text:
                legacyType = pl::modmenu::ConfigType::Text;
                break;
            case pl::modmenu::ConfigControlTypeV2::Button:
                legacyType = pl::modmenu::ConfigType::Button;
                break;
            default:
                legacyType = pl::modmenu::ConfigType::Text;
                break;
        }
        gSchemaBackingModule->config(
            key, title, legacyType, settings.getString(key, defaultValue),
            minValue, maxValue);
    }

    schema.node(std::move(node));
}

void addToggle(pl::modmenu::ConfigSchemaBuilder &schema, const Settings &settings,
               const std::string &category, const std::string &key,
               const std::string &title, bool defaultValue,
               const std::string &description = {}) {
    addSchemaNode(schema, settings, category, key, title,
                  pl::modmenu::ConfigControlTypeV2::Toggle,
                  defaultValue ? "true" : "false", {}, {}, {}, description);
}

void addSliderInt(pl::modmenu::ConfigSchemaBuilder &schema, const Settings &settings,
                  const std::string &category, const std::string &key,
                  const std::string &title, int defaultValue, int minimum, int maximum,
                  int step = 1, const std::string &description = {}) {
    addSchemaNode(schema, settings, category, key, title,
                  pl::modmenu::ConfigControlTypeV2::SliderInt,
                  std::to_string(defaultValue), std::to_string(minimum),
                  std::to_string(maximum), std::to_string(step), description);
}

void addSliderFloat(pl::modmenu::ConfigSchemaBuilder &schema, const Settings &settings,
                    const std::string &category, const std::string &key,
                    const std::string &title, const std::string &defaultValue,
                    const std::string &minimum, const std::string &maximum,
                    const std::string &step, const std::string &description = {}) {
    addSchemaNode(schema, settings, category, key, title,
                  pl::modmenu::ConfigControlTypeV2::SliderFloat,
                  defaultValue, minimum, maximum, step, description);
}

void addColor(pl::modmenu::ConfigSchemaBuilder &schema, const Settings &settings,
              const std::string &category, const std::string &key,
              const std::string &title, const std::string &defaultValue) {
    addSchemaNode(schema, settings, category, key, title,
                  pl::modmenu::ConfigControlTypeV2::Color, defaultValue);
}

void addInfo(pl::modmenu::ConfigSchemaBuilder &schema,
             const std::string &category,
             const std::string &id,
             const std::string &title,
             const std::string &description) {
    pl::modmenu::ConfigNodeV2 node;
    node.id = id;
    node.category = category;
    node.title = title;
    node.description = description;
    node.type = pl::modmenu::ConfigControlTypeV2::Info;
    schema.node(std::move(node));
}

std::uint32_t settingColor(const Settings &settings, const std::string &key,
                           std::uint32_t fallback) {
    if (!settings.getBool("moduleVisualEnabled", false)) return fallback;
    std::string value = settings.getString(key);
    if (!value.empty() && value.front() == '#') value.erase(value.begin());
    if (value.size() != 6 && value.size() != 8) return fallback;

    std::uint32_t parsed = 0;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed, 16);
    if (result.ec != std::errc{} || result.ptr != value.data() + value.size()) return fallback;
    return value.size() == 6 ? (0xFF000000u | parsed) : parsed;
}

void onConfigChanged(std::string_view moduleId, std::string_view key, std::string_view value) {
    (void)moduleId;
    if (key == kCommandKey) {
        // Keep the staged command in both the native V1 config entry and the
        // mod's persistent settings file. The V2 node deliberately has no
        // current_value so it cannot override this live value on menu reopen.
        gPendingCommand = std::string(value);
        (void)Settings::get().set(kCommandKey, value);
        return;
    }
    if (key == kStartCommandKey) {
        gPendingCommand = Settings::get().getString(kCommandKey, gPendingCommand);
        startPendingCommand();
        refreshBotOutputSchema();
        return;
    }
    if (key == kShowKey) {
        // The legacy "Show HUD" option controls only the status overlay,
        // never the enabled state of the parent LeviBatone module.
        const auto feedback = Settings::get().set("hudVisible", settingBool(value) ? "true" : "false");
        for (const auto &line : feedback) Bot::get().log(line);
        refreshBotOutputSchema();
        return;
    }

    const auto feedback = Settings::get().set(key, value);
    for (const auto &line : feedback) Bot::get().log(line);
    refreshBotOutputSchema();

    if (key == "stopButtonWidth" || key == "stopButtonHeight" ||
        key == "pauseButtonWidth" || key == "pauseButtonHeight" ||
        key == "showStopButton" || key == "showPauseResumeButton" ||
        key == "moduleHudEnabled") {
        // Both action overlays belong to the parent LeviBatone module, which
        // makes them draggable in LeviLauncher's HUD Editor.
        registerHudActionButtons(gModId);
    }

    if (key == "modulePathfindEnabled" && !settingBool(value)) {
        if (Bot::get().mode() != Bot::Mode::Idle && Bot::get().mode() != Bot::Mode::Build) {
            Bot::get().stop();
            Bot::get().log("Pathfind submodule disabled; active path task stopped");
        }
    }
    if (key == "moduleParkourEnabled" && !settingBool(value)) {
        if (Bot::get().mode() != Bot::Mode::Idle && Bot::get().mode() != Bot::Mode::Build) {
            Bot::get().stop();
            Bot::get().log("Parkour submodule disabled; active path task stopped so no queued parkour jump is executed");
        }
    }
    if (key == "moduleSchematicEnabled" && !settingBool(value) &&
        Bot::get().mode() == Bot::Mode::Build) {
        Bot::get().stop();
        Bot::get().log("Schematics submodule disabled; active build stopped");
    }
    if (key == "hudX" || key == "hudY" || key == "hudWidth" || key == "hudHeight" ||
        key == "debugX" || key == "debugY" || key == "debugWidth" || key == "debugHeight") {
        submitEditorElements();
    }
}


struct LegacyConfigEntry {
    const char *key;
    const char *title;
    pl::modmenu::ConfigType type;
    const char *defaultValue;
    const char *minValue;
    const char *maxValue;
};

bool registerLegacySettingsModule(
    const char *moduleId,
    const char *displayName,
    const char *description,
    std::initializer_list<LegacyConfigEntry> entries) {
    auto module = pl::modmenu::ModuleBuilder(moduleId, displayName);
    module.modId(gModId)
        .description(description)
        .defaultEnabled(false)
        .onToggle(onModuleToggle)
        .onConfigChanged(onConfigChanged);

    for (const auto &entry : entries) {
        module.config(entry.key, entry.title, entry.type,
                      entry.defaultValue, entry.minValue, entry.maxValue);
    }
    return module.registerModule();
}

// These standalone modules use the original ModuleBuilder + config()
// mechanism. They remain separate toggleable entries even when the launcher
// also supports V2 categories inside the parent Bot module.
bool registerLegacySettingsModules() {
    bool ok = true;

    const bool visualOk = registerLegacySettingsModule(
        kVisualModuleId, "Customize Visual",
        "Visual appearance, colors, text scale, and debug overlay.",
        {
            {"hudScale", "HUD text scale", pl::modmenu::ConfigType::SliderFloat, "1.0", "0.6", "2.5"},
            {"debugScale", "Debug text scale", pl::modmenu::ConfigType::SliderFloat, "1.0", "0.6", "2.5"},
            {"debugEnabled", "Enable debug overlay", pl::modmenu::ConfigType::Toggle, "false", "", ""},
            {"debugShowPosition", "Show player position", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"debugShowRotation", "Show player rotation", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"debugShowStateVector", "Show state vector", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"debugShowActorFlags", "Show actor flags", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"debugShowTurnProbe", "Show turn-delta probe", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"hudAccentColor", "HUD accent color", pl::modmenu::ConfigType::Color, "#55FF55", "", ""},
            {"hudTextColor", "HUD text color", pl::modmenu::ConfigType::Color, "#FFFFFF", "", ""},
            {"hudInfoColor", "HUD information color", pl::modmenu::ConfigType::Color, "#AAAAAA", "", ""},
            {"hudOutputColor", "Command output color", pl::modmenu::ConfigType::Color, "#FFFF00", "", ""},
            {"debugTextColor", "Debug text color", pl::modmenu::ConfigType::Color, "#FFFFFF", "", ""}
        });
    ok = visualOk && ok;

    const bool hudOk = registerLegacySettingsModule(
        kHudModuleId, "HUD",
        "HUD visibility, position, size, command output, and Start / Stop button.",
        {
            {"show", "Show HUD", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"hudX", "HUD X position", pl::modmenu::ConfigType::SliderInt, "12", "0", "4096"},
            {"hudY", "HUD Y position", pl::modmenu::ConfigType::SliderInt, "12", "0", "4096"},
            {"hudWidth", "HUD width", pl::modmenu::ConfigType::SliderInt, "300", "120", "1200"},
            {"hudHeight", "HUD height", pl::modmenu::ConfigType::SliderInt, "80", "40", "500"},
            {"hudShowCommandOutput", "Show command output", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"showStartStopButton", "Show Start / Stop button", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"stopButtonWidth", "Start / Stop button width", pl::modmenu::ConfigType::SliderFloat, "1.4", "0.6", "4.0"},
            {"stopButtonHeight", "Start / Stop button height", pl::modmenu::ConfigType::SliderFloat, "1.0", "0.6", "2.0"},
            {"debugX", "Debug X position", pl::modmenu::ConfigType::SliderInt, "12", "0", "4096"},
            {"debugY", "Debug Y position", pl::modmenu::ConfigType::SliderInt, "220", "0", "4096"},
            {"debugWidth", "Debug width", pl::modmenu::ConfigType::SliderInt, "360", "120", "1200"},
            {"debugHeight", "Debug height", pl::modmenu::ConfigType::SliderInt, "220", "40", "700"}
        });
    ok = hudOk && ok;

    const bool pathfindOk = registerLegacySettingsModule(
        kPathfindModuleId, "Pathfind",
        "Pathfinding permissions, costs, scan distance, follow, and search limits.",
        {
            {"allowBreak", "Allow breaking blocks", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"allowPlace", "Allow placing blocks", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"allowSprint", "Allow sprint", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"allowDownward", "Allow mining downward", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"maxFallHeightNoWater", "Maximum safe fall height", pl::modmenu::ConfigType::SliderInt, "3", "0", "8"},
            {"costHeuristic", "Path heuristic", pl::modmenu::ConfigType::SliderFloat, "3.563", "1.0", "8.0"},
            {"blockPlacementPenalty", "Block placement penalty", pl::modmenu::ConfigType::SliderFloat, "20", "0", "100"},
            {"blockBreakAdditionalPenalty", "Block break penalty", pl::modmenu::ConfigType::SliderFloat, "2", "0", "20"},
            {"jumpPenalty", "Jump penalty", pl::modmenu::ConfigType::SliderFloat, "2", "0", "20"},
            {"walkOnWaterOnePenalty", "Walking on water penalty", pl::modmenu::ConfigType::SliderFloat, "3", "0", "20"},
            {"mineGoalUpdateInterval", "Mining scan update interval", pl::modmenu::ConfigType::SliderInt, "5", "1", "40"},
            {"movementTimeoutTicks", "Movement timeout ticks", pl::modmenu::ConfigType::SliderInt, "100", "20", "500"},
            {"maxNodes", "Maximum pathfinding nodes", pl::modmenu::ConfigType::SliderInt, "15000", "1000", "50000"},
            {"primaryTimeoutMs", "Primary search timeout (ms)", pl::modmenu::ConfigType::SliderInt, "300", "50", "2000"},
            {"failureTimeoutMs", "Failure search timeout (ms)", pl::modmenu::ConfigType::SliderInt, "1500", "100", "5000"},
            {"mineScanRadius", "Mining scan radius", pl::modmenu::ConfigType::SliderInt, "24", "4", "64"},
            {"followRadius", "Follow distance", pl::modmenu::ConfigType::SliderInt, "3", "0", "16"},
            {"followRange", "Follow search range", pl::modmenu::ConfigType::SliderInt, "30", "8", "128"},
            {"followUpdateInterval", "Follow update interval", pl::modmenu::ConfigType::SliderInt, "10", "1", "100"},
            {"exploreForBlocks", "Explore when target is not found", pl::modmenu::ConfigType::Toggle, "true", "", ""},
            {"farmReplant", "Replant crops after harvesting", pl::modmenu::ConfigType::Toggle, "true", "", ""}
        });
    ok = pathfindOk && ok;

    const bool parkourOk = registerLegacySettingsModule(
        kParkourModuleId, "Parkour",
        "Automatic parkour and diagonal movement settings.",
        {
            {"allowParkour", "Enable parkour", pl::modmenu::ConfigType::Toggle, "false", "", ""},
            {"parkourMaxJumpBlocks", "Maximum parkour jump distance", pl::modmenu::ConfigType::SliderInt, "4", "2", "4"},
            {"allowDiagonalAscend", "Allow diagonal ascending", pl::modmenu::ConfigType::Toggle, "false", "", ""},
            {"allowDiagonalDescend", "Allow diagonal descending", pl::modmenu::ConfigType::Toggle, "false", "", ""}
        });
    ok = parkourOk && ok;

    const bool schematicOk = registerLegacySettingsModule(
        kSchematicModuleId, "Schematics",
        "Schematic loading and structure building options. Commands: build list, build <file>, build status, build pause, build resume, build skip.",
        {
            {"schematicSkipAir", "Skip air cells", pl::modmenu::ConfigType::Toggle, "false", "", ""},
            {"schematicMaxBlocks", "Maximum schematic cells", pl::modmenu::ConfigType::SliderInt, "100000", "1000", "200000"},
            {"schematicPlaceCooldownTicks", "Placement cooldown (ticks)", pl::modmenu::ConfigType::SliderInt, "4", "1", "20"}
        });
    ok = schematicOk && ok;

    return ok;
}

void unregisterLegacySettingsModules() {
    pl::modmenu::unregisterModule(kVisualModuleId);
    pl::modmenu::unregisterModule(kHudModuleId);
    pl::modmenu::unregisterModule(kPathfindModuleId);
    pl::modmenu::unregisterModule(kParkourModuleId);
    pl::modmenu::unregisterModule(kSchematicModuleId);
}

void submitEditorElements() {
    const Settings &settings = Settings::get();
    const std::array<pl::modmenu::HudEditorElement, 2> editorElements{{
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
        },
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
        kModuleId, std::span<const pl::modmenu::HudEditorElement>(editorElements.data(), editorElements.size()));
}


void appendDebugDrawCommands(sdk::Player *player, std::vector<pl::modmenu::DrawCommand> &commands) {
    if (!player) return;

    const Settings &settings = Settings::get();
    if (!settings.getBool("moduleVisualEnabled", false) ||
        !settings.getBool("debugEnabled", false)) return;
    const auto surface = pl::modmenu::getHudSurfaceSize();
    const float scale = static_cast<float>(std::clamp(settings.getDouble("debugScale", 1.0), 0.6, 2.5));
    const float x = clampHudX(static_cast<float>(settings.getInt("debugX", 12)), surface);
    float y = clampHudY(static_cast<float>(settings.getInt("debugY", 220)), surface);
    const float step = 14.0f * scale;

    auto line = [&](const std::string &text, std::uint32_t color) {
        commands.push_back(textLine(x, y, text, color, 10.0f * scale));
        y += step;
    };

    if (settings.getBool("debugShowPosition", true)) {
        const sdk::Vec3 pos = player->position();
        line("pos " + std::to_string(pos.x) + " " + std::to_string(pos.y) + " " + std::to_string(pos.z),
             settingColor(settings, "debugTextColor", 0xFFFFFFFFu));
    }
    if (settings.getBool("debugShowRotation", true)) {
        const sdk::Vec2 rot = player->rotation();
        line("rot pitch " + std::to_string(rot.x) + " yaw " + std::to_string(rot.y),
             settingColor(settings, "debugTextColor", 0xFFFFFFFFu));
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
                     settingColor(settings, "debugTextColor", i == 2 ? 0xFF55FFFFu : 0xFFAAAAAAu));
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
                        line("actor flags items=" + std::to_string(count), settingColor(settings, "debugTextColor", 0xFFAAAAAAu));
                        for (int half = 0; half < 2; ++half) {
                            std::string bits;
                            for (int b = 31; b >= 0; --b) {
                                bits += ((flags >> (half * 32 + b)) & 1ULL) ? '1' : '0';
                            }
                            line((half == 0 ? "f63..32 " : "f31..00 ") + bits,
                                 settingColor(settings, "debugTextColor", 0xFF55FF55u));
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
                 settingColor(settings, "debugTextColor", 0xFFFFFF55u));
            line("turn diff " + std::to_string(obs.diff.x) + " " + std::to_string(obs.diff.y),
                 0xFFFFFF55);
            const bool same = std::abs(obs.arg.x - obs.diff.x) < 0.01f &&
                              std::abs(obs.arg.y - obs.diff.y) < 0.01f;
            const bool sameMagnitude = std::abs(std::abs(obs.arg.x) - std::abs(obs.diff.x)) < 0.01f &&
                                       std::abs(std::abs(obs.arg.y) - std::abs(obs.diff.y)) < 0.01f;
            line(same ? "verdict: DELTA (arg == rotation change)"
                 : sameMagnitude ? "verdict: ABSOLUTE-SET (sign flip?)"
                                 : "verdict: unclear (move the camera by touch)",
                 settingColor(settings, "debugTextColor", same ? 0xFF55FF55u : 0xFFAA5555u));
        } else {
            line("turn probe: move the camera by touch", settingColor(settings, "debugTextColor", 0xFFAAAAAAu));
        }
    }

}

} // namespace

void Hud::setRuntimeReady(bool ready) {
    gRuntimeReady = ready;
    gBotOutputDirty.store(true, std::memory_order_release);
    refreshBotOutputSchema();
}

void Hud::setRuntimeDiagnostics(const std::string &message) {
    {
        std::lock_guard<std::mutex> lock(gBotOutputMutex);
        gRuntimeDiagnostics = message;
        gLastBotOutputText.clear();
    }
    gBotOutputDirty.store(true, std::memory_order_release);
    refreshBotOutputSchema();
}

void Hud::notifyBotOutputChanged() {
    gBotOutputDirty.store(true, std::memory_order_release);
}

bool Hud::enable(const std::string &modId, const std::string &fontPath) {
    gRuntimeReady = false;
    gModId = modId;
    {
        std::lock_guard<std::mutex> lock(gBotOutputMutex);
        gSchemaTemplate.clear();
        gLastBotOutputText.clear();
        gRuntimeDiagnostics = "Runtime: registering modules; native hook scan has not started";
    }
    gBotOutputDirty.store(true, std::memory_order_release);

    // Clean up independently registered modules from older LeviBatone builds.
    // The current UI keeps these as categories inside the single parent module.
    unregisterLegacySettingsModules();
    const auto fontData = readFileBytes(fontPath);
    if (!fontData.empty()) pl::modmenu::registerFont(kFontId, fontData);

    auto botModule = pl::modmenu::ModuleBuilder(kModuleId, "LeviBatone");
    botModule.modId(modId)
        .description("LeviBatone bot controls. Customize Visual, HUD, Pathfind, Parkour, and Schematics are subcategories inside this single module.")
        .defaultEnabled(true)
        .onToggle(onToggle)
        .onConfigChanged(onConfigChanged)
        .config(kShowKey, "Show HUD", pl::modmenu::ConfigType::Toggle, "true")
        .config(kCommandKey, "Command", pl::modmenu::ConfigType::Text,
                Settings::get().getString(kCommandKey, ""))
        .config(kStartCommandKey, "START", pl::modmenu::ConfigType::Button, "true");

    const Settings &settings = Settings::get();
    gSchemaBackingModule = &botModule;
    gPendingCommand = settings.getString(kCommandKey, gPendingCommand);
    pl::modmenu::ConfigSchemaBuilder schema;
    schema.defaultCategory("bot")
        .category("bot", "Bot", "Command input and bot control.")
        .category("visual", "Customize Visual", "Colors, debug overlay, and text appearance.")
        .category("hud", "HUD", "Status layout, output, and floating Start / Stop button.")
        .category("pathfind", "Pathfind", "Movement permissions, scanning, follow, and path search budgets.")
        .category("parkour", "Parkour", "Jump distance and diagonal movement options.")
        .category("schematic", "Schematics", "Load, preview status, pause, resume, and configure structure builds.");

    addSchemaNode(schema, settings, "bot", kCommandKey, "Command",
                   pl::modmenu::ConfigControlTypeV2::Text, "", {}, {}, {},
                   "Type a command here, then press the START button directly below.");
    pl::modmenu::ConfigNodeV2 startNode;
    startNode.id = kStartCommandKey;
    startNode.key = kStartCommandKey;
    startNode.category = "bot";
    startNode.title = "START";
    startNode.description = "Run the staged command above.";
    startNode.type = pl::modmenu::ConfigControlTypeV2::Button;
    startNode.actionValue = "true";
    schema.node(std::move(startNode));
    addInfo(schema, "bot", "botOutput", "Bot Output / Debug",
             kBotOutputPlaceholder);
    addInfo(schema, "bot", "botRuntimeInfo", "Runtime requirements",
             "START requires verified native tick, player, block lookup, and camera-turn hooks. If START reports hooks are not ready, this Minecraft build needs verified signatures. After joining a world, manually break or place one block once so LeviBatone can capture the GameMode instance used by mining and building.");

    addToggle(schema, settings, "visual", "moduleVisualEnabled", "Enable Customize Visual", false,
              "Turn this submodule ON to apply custom colors, scaling, and debug overlay settings.");
    addSliderFloat(schema, settings, "visual", "hudScale", "HUD text scale", "1.0", "0.6", "2.5", "0.1");
    addSliderFloat(schema, settings, "visual", "debugScale", "Debug text scale", "1.0", "0.6", "2.5", "0.1");
    addToggle(schema, settings, "visual", "debugEnabled", "Enable debug overlay", false);
    addToggle(schema, settings, "visual", "debugShowPosition", "Show player position", true);
    addToggle(schema, settings, "visual", "debugShowRotation", "Show player rotation", true);
    addToggle(schema, settings, "visual", "debugShowStateVector", "Show state vector", true);
    addToggle(schema, settings, "visual", "debugShowActorFlags", "Show actor flags", true);
    addToggle(schema, settings, "visual", "debugShowTurnProbe", "Show turn-delta probe", true);
    addColor(schema, settings, "visual", "hudAccentColor", "HUD accent color", "#55FF55");
    addColor(schema, settings, "visual", "hudTextColor", "HUD text color", "#FFFFFF");
    addColor(schema, settings, "visual", "hudInfoColor", "HUD information color", "#AAAAAA");
    addColor(schema, settings, "visual", "hudOutputColor", "Command output color", "#FFFF00");
    addColor(schema, settings, "visual", "debugTextColor", "Debug text color", "#FFFFFF");

    addToggle(schema, settings, "hud", "moduleHudEnabled", "Enable HUD submodule", false,
              "Turn this ON to show the HUD and the draggable START / STOP overlay button.");
    addToggle(schema, settings, "hud", "hudVisible", "Show HUD", true,
              "Hide or show only the status overlay. This does not disable LeviBatone or its command buttons.");
    addSliderInt(schema, settings, "hud", "hudX", "HUD X position", 12, 0, 4096);
    addSliderInt(schema, settings, "hud", "hudY", "HUD Y position", 12, 0, 4096);
    addSliderInt(schema, settings, "hud", "hudWidth", "HUD width", 300, 120, 1200, 4);
    addSliderInt(schema, settings, "hud", "hudHeight", "HUD height", 80, 40, 500, 4);
    addToggle(schema, settings, "hud", "hudShowCommandOutput", "Show command output", true);
    addToggle(schema, settings, "hud", "showStopButton", "Show STOP HUD button", true,
              "Show or hide the draggable STOP button in the HUD Editor.");
    addSliderFloat(schema, settings, "hud", "stopButtonWidth", "STOP button width", "1.4", "0.6", "4.0", "0.1");
    addSliderFloat(schema, settings, "hud", "stopButtonHeight", "STOP button height", "1.0", "0.6", "2.0", "0.1");
    addToggle(schema, settings, "hud", "showPauseResumeButton", "Show PAUSE / RESUME HUD button", true,
              "Show or hide the draggable PAUSE / RESUME button in the HUD Editor.");
    addSliderFloat(schema, settings, "hud", "pauseButtonWidth", "PAUSE / RESUME button width", "2.4", "0.6", "4.0", "0.1");
    addSliderFloat(schema, settings, "hud", "pauseButtonHeight", "PAUSE / RESUME button height", "1.0", "0.6", "2.0", "0.1");
    addInfo(schema, "hud", "hudActionButtonPositionInfo", "Button position",
             "Open LeviLauncher HUD Editor and drag STOP and PAUSE / RESUME just like the debug overlay. If you change either Show toggle during a game session, toggle the main LeviBatone module OFF then ON once so LeviLauncher refreshes its floating buttons.");
    addSliderInt(schema, settings, "hud", "debugX", "Debug X position", 12, 0, 4096);
    addSliderInt(schema, settings, "hud", "debugY", "Debug Y position", 220, 0, 4096);
    addSliderInt(schema, settings, "hud", "debugWidth", "Debug width", 360, 120, 1200, 4);
    addSliderInt(schema, settings, "hud", "debugHeight", "Debug height", 220, 40, 700, 4);

    addToggle(schema, settings, "pathfind", "modulePathfindEnabled", "Enable Pathfind submodule", false,
              "Turn this ON before using goto, mine, getto, farm, follow, or explore.");
    addToggle(schema, settings, "pathfind", "allowBreak", "Allow breaking blocks", true);
    addToggle(schema, settings, "pathfind", "allowPlace", "Allow placing blocks", true);
    addToggle(schema, settings, "pathfind", "allowSprint", "Allow sprint", true);
    addToggle(schema, settings, "pathfind", "allowDownward", "Allow mining downward", true);
    addSliderInt(schema, settings, "pathfind", "maxFallHeightNoWater", "Maximum safe fall height", 3, 0, 8);
    addSliderFloat(schema, settings, "pathfind", "costHeuristic", "Path heuristic", "3.563", "1.0", "8.0", "0.01");
    addSliderFloat(schema, settings, "pathfind", "blockPlacementPenalty", "Block placement penalty", "20", "0", "100", "1");
    addSliderFloat(schema, settings, "pathfind", "blockBreakAdditionalPenalty", "Block break penalty", "2", "0", "20", "0.5");
    addSliderFloat(schema, settings, "pathfind", "jumpPenalty", "Jump penalty", "2", "0", "20", "0.5");
    addSliderFloat(schema, settings, "pathfind", "walkOnWaterOnePenalty", "Walking on water penalty", "3", "0", "20", "0.5");
    addSliderInt(schema, settings, "pathfind", "mineGoalUpdateInterval", "Mining scan update interval", 5, 1, 40);
    addSliderInt(schema, settings, "pathfind", "movementTimeoutTicks", "Movement timeout ticks", 100, 20, 500, 5);
    addSliderInt(schema, settings, "pathfind", "maxNodes", "Maximum pathfinding nodes", 15000, 1000, 50000, 500);
    addSliderInt(schema, settings, "pathfind", "primaryTimeoutMs", "Primary search timeout (ms)", 300, 50, 2000, 25);
    addSliderInt(schema, settings, "pathfind", "failureTimeoutMs", "Failure search timeout (ms)", 1500, 100, 5000, 50);
    addSliderInt(schema, settings, "pathfind", "mineScanRadius", "Mining scan radius", 24, 4, 64);
    addSliderInt(schema, settings, "pathfind", "followRadius", "Follow distance", 3, 0, 16);
    addSliderInt(schema, settings, "pathfind", "followRange", "Follow search range", 30, 8, 128);
    addSliderInt(schema, settings, "pathfind", "followUpdateInterval", "Follow update interval", 10, 1, 100);
    addToggle(schema, settings, "pathfind", "exploreForBlocks", "Explore when target is not found", true);
    addToggle(schema, settings, "pathfind", "farmReplant", "Replant crops after harvesting", true);

    addToggle(schema, settings, "parkour", "moduleParkourEnabled", "Enable Parkour submodule", false,
              "Turn this ON to allow parkour movement. The Enable parkour setting below controls whether jumps are used.");
    addToggle(schema, settings, "parkour", "allowParkour", "Enable parkour", false);
    addSliderInt(schema, settings, "parkour", "parkourMaxJumpBlocks", "Maximum parkour jump distance", 4, 2, 4);
    addToggle(schema, settings, "parkour", "allowDiagonalAscend", "Allow diagonal ascending", false);
    addToggle(schema, settings, "parkour", "allowDiagonalDescend", "Allow diagonal descending", false);

    addToggle(schema, settings, "schematic", "moduleSchematicEnabled", "Enable Schematics submodule", false,
              "Turn this ON before using build commands.");
    addInfo(schema, "schematic", "schematicFileInfo", "Schematic files",
             "Put .litematic or .mcstructure files in the LeviBatone mod data folder. Use build list to list files.");
    addInfo(schema, "schematic", "schematicCommandsInfo", "Build commands",
             "build <file> starts a build; build status shows progress; build pause/resume pauses or continues; build skip skips the current cell.");
    addToggle(schema, settings, "schematic", "schematicSkipAir", "Skip air cells", false,
              "When enabled, air cells in the schematic are ignored instead of clearing existing blocks.");
    addSliderInt(schema, settings, "schematic", "schematicMaxBlocks", "Maximum schematic cells", 100000, 1000, 200000, 1000);
    addSliderInt(schema, settings, "schematic", "schematicPlaceCooldownTicks", "Placement cooldown (ticks)", 4, 1, 20);

    gSchemaBackingModule = nullptr;
    if (!botModule.registerModule()) return false;

    {
        std::lock_guard<std::mutex> lock(gBotOutputMutex);
        gSchemaTemplate = schema.toJson();
        gLastBotOutputText.clear();
    }
    std::string initialSchema = schema.toJson();
    const std::string initialOutput = makeBotOutputDescription();
    const std::string outputPlaceholder(kBotOutputPlaceholder);
    const auto outputPosition = initialSchema.find(outputPlaceholder);
    if (outputPosition != std::string::npos) {
        initialSchema.replace(outputPosition, outputPlaceholder.size(), jsonEscape(initialOutput));
    }
    const bool schemaRegistered = pl::modmenu::setConfigSchemaJson(kModuleId, initialSchema);
    if (schemaRegistered) {
        std::lock_guard<std::mutex> lock(gBotOutputMutex);
        gLastBotOutputText = initialOutput;
    }
    if (!schemaRegistered) {
        // Keep the original Bot V1 controls even when V2 categories are rejected.
        Bot::get().log("V2 schema unavailable; original Bot controls remain active");
    } else {
        Bot::get().log("Bot categories registered");
    }

    // All feature switches live inside the single LeviBatone module as V2
    // subcategories. Do not register separate top-level duplicate modules.

    submitEditorElements();
    return registerHudActionButtons(modId);
}
void Hud::disable() {
    gRuntimeReady = false;
    {
        std::lock_guard<std::mutex> lock(gBotOutputMutex);
        gSchemaTemplate.clear();
        gLastBotOutputText.clear();
    }
    gBotOutputDirty.store(true, std::memory_order_release);
    gModId.clear();
    pl::modmenu::unregisterButton(kHudStopButtonId);
    pl::modmenu::unregisterButton(kHudPauseButtonId);
    unregisterLegacySettingsModules();
    pl::modmenu::unregisterModule(kModuleId);
    pl::modmenu::clearConfigSchema(kModuleId);
}


void Hud::tick(sdk::Player *player) {
    if (!player) return;

    Bot &bot = Bot::get();
    const auto *goal = bot.goal();
    const auto snap = bot.executorSnapshot();
    const Settings &settings = Settings::get();
    const auto surface = pl::modmenu::getHudSurfaceSize();

    std::vector<pl::modmenu::DrawCommand> commands;
    commands.reserve(40);

    // Status and debug overlays now belong to the same Bot module and are
    // submitted together, so each overlay keeps its own visible commands.
    appendDebugDrawCommands(player, commands);

    if (gShow && settings.getBool("moduleHudEnabled", false) &&
        settings.getBool("hudVisible", true)) {
        const float scale = settings.getBool("moduleVisualEnabled", false)
                                 ? static_cast<float>(std::clamp(settings.getDouble("hudScale", 1.0), 0.6, 2.5))
                                 : 1.0f;
        const float x = clampHudX(static_cast<float>(settings.getInt("hudX", 12)), surface);
        const float y = clampHudY(static_cast<float>(settings.getInt("hudY", 12)), surface);
        const float step = 14.0f * scale;

        std::string status = std::string("LeviBatone ") + std::string(Version);
        status += " - " + bot.modeLabel();
        if (bot.mode() != Bot::Mode::Idle && !bot.executorHasPath() && goal) {
            status += " (finding path)";
        }

        std::string pathLine = "path " + std::to_string(snap.edgeIndex) + "/" +
                               std::to_string(snap.edgeCount);
        if (snap.breaking) pathLine += " | breaking";
        if (snap.placing) pathLine += " | placing";
        if (bot.mode() == Bot::Mode::Mine) {
            pathLine += " | mined " + std::to_string(bot.minedCount());
            if (bot.mineRemaining() > 0) pathLine += "/" + std::to_string(bot.mineRemaining());
        }

        commands.push_back(textLine(x, y, status,
                                    settingColor(settings, "hudAccentColor", 0xFF55FF55u),
                                    10.0f * scale));
        commands.push_back(textLine(x, y + step, pathLine,
                                    settingColor(settings, "hudTextColor", 0xFFFFFFFFu),
                                    10.0f * scale));
        commands.push_back(textLine(
            x, y + step * 2.0f,
            std::string("break:") + (settings.getBool("allowBreak") ? "on" : "off") +
                " place:" + (settings.getBool("allowPlace") ? "on" : "off") +
                " sprint:" + (settings.getBool("allowSprint") ? "on" : "off") +
                " parkour:" + (settings.getBool("allowParkour") ? "on" : "off"),
            settingColor(settings, "hudInfoColor", 0xFFAAAAAAu),
            10.0f * scale));

        if (settings.getBool("hudShowCommandOutput", true)) {
            const float outputX = surface.width > 0.0f
                                      ? clampHudX(surface.width - 210.0f, surface)
                                      : 230.0f;
            float outputY = 12.0f;
            commands.push_back(textLine(outputX, outputY, "LeviBatone output",
                                        settingColor(settings, "hudAccentColor", 0xFF55FF55u),
                                        10.0f * scale));
            outputY += step;
            int shown = 0;
            for (const auto &message : bot.messages()) {
                if (shown >= 5) break;
                commands.push_back(textLine(outputX, outputY, message.text,
                                            settingColor(settings, "hudOutputColor", 0xFFFFFF00u),
                                            10.0f * scale));
                outputY += step;
                ++shown;
            }
        }
    }

    if (gBotOutputDirty.exchange(false, std::memory_order_acq_rel)) {
        refreshBotOutputSchema();
    }

    pl::modmenu::submitDrawCommands(kModuleId, commands);
}
}
