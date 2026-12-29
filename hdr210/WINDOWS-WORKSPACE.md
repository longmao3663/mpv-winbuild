# Windows x64 workspace: current development procedure

From a clean workspace root, import only the external dependency/tool packs once. This changes no source checkout and never overwrites an existing dependency pack. The import copies five named prefixes, rejects junctions/symlinks, verifies each original file against its copy, rewrites only package metadata containing the old absolute prefix, checks the resulting compiler/linker flags with the actual pkgconf, and records a local SHA-256 inventory. Do not commit the dependency snapshot or local receipts. The host still provides MSYS2 GCC, MSYS shell, Meson, Ninja and Visual Studio. This import is not a clean-room external toolchain rebuild.

```powershell
$root = (Resolve-Path .).Path
$entry = "$root\src\mpv-winbuild\build.py"
python -B $entry --root $root deps-import --from-deps <previous-dependency-directory>
python -B $entry --root $root deps-verify
python -B $entry --root $root build --source-ffmpeg --jobs 2
python -B $entry --root $root verify
```

The default local snapshot is `deps/toolchains/windows-x64`; `--deps-root` selects a relocated, hash-verified snapshot. `--reuse-root` is an explicit old development mode; it is not proof of independence. Old receipts are historical evidence and must not be rewritten.


## New native generation (development QA, not a signed release)

The default Windows QA native build imports the checked dependency inventory, then builds libplacebo, libbluray with its exact libudfread gitlink, FFmpeg, HDR210, CB1 and mpv. The Blu-ray source build has BD-J JAR creation disabled. This does not validate Blu-ray Java menus, authenticate protected content or prove physical TV-led output. Existing portable or reference installations are never modified.

The native job produces its own SDK directory: PE dependency closure and program binaries, the matching FFmpeg probe, mpv headers and MSVC/GNU import libraries, license notices and a SHA-256 manifest. The Windows UI must contain the corresponding native-QA CMake change. The default app build consumes that SDK during compilation and verifies both the SDK and its installed bytes. It does not start from an old V8 archive and replace DLLs afterwards.

```powershell
python -B $entry --root $root build --jobs 0
python -B $entry --root $root verify
python -B $entry --root $root app --native --pub-cache "$env:LOCALAPPDATA\Pub\Cache"
python -B $entry --root $root verify-app
```

For local changes, create/adopt a clean linked worktree cohort and pass the same `--task <name>` to **every** command. Use the task-specific entry script until its framework changes are merged. The default task budget is at most two compiler jobs, or one when available memory is tight. A higher explicit --jobs N remains bounded by physical CPU/memory. Native stages are sequential and supported link pools are capped at one; this is policy, not evidence of passing an 8 GiB host. Never pass an old SDK archive to the native job. The historical archive-only option is a separate compatibility build.

The native-QA result has **no signed physical TV-led helper contract**. Do not use a green build receipt to claim W04/W05/DV-18, Blu-ray hardware presentation, formal portable-release acceptance or successful TV recovery. Do not delete the retired workspace based on this result. The signed loader, helper cohort, historical QA evidence, and independent no-old-root clean build are separately qualified. Production and historical SDK hash pins remain unchanged. Local receipts and device evidence must not be checked in.

Upcoming release gates: (1) source-built and identity-verified TV-led helper cohort, plus signed release identity and archive/upgrade tests, (2) resource-constrained incremental cold / one-change / no-change timing and equivalence, (3) shared, Linux and Windows baseline ledger on actual applicable platforms. A container with a simulated CPU count is not evidence of no swap or OOM on a real 8 GiB machine.


## Complete same-job Windows development QA (P3)

Run the single command from the selected builder's clean task source after
all eight repository identities and nested source pins agree:

```powershell
python -B $entry --root $root qa-cycle --task <task> --pub-cache "$env:LOCALAPPDATA\Pub\Cache" --nvapi-sdk <verified-local-nvapi> --fixture-root <verified-synthetic-fixtures> --fel-fixture <verified-six-frame-fixture>
```

The one workspace lock covers native, helper and application builds and
all subsequent acceptance. The receipt tracks source/build identities,
ordered step outcomes and the final ordinary developer run path. Use
the fixed synthetic samples only for QA; they do not become film-playback
pathname restrictions. The helper build uses the unique Meson audio DLL
(instead of renamed standard mpv) and recompiles the actual P1 trial,
original Kodi carrier, host and CB1 Master from the source snapshot. QA
binaries are explicitly unsigned and block physical HDMI entry points.
No external Kodi checkout or old V8 archive is required in the new route.

The two explicit Dart `--native-qa` contracts, native DV checker, ABI
check and applicable offscreen W01/W02/W19/W20/W21/C32/W18 are run against
that same candidate. Their QA result **does not establish** the formal
signed DV-18 release cohort or physical Dolby Vision acceptance. The
formal pins and default contract modes are unchanged.

For development performance evaluation, the same entry takes
`--incremental` and optional `--ccache <absolute path>`; use
`--reconfigure` for an explicit fresh generation. The three persistent
producer generation trees are isolated by task; cache imports must be
sealed and byte verified into the current job. Incremental producers use a
stable child environment and one pre/post complete byte input snapshot;
the initially verified dependency manifest is reused between those checks.
Interrupted or changed inputs are marked pending and require reconfiguration.
See [FFmpeg configure-cache contract](WINDOWS-FFMPEG-CONFIGURE-CACHE.md).
FFmpeg configure is
reused only when its exact fingerprint and configuration outputs match;
the verified libplacebo Meson generation is not blindly reset. HDR210's
shader cache is private to the task and key includes all shader/compiler
inputs. Report cold, one-source change and no-change timings separately.
Do not confuse microbenchmarks with full build timing on an 8 GiB PC.

## Reproducibility and compatibility

The pre-migration QA entry reused compiled FFmpeg/SDK files, including libbluray 1.5.0. Historical reports and commits describe that implementation. They are not present-day QA or full release qualification. Do not apply the former V8 DLL-overlay instructions; the current native path has no post-link SDK substitution. An explicit archive-only compatibility build may supply `--sdk-archive` and a matching `--sdk-lock` **without** `--native`. It is never source-built evidence.

Each run creates a new native or app receipt under the task's output directory. An interrupted or failed job is not set as the latest passing result; use the exact run ID, not a neighboring build or old ZIP. The path printed by verify-app is the development launch path. Do not distribute generic QA as formally signed or physically qualified. Licenses, FULL and release checks are described in [WINDOWS-FULL-RELEASE.md](WINDOWS-FULL-RELEASE.md); baseline case commands and non-hardware boundaries are in [WINDOWS-P5-ACCEPTANCE.md](WINDOWS-P5-ACCEPTANCE.md).

Local Windows migration checkpoint: recipient tree 12,439 independently hashed files; 10 package files relocated; 14 pkgconf package checks passed. Imported third-party SDK copies are development prerequisites, not substitutes for the current selected source-provider outputs. The downstream native stage separately checks FFmpeg's actual Blu-ray import and the 1.5.2 DLL's version and path, decodes a generated unencrypted title, and checks its libmpv ABI. A recovered desktop, synthetic decode, published SDK, or tests of Kodi alone do not establish physical TV-led playback.

### Optional compiler cache (development QA)

`build --ccache <absolute-ccache.exe>` opts in to a private cache under the task/profile output. Default is off. Meson, CMake and the optional FFmpeg compiler wrapper still select the configured UCRT64 GCC. The receipt identifies the cache program SHA; the log records start/end statistics. The first check on this machine compiled one C function without cache, then with a cold and warm cache: three identical COFF object SHA-256 values, one miss and one direct hit. This is not a full application or constrained-memory performance measurement.

### No-change verification

An `--incremental` request can skip the native compilation only if its
explicit source/recipe/options, tracked and nested source bytes, actual
compiler/SDK/environment identity, resource budget and previous passing
native receipt all agree. The previous stage and SDK files are rehashed;
the current mpv null decode, actual DV ABI and native QA source checker
must run. A second current input snapshot must also match. The new
invocation receipt is explicitly `passed-noop` and records the previous
native receipt hash. It never labels reused output as a fresh build or
changes the last passing native pointer. `--reconfigure` never takes this
branch. A changed source continues through the verified producer cache.

Cached source-provider prefixes are imported only after seal validation.
A separate generated pkg-config view relocates the package metadata to
that job's byte-identical imported DLL/import-lib/header copies. Actual
pkgconf probes for seven core packages must resolve inside the current
job before downstream compilation. Historical cache paths are not used for
downstream library linking. The original sealed metadata is not rewritten.


## W2 actual basic QA (current-source reuse and short application path)

When the operator requests basic rather than the entire Windows baseline,
add `--basic` to the complete `qa-cycle`. It keeps real native/helper/app
compilation and byte/ABI/SDK/probe validation, but executes short synthetic
SDR, FEL pairing, unencrypted authored Blu-ray and actual app QA identity
instead of the whole W/P5 matrix.

If a new-workspace source-native job already passed, explicit
`--reuse-current-producers <verified-job>` and
`--current-producer-receipt-sha256 <independently-verified-sha256>`
can import FFmpeg/libplacebo/libbluray only when source commits, source
build feature configuration, dependency manifest, tool identities, SDK
and product bytes agree. Import seals and metadata relocation are recorded;
the imported binaries are not labelled as newly compiled in the new job.
This option is mutually exclusive with legacy dependency reuse and
incremental producer generation mode. No historical V8 SDK is accepted.

Flutter now clones/compiles in a short real directory under
`out/windows-x64/qa/a/<task-bound-id>`. Its task-local `app-latest.json`
binds the actual location and source receipt, protecting task isolation
without symlinks or global drive mappings. This addresses the MSVC
long-path failure involving plugin headers that physically existed.
Use the verified run path printed by the build, not the historical
nested app directory.

W2's public builder commit 97fbd14 and mpv commit c183c06f14 compiled
the actual candidate. The later independent verification fixes
3c46450/04019d6 and the application verifier environment-key correction
do not change the compiled app's provenance. Six basic actual checks and
isolated GUI startup/clean close passed; see the W2 section of
[BASELINE-TESTS-AND-ISSUES-zh.md](BASELINE-TESTS-AND-ISSUES-zh.md).
The original verifier failures are retained. Full W/P5, physical TV-led,
signed FULL release and constrained-memory full-chain metrics are
explicitly unqualified here.
