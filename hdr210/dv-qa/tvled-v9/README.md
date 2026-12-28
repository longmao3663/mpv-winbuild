# TV-led V9 build reference

## Vendored Kodi TV-led source

The current V9 build reads the minimal frozen Kodi TV-led source from mpv-layered-guard/third_party/kodi-tvled (mpv V9 commit fef1d5d). No separate Kodi checkout is required. The source manifest pins each original Git blob and SHA-256; build-kodi-pattern.ps1 compiles an independent disarmed pattern and does not replace the signed runtime input. Historical exact build locks are retained as historical evidence, not rewritten for later commits. This is a source-only snapshot, not a new physical HDMI validation.
