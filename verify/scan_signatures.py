#!/usr/bin/env python3
"""Count checked-in native signature pattern matches in a local ELF library.

Run from the repository root:
    python verify/scan_signatures.py /path/to/libminecraftpe.so
The game library is read in-place and is never uploaded or copied.
"""
from __future__ import annotations

import argparse
import mmap
import re
import sys
from pathlib import Path

DEFAULT_SYMBOLS = ("ClientInstanceUpdate", "BlockSourceGetBlock")
DEFINITION_RE = re.compile(
    r'SignatureDefinition\s*\{\s*SignatureId::([A-Za-z_][A-Za-z0-9_]*)'
    r'\s*,\s*"([^"]+)"'
)


def load_patterns(source: Path, symbols: tuple[str, ...]) -> dict[str, str]:
    text = source.read_text(encoding="utf-8")
    found = {name: pattern for name, pattern in DEFINITION_RE.findall(text)}
    missing = [name for name in symbols if name not in found]
    if missing:
        raise ValueError(f"signature definition(s) not found in {source}: {', '.join(missing)}")
    return {name: found[name] for name in symbols}


def compile_pattern(pattern: str) -> re.Pattern[bytes]:
    pieces: list[bytes] = []
    tokens = pattern.split()
    if not tokens:
        raise ValueError("empty signature pattern")
    for token in tokens:
        if token == "?":
            pieces.append(b"[\\s\\S]")
        elif re.fullmatch(r"[0-9A-Fa-f]{2}", token):
            pieces.append(re.escape(bytes((int(token, 16),))))
        else:
            raise ValueError(f"invalid pattern token: {token!r}")
    # Lookahead also counts overlapping occurrences, avoiding false uniqueness.
    return re.compile(b"(?=(" + b"".join(pieces) + b"))")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path, help="local libminecraftpe.so file")
    parser.add_argument(
        "--source",
        type=Path,
        default=Path("src/core/Signatures.cpp"),
        help="path to the checked-in Signatures.cpp",
    )
    parser.add_argument(
        "--symbols",
        nargs="+",
        default=list(DEFAULT_SYMBOLS),
        help="signature IDs to scan (default: the two 1.26.66.1 candidates)",
    )
    args = parser.parse_args()

    if not args.library.is_file():
        print(f"ERROR: library file not found: {args.library}", file=sys.stderr)
        return 2
    if not args.source.is_file():
        print(f"ERROR: signature source file not found: {args.source}", file=sys.stderr)
        return 2

    try:
        patterns = load_patterns(args.source, tuple(args.symbols))
        size = args.library.stat().st_size
        if size == 0:
            print("ERROR: library file is empty", file=sys.stderr)
            return 2

        print(f"Library: {args.library} ({size:,} bytes)")
        all_unique = True
        with args.library.open("rb") as handle:
            with mmap.mmap(handle.fileno(), 0, access=mmap.ACCESS_READ) as data:
                for symbol, source_pattern in patterns.items():
                    matcher = compile_pattern(source_pattern)
                    offsets: list[int] = []
                    count = 0
                    for match in matcher.finditer(data):
                        count += 1
                        if len(offsets) < 10:
                            offsets.append(match.start())

                    if count == 1:
                        state = "UNIQUE BYTE MATCH (function identity still unverified)"
                    elif count == 0:
                        state = "NO MATCH"
                        all_unique = False
                    else:
                        state = "AMBIGUOUS"
                        all_unique = False

                    formatted = ", ".join(f"0x{offset:X}" for offset in offsets) or "(none)"
                    suffix = " ..." if count > len(offsets) else ""
                    print(f"{symbol}: matches={count}; offsets={formatted}{suffix}")
                    print(f"  result: {state}")

        if all_unique:
            print("Both patterns have exactly one byte match. This is not runtime certification.")
            return 0
        print("At least one pattern is absent or ambiguous. Keep native runtime hooks blocked.")
        return 1
    except (OSError, UnicodeError, ValueError, re.error) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
