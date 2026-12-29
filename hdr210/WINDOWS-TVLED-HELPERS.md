# TV-led helper migration: source-only QA, no HDMI

The Windows unified workspace compiles and verifies the original vendored Kodi
reference independently of the retired workspace. This stage does not grant
physical output authority, and cannot satisfy the signed player-helper release
contract.

Run from PowerShell against the chosen worktree and mpv checkout:

```powershell
python -B src/mpv-winbuild/windows_tvled_helpers.py --builder src/mpv-winbuild --mpv src/mpv --job out/windows-x64/qa/tvled-contracts-001
```

The destination must not exist. The script resolves the exact MSVC/Windows
SDK versions listed in the checked-in stream15 toolchain lock; builds six
isolated P1 tests from their source, validates the vendored Kodi manifest and
its blobs, and records binary/source/compiler hashes and command output.
The supervisor's physical role is explicitly rejected (exit 64).
No live display test is executed, and there is no signed cohort.

Optional fresh video helper compilation requires a successful current-source
native build with freshly compiled FFmpeg:

```powershell
python -B src/mpv-winbuild/windows_tvled_helpers.py --builder src/mpv-winbuild --mpv src/mpv --cb1 src/cb1 --native-job out/windows-x64/qa/build/<id> --job out/windows-x64/qa/tvled-video-001
```

The build checks the native receipt and FFmpeg producer DLL hashes, generates
MSVC import libraries from PE exports, compiles the 10 exact vendored Kodi
shaders using FXC, compiles DvGpuCarrier, DvRpuTransport, DvMappingTables
and carrier source, and links the original isolated P1 video test against
those libraries. No existing shader bytecode or historical .obj is reused.
The only automatic execution checks the no-argument rejection code; it is
not evidence that a film decoded or rendered successfully.

## Remaining mandatory production-helper migration

- `p1-trial-build.ps1` consumes 17 historical object/library/generated inputs
  in its local prerequisite manifest, plus the MSVC toolchain, current NVIDIA
  NVAPI headers and import library. The old Windows V9 publisher also pins
  V8 SDK archive, three tested historical EXEs and the old libmpv DLL.
- Rebuild the generated owner TUs from the **verified vendored** source using
  adapt-realowner.py, generate-hdr-host.py, and adapt-v9-fixed-drs.py, retaining
  exact anchor checking. Build the P1 session, timeline, observer, trial CLI,
  owner, shaders and carrier against this job's FFmpeg/libbluray headers,
  and construct the real same-source import library and separately named
  audio provider. NVAPI is an external SDK dependency, not a vendored Kodi
  component; provision and verify its license/version/hash before compiling.
- `p1-shadow-audio-pin.h` hardcodes a historical filename, size, SHA256 and
  absolute QA path. `candidate-pin.h` uses a generated exact runtime closure
  and diagnostic-film pins. `p1-master-gpu.h` uses generated module pins.
  Regenerate genuine new build identities, preserve file locking/loader
  closure and retain strict runtime verification. Do not patch out checks,
  copy an old DLL, or reuse the old signature.
- The actual signed app-primary/owner/observer contract has several absolute
  experimental paths in mpv-winbuild and Flutter/native runner. A relocated
  full deployment needs a cohesive session path and authenticated code
  inventory, matching app SHA and runtime loaded provider identities.
  The offscreen tests here do not justify enabling that UI or deleting its
  old QA evidence. Existing production source checks remain untouched.

The full helper gate remains OPEN until source-built trial/observer/runtime
and signed cohort validate against the actual current app and all dependency
hashes. A successful mock test or PE compile does not count as physical
TV-led acceptance. The retired workspace and original receipts are preserved.

## Initial reproduction

Six source-rebuilt mock tests passed. The first independent video helper
build exposed an incomplete vendor closure: FXC error X1507 in
dovi_compose_chroma.hlsl because dovi_el_horizontal.hlsl was absent. The
same include is required by dovi_compose_luma.hlsl. This was not a
decoder error or hardware behavior: legacy reused shader bytecode hid the
missing source. The original missing file exists at the pinned upstream
revision, blob 963a66e6d8908b039dd849fae486159417701b8c, and needs a paired
vendor manifest/pin update before source recompilation can pass.
The paired vendor correction includes this exact upstream blob; the expanded
manifest/pin checks 39 files and the shader include closure. The repeat
source build compiled all ten shaders, nine translation units, three fresh
FFmpeg import libraries, linked p1-video-offscreen.exe and rejected plain
arguments (64).

A separate offscreen regression on the six-frame synthetic 4K23.976 P7 FEL
fixture (SHA256 8354b1e90e394ef671fe4e387731d8b4c0b23c1ef0d03410288860c177a24db3)
using that binary and the previous successful same-source FFmpeg stage:
EOF 6 pairs / 156 ms, STOP 3 pairs / 125 ms, SEEK request 3 pairs / 109 ms; all
rc=0. Each stream used GPU copy (not GPU direct) for all pairs with no source
CPU readback; no physical HDMI or audio output. A SEEK request is not proof
of reopening/recovery at the target. This is a helper regression, not the
new integrated native/app signed release.


## Disarmed original host build

An explicit offline NVAPI SDK directory is required for the three original
host test programs. External SDK origin is NVIDIA/nvapi,
51e5aae4bc40c3ccd3fb7d4dfd94256e7bfc496e, MIT. Provision the necessary
13 root headers, x64 import library, license and README from immutable Git
blobs; keep the locally generated per-file manifest and check its pin
ae0922bcb5b4e89767f35a907087649157d6b64098446f88195fc7f348aa40a8.
It is external input, not a locally compiled native DLL; do not copy
an old QA helper or publish the local SDK inventory/archives.

```powershell
python -B src/mpv-winbuild/windows_tvled_helpers.py --builder src/mpv-winbuild --mpv src/mpv --cb1 src/cb1 --native-job out/windows-x64/qa/build/<id> --video-job out/windows-x64/qa/tvled-video-001 --nvapi-sdk deps/offline-archives/nvapi-sdk --job out/windows-x64/qa/tvled-hosts-001
```

The earlier video job must match the native receipt and the current vendor
manifest; imported objects and libraries are checked by SHA. The script
generates exact original owner and pattern host C++ using the original
adapter/generators, compiles with KODI_EXACT_SAMPLE_LIVE=0 and links:

- yu-tvled-v9-disarmed.exe: status-only/mocked controller; plain arguments
  rejected;
- yu-tvled-v9-original-owner-audit.exe: /OPT:NOREF link checks the full
  original owner code, but there is no physical dispatch path;
- kodi-tvled-pattern-disarmed.exe: original pattern self-check plus
  explicit physical-role rejection.

All three source-built and passed their status/mock and rejection checks.
The PE direct/delay imports were separately verified against the complete
native stage hashes and System32/API sets; no helper-local DLL shadow was
allowed. NVAPI runtime driver's dynamic load/actual HDMI and signed helper
cohort are out of scope of these offline claims. The new artifacts are
explicitly diagnostic-only and not automatically installed in the app.


## Actual P1 trial executable, unsigned QA only

The true trial CLI and full native observer/owner role translation units
are rebuilt in the same helper pipeline, including the original fixed-DRS
generator, MPLS timeline and restricted import libraries, and the original
CB1 Master source. Enable the mpv Meson option `windows-p1-audio` for the
separate named PE target. It links the current shared libmpv objects into
libmpv-p1-audio.dll; it is not renamed libmpv-2.dll. The formal loader contract
prohibits imports or loaded handles to libmpv-2.dll in this owner process.

For a source-built native job including this target, call the helper with
--trial-host-job <verified disarmed host job>, --video-job <verified video
job>, --native-job <current native job>, --nvapi-sdk, --builder, --mpv,
--cb1 and an unused --job. Optional --fel-fixture selects the previously
verified six-frame synthetic sample by content identity. The native
receipt's source_prefixes and source_products must prove the FFmpeg,
libbluray, libplacebo, CB1 and uniquely named audio providers; incremental
source cache hits are accepted only after current receipt and byte checks.

The build generates exact runtime closure, audio and Master module pins
from actual built files and only under YU_P1_SAME_SOURCE_QA. This is
compile-time mutually exclusive with YU_P1_PINNED_RELEASE and live mode.
The true trial EXE name is retained only inside its isolated job.
All physical roles, readback, preflight, helper or release commands reject
before invoking those paths. The /OPT:NOREF link still checks the full
original role object. No publisher key, signed manifest or app config
granting physical authority is generated.

Initial independent stage proof independently built all 301 new mpv
objects/links for the named audio DLL, then built the actual trial against
the previously proven FFmpeg/LP/CB1 and newly source-built libbluray.
That proof is deliberately marked integrated_native_job=false, not the
eventual current single native job. The explicit separate-audio and
separate-bluray audit options require independent source target/build-log
proof receipts and only run this QA binary. They must never be used by
ordinary release or native SDK build entry points.

Actual trial regression: null-AO silent PCM EOF=1; pinned DLL set 141 files;
actual loaded audio client ABI 131079; no standard libmpv-2.dll loaded.
The original CB1 Master offscreen audit completed 6 paired FEL frames in
epoch 1 and all 4 expected paired frames after seek to 83 ms in epoch 2.
Every frame accepted the Master render and commit; wrong-epoch commit
rejected, correct descriptors verified. No swapchain, audio device, HDMI
or physical picture confirmation. These are useful P3 source/ABI/FEL
development proofs, but the signed product release/portable app integration
and actual TV-led restore are separate outstanding requirements.
