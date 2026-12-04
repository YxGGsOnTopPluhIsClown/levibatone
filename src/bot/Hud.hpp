#pragma once

#include <string>

#include "levibatone/sdk/world/Actor.hpp"

namespace levibatone::bot {

// Mod Menu surface: status HUD overlay, the command text entry, and the
// floating STOP button. Registered during enable(), removed on disable().
class Hud {
public:
    static bool enable(const std::string &modId, const std::string &fontPath);
    // Keeps menu registration available while native game hooks are unavailable.
    static void setRuntimeReady(bool ready);
    // Live diagnostics are shown in the Bot category directly below START.
    static void setRuntimeDiagnostics(const std::string &message);
    static void notifyBotOutputChanged();
    static void disable();
    // Called once per tick from the player tick hook; refreshes both overlays.
    static void tick(sdk::Player *player);
};

}
