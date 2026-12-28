# Windows Dolby Vision TV-led V9 — public source snapshot

This branch is a source-only snapshot of V9 based on the public V6 development history. It intentionally does not include private hardware captures, film-specific locks, local receipts, historical physical-test reports, signing materials, media files, or release binaries. The complete original development history and test evidence are archived privately. Source code and build tools are retained; local workspace and test paths have been replaced by examples. The historical device-specific experimental guards remain in the source; this snapshot is not a claim of generic commercial readiness.

## Layout and build entry points

The native and packaging tools live under `hdr210/dv-qa/tvled-v9/`. The current packaging entry is `p1-publish-offline.ps1`; the native candidate build is `p1-trial-build.ps1`. Use PowerShell 7, MSVC x64, the required Windows SDK, Flutter release tooling, and compatible dependency sources. The three V9 local manifest examples are deliberately incomplete; regenerate the real local manifests against verified artifacts and hardware before attempting an experimental build. Do not treat example files or placeholders as evidence of hardware eligibility. Older diagnostic tools use separate build and runtime locks; no raw replay fixture is published, so replay verification needs a locally collected, sanitized fixture of the documented schema.

The private V9 build has an unresolved pre-first-frame lease-renewal timeout on the ordinary P7 FEL playback route. This public snapshot was not built or hardware tested after redaction, and does not fix that issue. No physical HDMI test is implied by the source publication. Keep the normal restoration and safety checks in place.
