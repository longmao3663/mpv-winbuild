# Android system playback baseline
Two installable flavors share a Java/Media3 ExoPlayer player and render through
a native SurfaceView. The TV APK declares the Leanback launcher, banner, and
no required touchscreen, and the three controls are usable with a D-pad. The
app accepts a local SAF media selection when a picker is present, and ships a
tiny generated SDR sample for test use. It logs the selected decoder, input
format/color tags, first frame, dropped frames and playback completion.

**This checkpoint is not HDR210.** It does not apply the recovered controller
or shaders, verify Sony A80K, or claim hardware decoding/HDR from an emulator.
Android's stock MediaCodec and display pipeline own playback here. The
HDR210/SDK source and Android native rendering work are tracked separately.

## Build and verify
Use JDK 17, Gradle 8.11.1, API 35 platform, and build-tools 35.0.0.
Set the SDK path with Android Studio or `ANDROID_HOME`. From this directory:

```sh
gradle --no-daemon :app:assembleMobileDebug :app:assembleTvDebug
adb devices
scripts/smoke-emulator.sh emulator-5554 mobile app/build/outputs/apk/mobile/debug/app-mobile-debug.apk /tmp/hdr210-mobile-smoke
scripts/smoke-emulator.sh emulator-5556 tv app/build/outputs/apk/tv/debug/app-tv-debug.apk /tmp/hdr210-tv-smoke
```

Substitute the two actual emulator serials. Use a regular Android AVD for
mobile and an Android TV AVD for TV. The test checks install, launcher, first
frame, pause, seek, resume, and completion. TV uses its Leanback launcher and
D-pad for all playback controls. Mobile also verifies that rotating a paused
activity restores its playback position and remains paused.
The logs and screenshot are local evidence. This does not exercise manual
file selection, audio, HDR, or an actual Sony TV. The AVC/BT.709 fixture
can be regenerated using `scripts/make-fixture.sh` with FFmpeg and libx264.

:app:assembleMobileRelease and :app:assembleTvRelease produce unsigned APKs
until a distribution signing identity is configured externally. Do not store
a keystore or passwords in this repo. No product release is authorized by
this baseline test.
