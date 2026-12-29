# Windows x64 workspace (development QA only)
Use the root bootstrap from the `br_dev_dv` workspace repository. All eight `src` checkouts and the integration locks must match; preserve legacy checkouts. Keep the development build entry on a local branch near the workspace (or pass `--root` explicitly). Run from PowerShell:

```powershell
$root = (Resolve-Path .).Path
$entry = "$root\src\mpv-winbuild\build.py" # or the development branch's build.py
python -B $entry --root $root plan
python -B $entry --root $root build --reuse-root <existing-Windows-dependency-workspace> --gcc C:\msys64\ucrt64\bin\gcc.exe --jobs 4
python -B $entry --root $root verify
```

The native QA route compiles **libplacebo, HDR210, CB1 and mpv** from source, with fresh build trees in `out/windows-x64/qa/build/<id>`. It does not modify the prior dependency workspace, mutate global PATH, use old build objects, sign packages, enable HDMI output or launch a playback GUI. The reuse source must supply a provisioned UCRT x64 environment (`deps/ucrt64`, `deps/lua52-msys`, shader build tools under `deps/dxc` and existing development dependencies). FFmpeg and external libraries including the current Windows Blu-ray provider are **reused binaries**, not verified source rebuilds. The new libbluray source pin is tracked independently of the linked DLL. A full release needs a separate clean, locked reconstruction of those dependencies and qualification; no full/publish option is offered.

Success creates a per-run receipt, stage inventory, log, and the last-successful native pointer `out/windows-x64/qa/latest.json`. Verification checks baseline and installed inventory. Inspect `build.log` for configuration/compile/runtime failures; an incomplete run is not recorded as latest. The native runtime path is printed on success. Version, offscreen decode and DV ABI checks are not evidence of physical Dolby Vision.

## Flutter compile with an explicitly pinned SDK

```powershell
python -B $entry --root $root app --sdk-archive <authorized-sdk.7z> --sdk-lock <matching-known-QA-lock.json> --pub-cache <populated-pub-cache>
```

Use `--sdk-lock` only for an existing repository-approved compile-only archive; for a checksum-pinned standard SDK omit it. The application and plugin build is from a fresh clone in its own output tree. The application's own CMake must accept the SDK's SHA-256; formal pins are never overwritten. This command keys its result separately in `app-latest.json`. It does **not** claim the separately compiled native engine was integrated into the UI. The application path, archive SHA, mode and exact source commits are in its receipt. No ZIP is produced. There is no physical display test in either command; follow the separately approved device-test procedure when appropriate.

Add '--native' to the app command after a successful native build to create a distinct development runtime: its pinned Flutter build inputs are unchanged, its staged engine is replaced with the verified source-built DLL set, and the actual loaded ABI/providers are checked again. This is not a signed release.

Append '--source-ffmpeg --msys-root C:/msys64' to the native build command to compile FFmpeg too, using the repository Windows shared-codec feature configuration. This path still uses the provisioned external libraries (including libbluray); it does not install packages or claim a clean-room release. Keep the reuse prefix and output paths free of spaces for the FFmpeg configure phase. Linux plan/build/task/verify/publish remain separate; the Windows QA facade currently implements plan/build/verify/app, not task creation/cleanup or publication.

Use 'verify-app' for the manual-update development runtime. It verifies the recorded inventory, PE x64 runner, Flutter/engine/plugin assets and actual loaded DV ABI, and rejects updater/helper executables. The older Windows installer bundle/identity validators require InstallHelper and are not its acceptance criteria. Do not add an installer helper merely to pass those release validators.
