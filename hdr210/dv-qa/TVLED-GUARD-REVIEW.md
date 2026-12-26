# Experimental TV-led QA — source-only publication

This branch exposes the state machines, prepare/restore adapters, offscreen protocol and failure injection for review. **Real HDMI mode changes, WCG mutations, live/physical child launch, and approval plumbing are hard-disabled or absent.** This is not a production playback build or a qualified device capability claim.

Architecture: two explicit HDR test profiles; same-target full identity/timing readback; READY after packed frame GPU completion; wait for stable readback before granting PLAY; immediate STOP and no late PLAY; one mutation intent per transaction; independent recovery sentinel; verify that DV is no longer active before restoring only owned state; no relaunch or timing writes on unknown output. An API success alone does not prove signal recovery.

Run CPU tests from a Visual Studio x64 Developer PowerShell, using an existing work directory:

    .\validate-tvled-v6-offscreen.ps1 -QaDirectory <existing-QA-directory>

For optional prepare-proof and recovery sentinel mock tests, add -NvApiSdk <official-NVAPI-SDK-directory>. No SDK binaries are redistributed here.

Optional -Offscreen is an unattached composition swapchain test and requires the matching, default-disarmed child built from the mpv QA source branch, a locally generated 4K synthetic P7 fixture, a locally built carrier shader/libplacebo and independently verified DLLs. Use the following local filenames in the explicit QA directory:

- windows-tvled-hdmi-v6.exe, tvled-hdmi-carrier.hlsl, fixtures/cb1-p7fel.mp4, libplacebo-tvled-candidate.dll
- tvled-offscreen-sdk/bin/ (exact DLL inventory)
- tvled-local-offscreen-pins.inc (local offscreen-only manifest; do not commit)

Example manifest schema (replace placeholders with independently verified SHA256 values, uppercase hexadecimal):

    static constexpr bool local_offscreen_pins=true;
    static constexpr char offscreen_child_sha[]="<64 uppercase hex>";
    static constexpr char offscreen_shader_sha[]="<64 uppercase hex>";
    static constexpr char offscreen_fixture_sha[]="<64 uppercase hex>";
    static constexpr char offscreen_libplacebo_sha[]="<64 uppercase hex>";
    static constexpr std::array<TvledSdkPin,1> pinned_sdk_dlls={{{L"<dll name>","<64 uppercase hex>"}}};

Supply every DLL and reject duplicates/unexpected DLLs. Without local pins, artifact admission fails. The public project contains no real-device authorization receipt, approved physical binary hash, media, personal paths or real-display evidence.

Stop after any failure and preserve local-only diagnostics. Display-device identifiers, snapshots, source videos and screenshots must remain local. Offscreen success cannot prove TV OSD, physical scan-out, continuous frame rate, or successful signal restoration. Public NVAPI experimental modes are not production-qualified.
