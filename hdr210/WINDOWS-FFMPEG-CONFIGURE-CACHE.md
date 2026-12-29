# FFmpeg configure reuse design (Windows, optional P3 contract)

FFmpeg emits absolute source, dependency and installation paths into both
`ffbuild/config.mak` and `ffbuild/config.sh`. Copying these files out of a
past job, or matching only a source commit, could silently link the previous
SDK. Do not perform either operation.

`windows_incremental.py` implements the exact in-place configure receipt
contract, with these steps:

1. Create an isolated stable `namespace(cache_root, profile, task)` inside
   the currently selected workspace. Profile and task are part of the
   identity (no QA/FULL or unrelated task sharing).
2. Hold the workspace and namespace process locks. Supply the **actual**
   complete configure child environment, argv, source & nested source
   revisions, every external dependency/file and tool closure. The contract
   hashes file bytes (source, dependency/tool trees, selected scripts and
   binaries), not just timestamps or a manually entered version.
3. Compute `fingerprint` for the exact namespace, source checkout, working
   directory, prefix and full inputs. Do not mutate them during configure
   and use; suppress hidden child PATH/system dependency or MSYS fallback
   changes. The persisted receipt stores aggregate hashes, not environment
   values. A key cannot be reused with a different path.
4. On a miss, use a **new empty** build directory (or do a proven clean
   configure/build), not old object files. Run the entire configure command;
   recompute the key and verify it did not change. Only a successful
   configure may call `seal_config`. It records the exact twelve generated
   files, source link and prefix; both config files must agree.
5. On a hit, `cache_hit` verifies all twelve files and both path records.
   This is configure reuse only, not evidence of correct compiled objects,
   installed outputs or their runtime dependencies. Separate build artifact
   receipts are still mandatory. Retain unique native/app job receipts.

The current native QA build deliberately uses different per-run producer
and installation prefixes. Those runs necessarily miss. To integrate this
contract into normal incremental builds, design immutable, content-addressed
producer SDKs first (including libplacebo and libbluray) plus stable task
build/install directories. Only when that layout and full closure inputs
are verified should the configure script skip configure. No changes are made
to the running native build or Linux entry by this module.

Offline regressions: eight cases passed on Windows (scope, changed source,
tool and dependency bytes, command/environment/revision/prefix, missing
inputs, redirected dependencies, complete seal, mutable/missing config,
wrong prefix). The inventory/path parser also successfully read the 12
generated files in a previous real Windows FFmpeg build; wrong prefix was
rejected. This is not a measured configure build acceleration result;
the full same-path reuse flow must be exercised after integration.
