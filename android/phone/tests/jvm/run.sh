#!/usr/bin/env bash
# Keep Robolectric's JVM-only graph and preview images out of the normal app project.
set -eu
tests="$(cd "$(dirname "$0")" && pwd)"
project="$(cd "$tests/../../.." && pwd)"
dest="$(mktemp -d "${TMPDIR:-/tmp}/cinema-ui.XXXXXX")"
echo "JVM diagnostics: $dest"
mkdir -p "$dest/phone/src/test/java/dev/hdr210/phone"
cp "$project"/{build.gradle,gradle.properties} "$dest/"
sed '/^include .:app./d' "$project/settings.gradle" > "$dest/settings.gradle"
cp "$project/phone/build.gradle" "$dest/phone/"
cp -R "$project/phone/src/main" "$dest/phone/src/"
mkdir -p "$dest/phone/compat-ac3"
cp -R "$project/phone/compat-ac3/java" "$dest/phone/compat-ac3/"
cp "$tests"/*.java "$tests/../avd/BdavMediaContract.java" "$dest/phone/src/test/java/dev/hdr210/phone/"
cat >> "$dest/phone/build.gradle" <<'GRADLE'
android {
    testOptions {
        unitTests {
            includeAndroidResources = true
            all {
                maxHeapSize = System.getenv('CINEMA_JVM_HEAP') ?: '1g'
                systemProperty 'robolectric.dependency.repo.url','https://repo.maven.apache.org/maven2'
                systemProperty 'maven.repo.local', System.getenv('CINEMA_JVM_CACHE') ?: new File(
                        gradle.gradleUserHomeDir, 'cinema-robolectric').absolutePath
            }
        }
    }
}
dependencies {
    testImplementation 'junit:junit:4.13.2'
    testImplementation 'org.robolectric:robolectric:4.14.1'
}
GRADLE
cd "$dest"
gradle --console=plain :phone:testReleaseUnitTest "$@"
