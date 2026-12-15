#!/usr/bin/env bash
# Uses only the existing isolated toolchain. Its generated debug key and APK are test-only.
set -euo pipefail
[[ $# = 1 ]] || { echo "usage: $0 NEW_OUTPUT_DIRECTORY" >&2; exit 2; }
root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
out=$(realpath -m "$1")
sdk="${ANDROID_SDK_ROOT:?source the isolated Android toolchain env first}"
ndk="$sdk/ndk/27.3.13750724"
bt="$sdk/build-tools/35.0.0"
platform="$sdk/platforms/android-35/android.jar"
mkdir "$out"
mkdir -p "$out"/{compiled,lib/x86_64,dex}
gl="$ndk/shader-tools/linux-x86_64/glslc"
"$gl" --target-env=vulkan1.1 -O "$root/native/fullscreen.vert" -o "$out/fullscreen.spv"
"$gl" --target-env=vulkan1.1 -O "$root/native/present.frag" -o "$out/present.spv"
python3 - "$out" <<'PY'
from pathlib import Path
import struct,sys
p=Path(sys.argv[1])
with (p/"shaders.inc").open("w") as f:
    for name,binary in (("vertex_code","fullscreen.spv"),("fragment_code","present.spv")):
        words=[x[0] for x in struct.iter_unpack("<I",(p/binary).read_bytes())]
        assert words[0]==0x07230203
        print(f"static const uint32_t {name}[] = {{"+",".join(hex(x) for x in words)+"};",file=f)
PY
"$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin/x86_64-linux-android26-clang" \
  -std=c11 -O2 -Wall -Wextra -Werror -shared -fPIC -Wl,-z,max-page-size=16384 \
  -I"$out" "$root/native/present.c" -landroid -llog -lvulkan -o "$out/lib/x86_64/libhdr210surface.so"
"$JAVA_HOME/bin/javac" --release 8 -Xlint:all -Werror -cp "$platform" \
   -d "$out/compiled" "$root/java/dev/hdr210/surface/ProbeActivity.java"
mapfile -t classes < <(find "$out/compiled" -name '*.class' -type f | sort)
"$bt/d8" --min-api 26 --lib "$platform" --output "$out/dex" "${classes[@]}"
"$bt/aapt2" link -o "$out/base.apk" -I "$platform" --manifest "$root/AndroidManifest.xml" \
   --min-sdk-version 26 --target-sdk-version 35 --version-code 1 --version-name 0.1-private-sdr-smoke
python3 - "$out" <<'PY'
from pathlib import Path
import sys,zipfile
p=Path(sys.argv[1])
with zipfile.ZipFile(p/"base.apk","a",compression=zipfile.ZIP_STORED) as z:
    z.write(p/"dex/classes.dex","classes.dex")
    z.write(p/"lib/x86_64/libhdr210surface.so","lib/x86_64/libhdr210surface.so")
PY
"$bt/zipalign" -P 16 -f 4 "$out/base.apk" "$out/aligned.apk"
"$JAVA_HOME/bin/keytool" -genkeypair -keystore "$out/private-debug.jks" -storepass android \
   -keypass android -alias hdr210x86private -keyalg RSA -keysize 2048 -validity 90 \
   -dname 'CN=Local HDR210 Surface Smoke' >/dev/null 2>&1
"$bt/apksigner" sign --ks "$out/private-debug.jks" --ks-pass pass:android --key-pass pass:android \
   --out "$out/surface-smoke.apk" "$out/aligned.apk"
"$bt/apksigner" verify --verbose "$out/surface-smoke.apk"
"$bt/aapt2" dump badging "$out/surface-smoke.apk" | grep -E '^(package|sdkVersion|targetSdkVersion|native-code|launchable-activity)'
sha256sum "$out/surface-smoke.apk" "$out/lib/x86_64/libhdr210surface.so" "$out/fullscreen.spv" "$out/present.spv"
