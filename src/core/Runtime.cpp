#include "Runtime.hpp"

#include <string>
#include <utility>

#include <pl/Mod.hpp>

#include "../bot/Bot.hpp"
#include "../bot/Hud.hpp"
#include "../bot/Settings.hpp"
#include "GameActions.hpp"
#include "GameHooks.hpp"
#include "levibatone/sdk/Functions.hpp"
#include "levibatone/Version.hpp"
#include "levibatone/sdk/Signatures.hpp"
#include "levibatone/sdk/world/BlockSource.hpp"

namespace levibatone::core {

namespace {

ll::mod::NativeMod *self = nullptr;

std::string missingSignatures() {
    std::string missing;
    static const std::pair<memory::SignatureId, const char *> kRequired[] = {
        {memory::SignatureId::NormalTick, "NormalTick"},
        {memory::SignatureId::ClientInstanceUpdate, "ClientInstanceUpdate"},
        {memory::SignatureId::ClientInstanceGetLocalPlayer, "ClientInstanceGetLocalPlayer"},
        {memory::SignatureId::BlockSourceGetBlock, "BlockSourceGetBlock"},
        {memory::SignatureId::LocalPlayerApplyTurnDelta, "LocalPlayerApplyTurnDelta"},
    };
    for (const auto &[id, name] : kRequired) {
        if (memory::resolve(id) != 0) continue;
        if (!missing.empty()) missing += ", ";
        missing += name;
    }
    return missing;
}

} // namespace

bool load() {
    self = ll::mod::NativeMod::current();
    if (self) {
        std::error_code ec;
        std::filesystem::create_directories(self->getConfigDir(), ec);
        bot::Settings::get().loadStore(self->getConfigDir() / "settings.txt");
        bot::Bot::get().setBuildDir(self->getDataDir());
        self->getLogger().info("LeviBatone {} loaded", std::string(Version));
    }
    return true;
}

bool enable() {
    // Register the original-style LeviLauncher modules first. Menu registration
    // does not require native Bedrock signatures and must not be hidden behind
    // the bot's runtime compatibility gate.
    bot::Hud::setRuntimeReady(false);
    bot::Hud::setRuntimeDiagnostics("Runtime: scanning native signatures in libminecraftpe.so...");
    if (self) {
        const std::string fontPath = (self->getResourceDir() / "minecraft.ttf").string();
        if (!bot::Hud::enable(self->getId(), fontPath)) {
            self->getLogger().warn("some LeviBatone Mod Menu entries could not be registered");
        }
    }

    // Hud::enable() initializes its own output state, so publish the scan
    // message after menu registration rather than before it.
    bot::Hud::setRuntimeDiagnostics("Runtime: scanning native signatures in libminecraftpe.so...");

    // The menu stays available even if this Minecraft build is not supported.
    // In that case the START button reports that runtime hooks are unavailable.
    if (!memory::resolveAll()) {
        bot::Hud::setRuntimeDiagnostics(
            "RUNTIME BLOCKED: no native signatures matched in libminecraftpe.so. Bot movement, pathfinding, mining, parkour, and building cannot start on this client until signatures are verified.");
        if (self) self->getLogger().error(
            "no supported Bedrock signatures resolved; LeviBatone menu remains available, bot features disabled");
        memory::clear();
        return true;
    }

    const std::string missing = missingSignatures();
    if (!missing.empty()) {
        bot::Hud::setRuntimeDiagnostics(
            "RUNTIME BLOCKED: required signatures missing: " + missing +
            ". Bot movement and all gameplay modules are disabled until these functions are verified for this Minecraft build.");
        if (self) self->getLogger().warn(
            "required native signatures are missing ({}); LeviBatone menu remains available, "
            "bot features disabled for this unverified client build", missing);
        memory::clear();
        return true;
    }

    // Wire SDK function pointers only after every required signature passed.
    sdk::blockSourceGetBlock =
        sdk::function<sdk::BlockSourceGetBlockFn>(memory::SignatureId::BlockSourceGetBlock);
    actions.applyTurnDelta =
        sdk::function<GameActions::TurnDeltaFn>(memory::SignatureId::LocalPlayerApplyTurnDelta);

    if (!installHooks()) {
        bot::Hud::setRuntimeDiagnostics(
            "RUNTIME BLOCKED: native signatures were found, but the player/client tick hooks could not be installed. Bot gameplay modules cannot run.");
        if (self) self->getLogger().error(
            "required player/client hooks could not be installed; LeviBatone menu remains available, bot disabled");
        uninstallHooks();
        sdk::blockSourceGetBlock = nullptr;
        actions.applyTurnDelta = nullptr;
        actions.startDestroy.store(nullptr, std::memory_order_release);
        actions.stopDestroy.store(nullptr, std::memory_order_release);
        actions.startBuild.store(nullptr, std::memory_order_release);
        actions.gameMode.store(nullptr, std::memory_order_release);
        memory::clear();
        return true;
    }

    bot::Hud::setRuntimeReady(true);
    const bool breakSignature =
        memory::resolve(memory::SignatureId::GameModeStartDestroyBlock) != 0 ||
        memory::resolve(memory::SignatureId::SurvivalModeStartDestroyBlock) != 0;
    const bool stopBreakSignature =
        memory::resolve(memory::SignatureId::GameModeStopDestroyBlock) != 0;
    const bool placeSignature =
        memory::resolve(memory::SignatureId::GameModeStartBuildBlock) != 0 ||
        memory::resolve(memory::SignatureId::SurvivalModeStartBuildBlock) != 0;
    std::string runtimeMessage =
        "RUNTIME READY: player tick, world block lookup, and camera-turn hooks installed.";
    runtimeMessage += breakSignature
        ? " Break hook signature found; manually break one block to capture GameMode."
        : " WARNING: break hook signature missing; mine/build break actions are unavailable.";
    runtimeMessage += stopBreakSignature
        ? " Stop-break hook found."
        : " WARNING: stop-break signature missing.";
    runtimeMessage += placeSignature
        ? " Place hook signature found; manually place one block to capture GameMode."
        : " WARNING: place hook signature missing; schematic placement is unavailable.";
    bot::Hud::setRuntimeDiagnostics(runtimeMessage);
    if (self) self->getLogger().info("LeviBatone enabled with bot runtime ready");
    return true;
}

bool disable() {
    bot::Hud::setRuntimeReady(false);
    bot::Settings::get().persist();
    bot::Bot::get().stop();
    bot::Bot::get().shutdownWorkers();
    bot::Bot::get().onWorldLeft();
    bot::Hud::disable();
    uninstallHooks();
    memory::clear();
    sdk::blockSourceGetBlock = nullptr;
    actions.applyTurnDelta = nullptr;
    actions.startDestroy.store(nullptr, std::memory_order_release);
    actions.stopDestroy.store(nullptr, std::memory_order_release);
    actions.startBuild.store(nullptr, std::memory_order_release);
    actions.gameMode.store(nullptr, std::memory_order_release);
    if (self) self->getLogger().info("LeviBatone disabled");
    return true;
}

bool unload() {
    bot::Bot::get().shutdownWorkers();
    self = nullptr;
    return true;
}

}
