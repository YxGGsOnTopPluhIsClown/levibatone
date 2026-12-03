#!/usr/bin/env python3
"""Synthetic-source test for patch anchors, transactional apply, and idempotence."""
from __future__ import annotations
import ast
from pathlib import Path
import tempfile
import importlib.util

ROOT = Path(__file__).resolve().parents[1]
PATCHER = ROOT / "tools/apply_upgrade.py"


def as_string(node: ast.AST) -> str | None:
    if isinstance(node, ast.Constant) and isinstance(node.value, str):
        return node.value
    if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add):
        left, right = as_string(node.left), as_string(node.right)
        if left is not None and right is not None:
            return left + right
    return None


def main() -> int:
    tree = ast.parse(PATCHER.read_text(encoding="utf-8"))
    function_to_path = {
        "patch_settings_hpp": "src/bot/Settings.hpp",
        "patch_settings_cpp": "src/bot/Settings.cpp",
        "patch_pathfinder": "src/bot/Pathfinder.cpp",
        "patch_executor_hpp": "src/bot/Executor.hpp",
        "patch_executor_cpp": "src/bot/Executor.cpp",
        "patch_bot_hpp": "src/bot/Bot.hpp",
        "patch_bot_cpp": "src/bot/Bot.cpp",
        "patch_hud_cpp": "src/bot/Hud.cpp",
    }
    anchors: dict[str, list[tuple[int, str]]] = {p: [] for p in function_to_path.values()}
    for node in tree.body:
        if not isinstance(node, ast.FunctionDef) or node.name not in function_to_path:
            continue
        for child in ast.walk(node):
            if (isinstance(child, ast.Call) and isinstance(child.func, ast.Name)
                    and child.func.id == "replace_once"):
                value = as_string(child.args[1])
                if value is not None:
                    anchors[function_to_path[node.name]].append((child.lineno, value))
    for rel in anchors:
        anchors[rel].sort(key=lambda pair: pair[0])

    # patch_settings_cpp intentionally stores this longer source anchor in a
    # local variable to keep the validation replacement readable.
    anchors["src/bot/Settings.cpp"].append((10_000, '''    const bool isBool = value == "true" || value == "false";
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
'''))
    for rel in anchors:
        anchors[rel].sort(key=lambda pair: pair[0])

    spec = importlib.util.spec_from_file_location("lbplus_patcher", PATCHER)
    mod = importlib.util.module_from_spec(spec)
    assert spec and spec.loader
    spec.loader.exec_module(mod)

    with tempfile.TemporaryDirectory(prefix="lbplus-patcher-test-") as temp:
        repo = Path(temp)
        for rel, pieces in anchors.items():
            path = repo / rel
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("\n/* synthetic anchor separator */\n".join(x[1] for x in pieces), encoding="utf-8")
        version = repo / "include/levibatone/Version.hpp"
        version.parent.mkdir(parents=True, exist_ok=True)
        version.write_text(
            'inline constexpr std::string_view Description = "Baritone-style pathfinding bot for Minecraft Bedrock: goto, mine, A* pathing with walk/diagonal/ascend/descend/pillar movements, block breaking and placing.";\n'
            'inline constexpr std::string_view Version = "1.6.0";\n', encoding="utf-8")
        (repo / "levimod.json").write_text(
            '{"version": "1.6.0", "description": "A* pathing with walk/diagonal/ascend/descend/pillar/bridge/ladder/swim/parkour movements, block breaking and placing."}',
            encoding="utf-8")
        mod.apply(repo)
        snapshot = {p: (repo / p).read_text(encoding="utf-8") for p in list(anchors) + ["include/levibatone/Version.hpp", "levimod.json"]}
        checks = [
            ("src/bot/Settings.cpp", "buildMaxCells"),
            ("src/bot/Settings.cpp", "mineScanBudget"),
            ("src/bot/Pathfinder.cpp", "parkourMaxLength"),
            ("src/bot/Executor.cpp", "Executor::previewNodes"),
            ("src/bot/Bot.cpp", "minefilter"),
            ("src/bot/Bot.cpp", "applyBuildOptions"),
            ("src/bot/Hud.cpp", "submitHudEditorElements"),
            ("src/bot/Hud.cpp", "PATH PREVIEW"),
            ("include/levibatone/Version.hpp", "1.7.0-plus"),
        ]
        for rel, token in checks:
            if token not in snapshot[rel]:
                raise RuntimeError(f"expected upgrade feature {token!r} in {rel}")
        mod.apply(repo)
        for rel, content in snapshot.items():
            if (repo / rel).read_text(encoding="utf-8") != content:
                raise RuntimeError(f"patcher is not idempotent: {rel}")
    print("patcher self-test passed (all source anchors + idempotence)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
