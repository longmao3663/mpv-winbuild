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

The Windows source build now supports an explicit `build --incremental`
option and `build --reconfigure` to create entirely new producer generations.
Default builds remain clean. The opt-in route requires the verified migrated
dependency inventory and full source builds. A deterministic allowlist is
used for the **actual child environment**, not merely the hash. Transient
executor/session variables, inherited Python overrides, and previous job
paths are excluded. Temporary files use the task-local stable producer path.

The transaction verifies dependency bytes against the checked manifest
before starting and after all native producer operations. It deduplicates
overlapping compiler/tool roots and hashes each actual tool tree pre/post
once, not on every FFmpeg configure check. The exact verified manifest
identity, tool closure, stable environment, source/SDK bytes, command and
paths form the configuration key. The selected FFmpeg source/producer
SDK bytes are checked again after configure and make. No timestamp-only
shortcut is used. A pending marker outside each generation prevents reuse
after a crash or failed post-check; it is cleared only after every prefix
has been reverified and copied into the current job. Old pending generations
require `--reconfigure`, not manual repair.
Do not share this directory between independent worktrees or modify it manually.

Libplacebo retains the Meson generation until SDK/options/tool identity changes.
For changed source bytes, Ninja's object clean prevents preserved timestamps
from importing stale objects; an explicitly selected compiler cache can
still accelerate recompilation. A sealed libbluray SDK is reused only when
its source and tool identity match. FFmpeg uses the same fixed generation
directory and runs make/install on a verified configure hit. On a miss it
first executes configure-only, verifies its generated files, then builds.
An interrupted or mutated sealed generation must be replaced with
`--reconfigure`, not repaired in place. Each native job imports verified
byte-identical SDK copies and records the producer seal and inventory digest.
This is development QA, not a clean formal release.

Offline regressions: eight original configure-cache cases passed on Windows (scope, changed source,
tool and dependency bytes, command/environment/revision/prefix, missing
inputs, redirected dependencies, complete seal, mutable/missing config,
wrong prefix). The inventory/path parser also successfully read the 12
generated files in a previous real Windows FFmpeg build; wrong prefix was
rejected. This is not a measured configure build acceleration result;
the full same-path reuse flow must be exercised after integration.

The integrated snapshot tests additionally cover stable actual child environment, manifest-bound bytes without a duplicate tree read, changed tool/dependency refusal, root deduplication, and pending transaction/import refusal. The tests do not establish full-build timing.
