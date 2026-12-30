"""Source-built Windows Blu-ray producer (libbluray 1.5.2 + BD-J dual JAR/JRE validation)."""
from pathlib import Path
import hashlib
import json
import os
import re
import subprocess as sp
import zipfile

LIBBLURAY_VERSION = "1.5.2"
BDJ_J2SE_JAR = f"libbluray-j2se-{LIBBLURAY_VERSION}.jar"
BDJ_AWT_JAR = f"libbluray-awt-j2se-{LIBBLURAY_VERSION}.jar"
BDJ_PAIRED_JARS = (BDJ_J2SE_JAR, BDJ_AWT_JAR)
JAVA_JVM_REL = "bin/server/jvm.dll"
JAVA_EXE_REL = "bin/java.exe"

def sha(p):
    h = hashlib.sha256()
    with Path(p).open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()

def git(repo, *args):
    # Limit ownership exception to this exact locally selected checkout.
    return sp.check_output(
        ["git", "-c", "safe.directory=" + repo.as_posix(), "-C", str(repo), *args],
        text=True, encoding="utf-8").strip()

def dependency_source(source):
    nested = source / "contrib/libudfread"
    tree = git(source, "ls-tree", "HEAD", "contrib/libudfread")
    m = re.fullmatch(r"160000 commit ([a-f0-9]{40})\tcontrib/libudfread", tree)
    if not m or not nested.is_dir() or nested.resolve() != nested:
        raise ValueError("libudfread Git submodule absent or invalid")
    if git(nested, "rev-parse", "HEAD") != m[1]:
        raise ValueError("libudfread revision does not match the parent gitlink")
    for checkout in (source, nested):
        if git(checkout, "status", "--porcelain", "--untracked-files=normal"):
            raise ValueError("libbluray or nested libudfread contains changes")
        index = git(checkout, "ls-files", "-v")
        if any(line.startswith("S ") or (line and line[0].islower()) for line in index.splitlines()):
            raise ValueError("libbluray or nested libudfread has hidden index state")
    return {"libbluray": git(source, "rev-parse", "HEAD"), "libudfread": m[1]}

def _is_valid_jar(path: Path) -> bool:
    """Validate that a JAR file is a readable non-empty ZIP archive."""
    try:
        if not path.is_file() or path.is_symlink() or path.stat().st_size < 22:
            return False
        with path.open("rb") as f:
            if f.read(4) != b"PK\x03\x04":
                return False
        with zipfile.ZipFile(path, "r") as zf:
            bad = zf.testzip()
            return bad is None and len(zf.namelist()) > 0
    except (OSError, zipfile.BadZipFile, zipfile.LargeZipFile):
        return False


def validate_bdj_jars(jar_dir: str | Path, version: str = LIBBLURAY_VERSION) -> dict:
    """Validate matching paired BD-J JARs (j2se + awt-j2se) without system fallback."""
    root = Path(jar_dir).absolute()
    j2se_name = f"libbluray-j2se-{version}.jar"
    awt_name = f"libbluray-awt-j2se-{version}.jar"
    j2se = root / j2se_name
    awt = root / awt_name

    j2se_exists = j2se.exists() and not j2se.is_symlink() and j2se.is_file()
    awt_exists = awt.exists() and not awt.is_symlink() and awt.is_file()
    if not j2se_exists and not awt_exists:
        return {
            "ok": False,
            "jar_status": "missing_j2se_or_awt",
            "failure_stage": "missing_jar",
            "jars": {},
            "diagnostic": f"Missing paired BD-J JARs in {root}: {j2se_name}, {awt_name}",
        }
    if not j2se_exists:
        return {
            "ok": False,
            "jar_status": "missing_j2se",
            "failure_stage": "missing_jar",
            "jars": {},
            "diagnostic": f"Missing BD-J main JAR: {j2se_name}",
        }
    if not awt_exists:
        return {
            "ok": False,
            "jar_status": "missing_awt",
            "failure_stage": "missing_jar",
            "jars": {},
            "diagnostic": f"Missing paired BD-J AWT JAR: {awt_name}",
        }
    if not _is_valid_jar(j2se) or not _is_valid_jar(awt):
        return {
            "ok": False,
            "jar_status": "corrupt_jar",
            "failure_stage": "corrupt_jar",
            "jars": {},
            "diagnostic": f"Corrupt or invalid BD-J JAR archive in {root}",
        }
    return {
        "ok": True,
        "jar_status": "ok",
        "failure_stage": "none",
        "jars": {
            j2se_name: sha(j2se),
            awt_name: sha(awt),
        },
        "diagnostic": "",
    }


def validate_java_runtime(
    java_home: str | Path,
    *,
    expected_arch: str = "x64",
    source: str = "bundled-jre",
    version: str = "unknown",
    license_notice: str = "licenses/OpenJDK-JRE",
) -> dict:
    """Validate bundled x64 JRE layout under runtime/java/. Never probes system JAVA_HOME."""
    root = Path(java_home).absolute()
    if expected_arch != "x64":
        return {
            "ok": False,
            "libjvm_detected": False,
            "failure_stage": "missing_jvm",
            "java_files": {},
            "diagnostic": f"Unsupported JRE arch: {expected_arch} (expected x64)",
        }
    if not root.is_dir() or root.is_symlink():
        return {
            "ok": False,
            "libjvm_detected": False,
            "failure_stage": "missing_jvm",
            "java_files": {},
            "diagnostic": f"Bundled Java runtime directory missing: {root}",
        }
    jvm = root / JAVA_JVM_REL
    if not jvm.is_file() or jvm.is_symlink() or jvm.stat().st_size == 0:
        return {
            "ok": False,
            "libjvm_detected": False,
            "failure_stage": "missing_jvm",
            "java_files": {},
            "diagnostic": f"Bundled JVM library missing: {jvm}",
        }
    java_files = {JAVA_JVM_REL: sha(jvm)}
    java_exe = root / JAVA_EXE_REL
    if java_exe.is_file() and not java_exe.is_symlink() and java_exe.stat().st_size > 0:
        java_files[JAVA_EXE_REL] = sha(java_exe)
    return {
        "ok": True,
        "libjvm_detected": True,
        "failure_stage": "none",
        "java_home": str(root),
        "java_source": source,
        "java_version": version,
        "java_arch": expected_arch,
        "license_notice": license_notice,
        "java_files": java_files,
        "diagnostic": "",
    }


def probe_bluray_runtime(app_root: str | Path, version: str = LIBBLURAY_VERSION) -> dict:
    """Probe bundled runtime/java and runtime/bluray strictly without system Java fallback.

    REV-033: Static file/archive presence ONLY sets ``static_inventory_verified=True``.
    It NEVER asserts ``bdj_runtime_verified=True`` or ``bdj_handled=True`` because
    file existence does not prove live JVM loading, licensing, or interactive BD-J menu playback.
    """
    root = Path(app_root).absolute()
    java_res = validate_java_runtime(root / "runtime/java")
    jar_res = validate_bdj_jars(root / "runtime/bluray", version=version)
    if not java_res["ok"]:
        return {
            "libjvm_detected": False,
            "static_inventory_verified": False,
            "bdj_runtime_verified": False,
            "bdj_handled": False,
            "verification_level": "incomplete",
            "jar_status": jar_res["jar_status"],
            "failure_stage": "missing_jvm",
            "java_files": {},
            "bluray_jars": jar_res["jars"],
            "diagnostic": java_res["diagnostic"],
        }
    if not jar_res["ok"]:
        return {
            "libjvm_detected": True,
            "static_inventory_verified": False,
            "bdj_runtime_verified": False,
            "bdj_handled": False,
            "verification_level": "incomplete",
            "jar_status": jar_res["jar_status"],
            "failure_stage": jar_res["failure_stage"],
            "java_files": java_res["java_files"],
            "bluray_jars": {},
            "diagnostic": jar_res["diagnostic"],
        }
    return {
        "libjvm_detected": True,
        "static_inventory_verified": True,
        "bdj_runtime_verified": False,
        "bdj_handled": False,
        "verification_level": "static_inventory_only",
        "jar_status": "ok",
        "failure_stage": "none",
        "java_files": java_res["java_files"],
        "bluray_jars": jar_res["jars"],
        "diagnostic": "Static inventory verified only; live JVM and real BD-J menu playback not yet verified",
    }


def build_bluray_runtime_manifest_entry(
    app_root: str | Path,
    *,
    java_source: str,
    java_version: str,
    java_arch: str = "x64",
    license_notice: str = "licenses/OpenJDK-JRE",
    libbluray_version: str = LIBBLURAY_VERSION,
) -> dict:
    """Build worker-manifest.json bluray_runtime section from verified app_root/runtime."""
    root = Path(app_root).absolute()
    java_res = validate_java_runtime(
        root / "runtime/java",
        expected_arch=java_arch,
        source=java_source,
        version=java_version,
        license_notice=license_notice,
    )
    if not java_res["ok"]:
        raise ValueError(java_res["diagnostic"])
    jar_res = validate_bdj_jars(root / "runtime/bluray", version=libbluray_version)
    if not jar_res["ok"]:
        raise ValueError(jar_res["diagnostic"])
    lic_path = root / license_notice
    if not lic_path.is_file() or lic_path.is_symlink() or lic_path.stat().st_size == 0:
        raise ValueError(f"Bundled Java license_notice missing or empty: {lic_path}")
    return {
        "libbluray_version": libbluray_version,
        "java_home": "runtime/java",
        "java_source": java_source,
        "java_version": java_version,
        "java_arch": java_arch,
        "license_notice": license_notice,
        "static_inventory_verified": True,
        "bdj_runtime_verified": False,
        "verification_level": "static_inventory_only",
        "java_files": {
            f"runtime/java/{rel}": digest_hex
            for rel, digest_hex in sorted(java_res["java_files"].items())
        },
        "bluray_jars": {
            f"runtime/bluray/{name}": digest_hex
            for name, digest_hex in sorted(jar_res["jars"].items())
        },
    }


def build_bluray(source, build, prefix, native, meson, ninja, env, log, jobs, run,
                 *, build_bdj_jar=False, ant_exe=None, jdk_home=None):
    if build_bdj_jar:
        if not ant_exe or not Path(ant_exe).is_file():
            raise ValueError("BD-J JAR build requested but Ant executable is missing (no system fallback)")
        if not jdk_home or not Path(jdk_home).is_dir():
            raise ValueError("BD-J JAR build requested but JDK home is missing (no system fallback)")
    source = source.resolve(strict=True)
    sources = dependency_source(source)
    bdj_opt = "-Dbdj_jar=disabled"
    build_env = env
    if build_bdj_jar:
        build_env = dict(env)
        build_env["JAVA_HOME"] = str(Path(jdk_home).resolve())
        build_env["ANT"] = str(Path(ant_exe).resolve())
        build_env["PATH"] = os.pathsep.join([
            str(Path(jdk_home).resolve() / "bin"),
            str(Path(ant_exe).resolve().parent),
            env.get("PATH", ""),
        ])
        bdj_opt = "-Dbdj_jar=enabled"
    # Force the committed libudfread gitlink even when a system provider exists.
    run([meson, "setup", build, source, "--native-file", native,
         "--wrap-mode=nodownload", "--force-fallback-for=libudfread",
         "--buildtype=release", "-Dbackend_max_links=1", f"--prefix={prefix}", "--libdir=lib",
         "--bindir=bin", "-Ddefault_library=shared", "-Dembed_udfread=true",
         "-Dlibudfread:embed_udfread=true", bdj_opt,
         "-Dfreetype=enabled", "-Dlibxml2=enabled",
         "-Denable_tools=true", "-Denable_examples=false",
         "-Denable_devtools=false"], build_env, log)
    run([ninja, "-C", build, "-j", jobs, "install"], build_env, log)
    targets = json.loads((build/"meson-info/intro-targets.json").read_text(encoding="utf-8"))
    # Confirm the nested subproject was actually compiled, not merely checked out.
    udf = [t for t in targets if t.get("subproject") == "libudfread" and t["type"] == "static library" and t["name"] == "udfread"]
    if len(udf) != 1 or not all(Path(f).is_file() for f in udf[0]["filename"]):
        raise ValueError("libudfread embedded source producer missing")
    required = ("bin/libbluray-4.dll", "lib/libbluray.dll.a",
                "lib/pkgconfig/libbluray.pc", "include/libbluray/bluray.h",
                "include/libbluray/bluray-version.h")
    artifacts = {}
    for name in required:
        p = prefix/name
        if not p.is_file() or not p.stat().st_size:
            raise ValueError(f"libbluray install missing {name}")
        artifacts[name] = sha(p)
    bdj_jars = {}
    if build_bdj_jar:
        jar_res = validate_bdj_jars(prefix / "share/java", version=LIBBLURAY_VERSION)
        if not jar_res["ok"]:
            raise ValueError(jar_res["diagnostic"])
        bdj_jars = jar_res["jars"]
    meta = (prefix/"lib/pkgconfig/libbluray.pc").read_text(encoding="utf-8")
    if not re.search(r"^Version:\s*1\.5\.2\s*$", meta, re.M):
        raise ValueError("unexpected installed libbluray API version (update the version contract if intentional)")
    if dependency_source(source) != sources:
        raise ValueError("libbluray source identity changed during build")
    return {"sources": sources, "version": LIBBLURAY_VERSION,
            "soname": "libbluray-4.dll", "libudfread_embedded": True,
            "bdj_jar_built": bool(build_bdj_jar), "bdj_jars": bdj_jars,
            "artifacts": artifacts,
            "udfread_static": {Path(f).name: sha(f) for f in udf[0]["filename"]}}

def verify_runtime(stage):
    """Confirm the staged DLL API version and FFmpeg's resolved Blu-ray module."""
    import ctypes
    import os
    stage = Path(stage).resolve(strict=True)
    dll = stage / "libbluray-4.dll"
    avformats = list(stage.glob("avformat-*.dll"))
    if len(avformats) != 1 or not dll.is_file():
        raise ValueError("staged Blu-ray or FFmpeg provider is missing/ambiguous")
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.GetModuleHandleW.restype = ctypes.c_void_p
    kernel32.GetModuleHandleW.argtypes = [ctypes.c_wchar_p]
    kernel32.GetModuleFileNameW.restype = ctypes.c_uint32
    kernel32.GetModuleFileNameW.argtypes = [ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_uint32]
    with os.add_dll_directory(str(stage)):
        # FFmpeg must itself import the DLL; do not prime the loader by opening
        # libbluray first (that would mask a wrong/import-free build).
        av = ctypes.CDLL(str(avformats[0]), winmode=0x1100)
        handle = kernel32.GetModuleHandleW(dll.name)
        if not handle:
            raise ValueError("FFmpeg did not resolve the Blu-ray provider")
        buffer = ctypes.create_unicode_buffer(32768)
        length = kernel32.GetModuleFileNameW(handle, buffer, len(buffer))
        if not length or length >= len(buffer) or Path(buffer.value).resolve() != dll:
            raise ValueError("FFmpeg resolved a different Blu-ray provider")
        lib = ctypes.CDLL(None, handle=handle)
        ver = [ctypes.c_int() for _ in range(3)]
        lib.bd_get_version.argtypes = [ctypes.POINTER(ctypes.c_int)] * 3
        lib.bd_get_version.restype = None
        lib.bd_get_version(*(ctypes.byref(v) for v in ver))
        if tuple(v.value for v in ver) != (1, 5, 2):
            raise ValueError("staged runtime is not libbluray 1.5.2")
        if not lib.bd_open or not lib.bd_get_titles or not lib.bd_read or not lib.bd_close:
            raise ValueError("required Blu-ray exports missing")
        print(json.dumps({"bluray_runtime": "1.5.2",
                          "loaded_by_ffmpeg": True, "sha256": sha(dll)}))

if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--verify-stage", type=Path, required=True)
    verify_runtime(parser.parse_args().verify_stage)
