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

For local changes, create/adopt a clean linked worktree cohort and pass the same `--task <name>` to **every** command. Use the task-specific entry script until its framework changes are merged. Job count zero uses a measured CPU/memory budget, not unbounded parallelism. Never pass an old SDK archive to the native job. The historical archive-only option is a separate compatibility build.

The native-QA result has **no signed physical TV-led helper contract**. Do not use a green build receipt to claim W04/W05/DV-18, Blu-ray hardware presentation, formal portable-release acceptance or successful TV recovery. Do not delete the retired workspace based on this result. The signed loader, helper cohort, historical QA evidence, and independent no-old-root clean build are separately qualified. Production and historical SDK hash pins remain unchanged. Local receipts and device evidence must not be checked in.

Upcoming release gates: (1) source-built and identity-verified TV-led helper cohort, plus signed release identity and archive/upgrade tests, (2) resource-constrained incremental cold / one-change / no-change timing and equivalence, (3) shared, Linux and Windows baseline ledger on actual applicable platforms. A container with a simulated CPU count is not evidence of no swap or OOM on a real 8 GiB machine.


## Previous QA baseline (historical)


Use the root bootstrap from the `br_dev_dv` workspace repository. All eight `src` checkouts and the integration locks must match; preserve legacy checkouts. The baseline entry is `src/mpv-winbuild/build.py`. Pass `--root` explicitly when invoking it from another directory. Run from PowerShell:

```powershell
$root = (Resolve-Path .).Path
$entry = "$root\src\mpv-winbuild\build.py"
$reuse = Read-Host "Existing Windows dependency workspace"
$gcc = (Get-Command gcc.exe).Source
python -B $entry --root $root plan
python -B $entry --root $root build --reuse-root $reuse --gcc $gcc --jobs 8 --source-ffmpeg --msys-root C:/msys64
python -B $entry --root $root verify
```

The native QA route compiles **FFmpeg, libplacebo, HDR210, CB1 and mpv** from source with the explicit --source-ffmpeg option; without that option it reuses installed FFmpeg. Both modes use fresh build trees in `out/windows-x64/qa/build/<id>`. It does not modify the prior dependency workspace, mutate global PATH, use old build objects, sign packages, enable HDMI output or launch a playback GUI. The reuse source must supply a provisioned UCRT x64 environment (`deps/ucrt64`, `deps/lua52-msys`, shader build tools under `deps/dxc` and existing development dependencies). External libraries including the current Windows Blu-ray provider (libbluray 1.5.0, libbluray-4.dll) remain **reused binaries**, not verified source rebuilds. The new libbluray source pin is tracked independently of the linked DLL. A full release needs a separate clean, locked reconstruction of those dependencies and qualification; no full/publish option is offered.

Success creates a per-run receipt, stage inventory, log, and the last-successful native pointer `out/windows-x64/qa/latest.json`. Verification checks baseline and installed inventory. Inspect `build.log` for configuration/compile/runtime failures; an incomplete run is not recorded as latest. The native runtime path is printed on success. Version, offscreen decode and DV ABI checks are not evidence of physical Dolby Vision.

## Flutter compile with an explicitly pinned SDK

```powershell
$archive = Read-Host "Authorized SDK archive path"
$lock = Read-Host "Matching QA SDK lock path"
python -B $entry --root $root app --native --sdk-archive $archive --sdk-lock $lock --pub-cache "$env:LOCALAPPDATA\Pub\Cache"
python -B $entry --root $root verify-app
```

Use `--sdk-lock` only for an existing repository-approved compile-only archive; for a checksum-pinned standard SDK omit it. The application and plugin build is from a fresh clone in its own output tree. The application's own CMake must accept the SDK's SHA-256; formal pins are never overwritten. This command keys its result separately in `app-latest.json`. Without --native it reuses the locked SDK runtime; no current-source DLL integration is claimed. The application path, archive SHA, mode and exact source commits are in its receipt. No ZIP is produced. There is no physical display test in either command; follow the separately approved device-test procedure when appropriate.

With '--native', the app command runs after a successful native build to create a distinct development runtime: its pinned Flutter build inputs are unchanged, its staged engine is replaced with the verified source-built DLL set, and the actual loaded ABI/providers are checked again. This is not a signed release.

The native command above uses '--source-ffmpeg --msys-root C:/msys64' to compile FFmpeg, using the repository Windows shared-codec feature configuration. This path still uses the provisioned external libraries (including libbluray); it does not install packages or claim a clean-room release. Keep the reuse prefix and output paths free of spaces for the FFmpeg configure phase. Linux plan/build/task/verify/publish remain separate; the Windows QA facade currently implements plan/build/verify/app/verify-app, not task creation/cleanup or publication.

Use 'verify-app' for the manual-update development runtime. It verifies the recorded inventory, PE x64 runner, Flutter/engine/plugin assets and actual loaded DV ABI, and rejects updater/helper executables. The older Windows installer bundle/identity validators require InstallHelper and are not its acceptance criteria. Do not add an installer helper merely to pass those release validators.

## Validation record (2026-12-29)

Windows QA used the clean br_dev_dv source baseline with FFmpeg b584bb59, mpv fef1d5d9, libplacebo 71062feb and CB1 a25c9470; the framework development commit 5b4cc2e compiled all five native components. The application used its matching authorized lock and an isolated checkout. The final development runner and current-source DLLs were revalidated with 505 files in the app inventory, 142 files in the native stage, and ten same-job producer DLL hashes. The new avcodec binary differed from the reused binary. No prior build objects were used.

- Bootstrap 12/12; Windows framework 7/7; common receipt and dual-artifact tests 8/8.
- HDR210 3/3 (exports, embedded assets, SPIR-V); mpv Meson 5/5 (hdr210-dovi, dovi-pair-identity, cb1-placement, json, timer).
- Flutter targeted tests 27/27; runtime x64, ABI/provider identity and mpv_create checks passed; synthetic two-second HEVC Main10/AAC MKV decoded to EOF with null VO/AO.
- No actual Windows UI presentation, Blu-ray playback, physical HDMI/DV, full Windows task lifecycle or FULL/release acceptance. Linux build entry is unchanged apart from the Windows-only dispatch; no Linux execution was performed in this round.

Only use plan and verify commands against the intended exact current checkout; a merge or documentation update can change the source-revision identity and require a new build/receipt, even if component code is identical. Do not rewrite old receipts to pretend a historical run used a newer commit. Logs and full local receipts remain off the public repository.

### Optional compiler cache (development QA)

`build --ccache <absolute-ccache.exe>` opts in to a private cache under the task/profile output. Default is off. Meson, CMake and the optional FFmpeg compiler wrapper still select the configured UCRT64 GCC. The receipt identifies the cache program SHA; the log records start/end statistics. The first check on this machine compiled one C function without cache, then with a cold and warm cache: three identical COFF object SHA-256 values, one miss and one direct hit. This is not a full application or constrained-memory performance measurement.