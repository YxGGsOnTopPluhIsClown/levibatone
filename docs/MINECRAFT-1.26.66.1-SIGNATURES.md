# Minecraft Bedrock 1.26.66.1 ARM64 signature notes

Status: **candidate only; not runtime-certified**.

This note records the two signature edits currently present in `src/core/Signatures.cpp`. It is deliberately kept in the repository so the candidate patterns and test status are not lost between rebuilds. Do not treat the edits as proof that the native functions were identified correctly.

## Candidate pattern edits

| Signature | Previous leading bytes | Current candidate leading bytes |
|---|---|---|
| `ClientInstanceUpdate` | `? ? ? FC ? ? ? A9` | `? ? ? A9 ? ? ? A9` |
| `BlockSourceGetBlock` | `? ? ? D1 ? ? ? A9` | `? ? ? A9 ? ? ? A9` |

The remaining bytes in each full pattern are retained in `src/core/Signatures.cpp`. The current source branch is `ai/levibatone-1.26.66-upgrade`.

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

The scanner reads the local library and the checked-in C++ patterns. It prints the match count and file offsets for the two symbols. The game library itself is not copied into the repository or uploaded.

Interpretation:

- **0 matches**: the candidate pattern does not match this library.
- **1 match**: the byte pattern is unique in the file, but this alone does not prove the address is the intended function or that a hook is safe.
- **2+ matches**: the pattern is ambiguous and must not be used as a function address.

For any result other than exactly one match for both signatures, keep the runtime blocked. Even when both counts are one, in-game validation is still required before declaring compatibility.

## Runtime safety

The required-signature check in `src/core/Runtime.cpp` must remain enabled. Do not bypass it, substitute guessed addresses, or mark the bot runtime ready when a required signature is missing. A successful GitHub Actions build only confirms compilation and packaging; it does not certify compatibility with a particular Minecraft binary.

Minecraft target under investigation: **1.26.66.1 ARM64**.
