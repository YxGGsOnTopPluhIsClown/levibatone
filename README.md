# LeviBatone

A Baritone-style pathfinding bot for **Minecraft: Bedrock Edition**, packaged as a native mod for **LeviLauncher** (and its forks). It is a ground-up C++ port of Baritone's core pathing ideas onto the Bedrock client — not a line-by-line translation — built on the verified 1.26.60 arm64 SDK layer from [BedrockTools](https://github.com/QYCottage/BedrockTools).

## Features

- **goto** — A\* pathing to a position (`goto <x> [y] <z>`), with best-so-far partial paths when the destination is out of the search budget
- **mine** — find blocks by name in a radius, path to them and break them (`mine <block> [count]`), with unreachable-target blacklisting; scanning runs on a worker thread
- **getto** — path to the nearest block of a type without breaking it (`getto <block>`)
- **follow** — follow the nearest player (`follow`) or a player by name (`follow <name>`, matched against the player list name, color codes stripped)
- **build** — place and clear cells from a Bedrock `.mcstructure` or a Java `.litematic` (name-matched, block states ignored): put the file in the mod `data/` folder, stand where the structure origin should be, `!build <file>`. Holds your selected item for placement; breaks wrong blocks itself; bottom-up order
- **Movements** — walk, diagonal (corner-cut safe), ascend, fall, mine-down, pillar, bridge, ladder, swim, and configurable 2-4 block parkour. Parkour rejects unknown or dangerous gap floors and starts jumps before the edge.
- **Block interaction** — breaks and places blocks through the game's own GameMode functions, honoring `allowBreak` / `allowPlace`
- **Costs** — Baritone's exact ActionCosts model (walk 20/4.317, jump = fall(1.25) − fall(0.25), fall simulation, placement/break/jump penalties) and the 3.563 cost heuristic
- **One LeviBatone module, nested submodules only** — **Customize Visual**, **HUD**, **Pathfind**, **Parkour**, and **Schematics** are categories inside the single **LeviBatone** module. Each category has its own Enable toggle; no duplicate top-level entries are registered. The Command field stages text and the **START** button directly below runs it. The optional HUD Editor **STOP** and **PAUSE / RESUME** buttons can be enabled independently in the HUD category.
- **Settings** — Baritone-named settings (`set allowBreak false`, `set maxNodes 20000`, ...)

## Install

1. Build or download `LeviBatone.levipack` (see below).
2. In LeviLauncher: **Mods → Add Mod**, import the `.levipack`.
3. Launch the game and enable the single **LeviBatone** entry in LeviLauncher’s **Modules** list.
4. Open LeviBatone settings and turn ON the submodules you need inside their categories: **HUD**, **Pathfind**, **Parkour**, **Schematics**, and **Customize Visual**.
5. To move **STOP** and **PAUSE / RESUME**, open LeviLauncher’s **HUD Editor** and drag each floating button.
6. Enable **Show STOP HUD button** and/or **Show PAUSE / RESUME HUD button** inside LeviBatone → HUD. After changing either visibility toggle during a game session, toggle the parent LeviBatone module OFF then ON once so LeviLauncher refreshes its floating buttons.
7. After joining a world, manually break or place one block once — LeviBatone learns the GameMode instance from that interaction, which unlocks bot block breaking/placing.
8. In the LeviBatone module, type a command into the *Command* field and press **START** directly below. Use **STOP** and **PAUSE / RESUME** as separate floating HUD buttons when enabled.

## Commands

| Command | Effect |
|---|---|
| `goto <x> [y] <z>` | Path to a position (y optional → GoalXZ) |
| `mine <block> [count]` | Find and mine blocks by name (`iron_ore` also matches `deepslate_iron_ore`) |
| `getto <block>` | Walk to the nearest block of a type without mining it |
| `follow` | Follow the nearest player (keep `followRadius` distance) |
| `follow <name>` | Follow the player whose name contains `<name>` |
| `farm` | Harvest crops in range and replant (needs the seed held for replanting) |
| `explore` | Walk in widening directions across unexplored terrain |
| `build <name.mcstructure>` | Build a Bedrock structure from the mod `data/` folder at your position |
| `build <name.litematic>` | Build a Java Litematica schematic (gzip NBT, palette auto-mapped to Bedrock names) |
| `stop` / `cancel` | Cancel the bot |
| `status` | Current mode, goal, path progress |\n| `build list` | List `.litematic` and `.mcstructure` files in the mod data folder |\n| `build status` | Show schematic progress and placed/broken/skipped cells |\n| `build pause` / `build resume` | Pause or continue the active schematic build |\n| `build skip` | Skip the current schematic cell |
| `set <key> <value>` | Change a setting |
| `settings` | List all settings |

## Settings (defaults = Baritone)

`allowBreak=true`, `allowPlace=true`, `allowSprint=true`, `allowDownward=true`, `maxFallHeightNoWater=3`, `costHeuristic=3.563`, `blockPlacementPenalty=20`, `blockBreakAdditionalPenalty=2`, `jumpPenalty=2`, `walkOnWaterOnePenalty=3`, `mineGoalUpdateInterval=5`, `movementTimeoutTicks=100`, `maxNodes=15000`, `primaryTimeoutMs=300`, `failureTimeoutMs=1500`, `mineScanRadius=24`, `followRadius=3`, `followRange=30`, `followUpdateInterval=10`, `exploreForBlocks=true`, `farmReplant=true`, `allowParkour=false`, `parkourMaxJumpBlocks=4`, `schematicSkipAir=false`, `schematicMaxBlocks=100000`, `schematicPlaceCooldownTicks=4`, `hudX=12`, `hudY=12`, `hudWidth=300`, `hudHeight=80`, `hudScale=1.0`, `debugX=12`, `debugY=220`, `debugWidth=360`, `debugHeight=220`, `debugScale=1.0`, `stopButtonWidth=1.4`, `stopButtonHeight=1.0`, `allowDiagonalAscend=false`, `allowDiagonalDescend=false`

## Build

### GitHub Actions (recommended)

Build the Android arm64 package with the repository's GitHub Actions workflow. It uses the pinned Android NDK r28c toolchain and uploads the `.levipack` artifact when the build succeeds.

1. Open the [Build workflow](https://github.com/YxGGsOnTopPluhIsClown/levibatone/actions/workflows/build.yml).
2. Select branch `ai/levibatone-1.26.66-upgrade` when running it manually.
3. Wait for the workflow to complete successfully, then download the artifact from that run.

### Local / desktop

`xmake f -y -p android -a arm64-v8a -m release --ndk=<ndk> && xmake -y` (the checked-in GitHub Actions workflow is the reference Android build configuration).

## Compatibility

The package manifest now lists **1.26.60.x** and **1.26.66.x** so LeviLauncher can offer the mod on those builds. The native signature/offset layer was verified against **1.26.60.4 arm64** only. **1.26.66.1 is a compatibility candidate, not yet runtime-certified**: its executable was rebuilt, and native signatures can change even when world data does not. Bot execution fails closed if required signatures or hooks are missing, while the LeviBatone module entries remain visible so their settings can still be inspected. The START button reports when the bot runtime is unavailable. The `status` command remains available for diagnostics and reports the camera-turn and block-interaction hook states. Run `verify/scan_fast.py` against the extracted 1.26.66.1 `libminecraftpe.so`, then confirm movement, HUD, and schematic-build flows in a test world before treating that client as verified.

## HUD controls and build helpers\n\nOpen the **LeviBatone** module for command input. In LeviLauncher’s **Modules** list, enable **Customize Visual**, **HUD**, **Pathfind**, **Parkour**, and **Schematics** separately. The V2 categories remain available inside the LeviBatone settings page on launchers that support them. Use the LeviLauncher HUD Editor to position the status and debug overlays. The STOP and PAUSE / RESUME buttons are separate draggable floating controls. Customize Visual includes color pickers, text scaling, and debug overlay controls; HUD includes position, dimensions, command output, and Start / Stop button visibility and size. The current Preloader button API exposes button sizing but not independent per-button X/Y coordinates; use launcher floating-button placement controls for its position when available. Command responses are shown at the top-right of the screen. Schematic commands include `build list`, `build status`, `build pause`, `build resume`, and `build skip`.\n\n## Not ported (yet)

Baritone has far more than the core; the remaining pieces are intentionally out of scope: elytra flight (needs verified flight/pitch control — a wrong guess kills the player repeatedly), autotool (needs a verified hotbar selected-slot offset — guessing corrupts inventory), world-space path rendering (needs verified ViewProj matrix sources), and chunk caching (not applicable: a client-side bot can only path inside loaded chunks). The builder places the currently held item, not a per-cell palette — swap items manually for multi-material builds. Crops are harvested at any growth stage (block growth states are not read). `mine` auto-explores toward unexplored ground when no target is in range (`exploreForBlocks`, up to 12 attempts). Settings persist to `config/settings.txt`.

## Credits

- [Baritone](https://github.com/cabaletta/baritone) (LGPL-3.0) — the original pathfinding bot; cost model and behavior model are ported from it
- [BedrockTools](https://github.com/QYCottage/BedrockTools) (MIT) — the verified 1.26.60 arm64 signature/offset SDK layer this mod builds on
- [LiteLDev/preloader-android](https://github.com/LiteLDev/preloader-android) — the LeviLauncher native mod runtime

## License

LGPL-3.0 (see LICENSE) — matching Baritone, from which the pathing model is derived. See NOTICE for attribution details.
