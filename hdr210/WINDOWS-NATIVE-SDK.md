# Native same-job Windows QA SDK contract

The native QA build produces an SDK directory, not a historical V8 archive or
redistributable release. `windows_native_sdk.create_sdk` requires actual direct
producer paths from the native job, including mpv, libplacebo, HDR210,
FFmpeg, libbluray and ffprobe. It checks each staged DLL against that
producer, completes the PE DLL import closure, verifies x64 machine
architecture, produces MSVC/GNU import libraries, includes the exact mpv
headers and source notices, and runs ffprobe with a system-only PATH.
The SDK builder accepts an explicit map of selected worktree paths for source
headers and licenses. It never copies an old ffprobe or old native producer
from a legacy SDK.

The manifest has an exact SHA-256 inventory, source revisions and producer
hashes. The workspace must bind its manifest checksum in the finished native
receipt, verify the complete inventory before using it and compare the
installed app bytes to the same manifest after Flutter links. The manifest
checksum protects the local build hand-off, not an untrusted supplier; it is
not a release signing authority. The app verifies the directory directly using
explicit `FLYNARWHAL_NATIVE_QA_SDK` and `FLYNARWHAL_NATIVE_QA_MANIFEST_SHA256`
variables, mutually exclusive with historical archive/release and signed
trial inputs. The app also runs its actual DV ABI validation. The native
SDK stays immutable; app build does not overlay DLLs after linking.

A QA app carries `data/windows-dv/native-qa-sdk.json` and cannot be accepted by
the formal portable verifier. The existing formal archive pin, package
and installer identity validators remain independent. The QA app validation
compares installed native DLLs, ffprobe and notices with the exact SDK,
checks runner PE and forbids updater/signing helpers. This SDK does not
include or authorize physical HDMI / signed TV-led helpers; those need
their own same-source build, relocatable runtime paths and authenticated
release/owner contract. Missing helpers are not presented as successful
DV-18 or complete release acceptance. Third-party package notices are copied
where available; complete licensing and source-offer requirements must be
qualified separately before distribution.

Offline tests: `python -B -m unittest -v test_windows_native_sdk`.
Fixture PE bytes only test validation logic; they are not media-decoding or
physical display evidence.
