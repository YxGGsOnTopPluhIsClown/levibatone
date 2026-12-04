# Minecraft Bedrock 1.26.66.1 ARM64 signature notes

Status: **candidate only; not runtime-certified**.

This note records the two full candidate patterns currently present in `src/core/Signatures.cpp`. It is checked into the repository so the patterns and their validation status persist across rebuilds.

## Full candidate patterns

### `ClientInstanceUpdate`

```text
? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? 91 ? ? ? D1 59 D0 3B D5 ? ? ? 52 F5 03 02 2A
```

Previous pattern prefix began with `? ? ? FC ? ? ? A9`; the candidate changes that first concrete byte from `FC` to `A9`.

### `BlockSourceGetBlock`

```text
? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? A9 ? ? ? 91 56 D0 3B D5 ? ? ? F9 ? ? ? F9 ? ? ? B9 ? ? ? 79 1F 01 09 6B ? ? ? 54 ? ? ? 79 F3 03 00 AA 1F 01 09 6B ? ? ? 54 E0 03 00 91
```

Previous pattern prefix began with `? ? ? D1 ? ? ? A9`; the candidate changes that first concrete byte from `D1` to `A9`.

## Observed device diagnostics

Two supplied screenshots show different failures:

- One runtime reported `BlockSourceGetBlock` missing.
- Another runtime reported `ClientInstanceUpdate` missing.

These are separate observations; do not assume they came from the same installed build or that fixing one proves the other.

## Verify locally without uploading the game library

From the repository root, run:

```sh
python verify/scan_signatures.py /path/to/libminecraftpe.so
```

The scanner reads the local library and the checked-in C++ patterns. The game library is read in place; it is not copied into the repository or uploaded.

Interpretation:

- **0 matches**: the candidate pattern does not match this library.
- **1 match**: the byte pattern is unique in the file, but this alone does not prove the address is the intended function or that a hook is safe.
- **2+ matches**: the pattern is ambiguous and must not be used as a function address.

For any result other than exactly one match for both signatures, keep the runtime blocked. Even when both counts are one, in-game validation is still required before declaring compatibility.

## Runtime safety

The required-signature check in `src/core/Runtime.cpp` must remain enabled. Do not bypass it, substitute guessed addresses, or mark the bot runtime ready when a required signature is missing. A successful GitHub Actions build only confirms compilation and packaging; it does not certify compatibility with a particular Minecraft binary.

Minecraft target under investigation: **1.26.66.1 ARM64**.
