// Acknowledge the pinned upstream extension's use of unstable Media3 APIs.
// This separate source keeps the verified upstream files untouched.
@androidx.annotation.OptIn(markerClass = androidx.media3.common.util.UnstableApi.class)
package androidx.media3.decoder.ffmpeg;
