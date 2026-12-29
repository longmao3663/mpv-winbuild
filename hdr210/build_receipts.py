"""Provenance gates shared by the Linux builder and task planner.

Only trusted local build state is read. Existing pre-receipt caches cannot
be retrospectively certified. Each component has its own dependency closure.
"""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time

import build_provenance as provenance

COMPONENTS = ("ffmpeg", "libplacebo", "cb1", "hdr210", "mpv-native", "mpv-embedded")
DEPS = {"ffmpeg": (), "libplacebo": (), "cb1": ("ffmpeg", "libplacebo"),
        "hdr210": ("libplacebo",), "mpv-native": ("ffmpeg", "libplacebo", "cb1", "hdr210"),
        "mpv-embedded": ("ffmpeg", "libplacebo", "cb1", "hdr210")}
REPOS = {"ffmpeg": ("ffmpeg", "libplacebo"), "libplacebo": ("libplacebo",),
         "cb1": ("cb1", "ffmpeg", "libplacebo"), "hdr210": ("hdr210-gpu", "libplacebo"),
         "mpv-native": ("mpv", "cb1", "ffmpeg", "libplacebo", "hdr210-gpu"),
         "mpv-embedded": ("mpv", "cb1", "ffmpeg", "libplacebo", "hdr210-gpu")}
# The compiler includes Vulkan-Headers from libplacebo. Record its exact nested
# identity, not unrelated libplacebo sources, for FFmpeg.
_ENV_KEYS = ("CC", "CXX", "AR", "NM", "AS", "LD", "CFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS",
             "PKG_CONFIG_PATH", "PKG_CONFIG_LIBDIR", "PKG_CONFIG_SYSROOT_DIR",
             "CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "LIBRARY_PATH",
             "LD_LIBRARY_PATH", "LD_PRELOAD", "PATH", "SOURCE_DATE_EPOCH", "LANG", "LC_ALL")


def file_digest(path):
    return provenance.sha256_file(path)


def inventory_digest(path):
    return provenance.digest(provenance.inventory(path)) if path and Path(path).is_dir() else "missing"


def path_identity(path):
    if not path:
        return None
    path = Path(path).resolve(strict=True)
    return inventory_digest(path) if path.is_dir() else file_digest(path)


def _command_identity(name, search=None):
    p = shutil.which(name, path=search)
    return file_digest(Path(p).resolve(strict=True)) if p else "missing"


def workspace_inputs(root, *, profile, lock_path, options=None):
    """Hash engine toolchain contents, system package identities, tool
    binaries, the locked profile, and build affecting configuration.
    No host paths, credentials or private source paths are emitted.
    """
    tc = root / "deps/toolchains"
    dirs = ("mpv", "vulkan", "display-info", "wayland", "gles", "host-tools")
    dep_dirs = {name: inventory_digest(tc / name) for name in dirs}
    dep_dirs["stock-abi-headers"] = inventory_digest(root / "deps/stock-abi-headers")
    path = os.pathsep.join(str(p) for p in (
        tc / "host-tools/bin", tc / "mpv/sysroot/usr/bin", tc / "wayland/bin",
        Path.home() / ".local/bin", Path(os.environ.get("PATH", "/usr/bin"))))
    tools = {n: _command_identity(n, path) for n in ("gcc", "g++", "ld", "ar", "nasm", "pkg-config", "make",
                                                      "cmake", "meson", "ninja", "python3", "ccache", "patchelf")}
    # System packages supplement the isolated SDK. Record the installed
    # package/version set and architecture; do not depend merely on PATH.
    try:
        packages = subprocess.check_output(["dpkg-query", "-W", "-f=${binary:Package}=${Version}\\n"])
    except (OSError, subprocess.CalledProcessError):
        packages = b"unavailable"
    return {"profile": profile, "lock_sha256": file_digest(lock_path),
            "toolchain": dep_dirs, "tools": tools,
            "system_packages_sha256": hashlib.sha256(packages).hexdigest(),
            "host_flags_sha256": provenance.digest({k: os.environ.get(k) for k in _ENV_KEYS}),
            "options": options or {}}


def component_source_map(component, paths, lp_submodules):
    names = set(REPOS[component]) | {"mpv-winbuild"}
    actual = provenance.collect_sources({name: paths[name] for name in names}, lp_submodules=lp_submodules)
    # FFmpeg alone consumes only Vulkan-Headers from the libplacebo checkout.
    # Hash the pinned nested checkout rather than forcing a rebuild for an
    # unrelated renderer edit. Keep the full seven identities in final receipts.
    if component == "ffmpeg":
        actual["libplacebo"] = actual["libplacebo"]["nested"]["3rdparty/Vulkan-Headers"]
    return actual


def component_arguments(component, common, paths, prefixes, lp_submodules):
    sources = component_source_map(component, paths, lp_submodules)
    inputs = dict(common, component=component,
                  dependencies={dep: inventory_digest(prefixes[dep]) for dep in DEPS[component]})
    return sources, inputs


def component_receipt(out_dir, component):
    return out_dir / "receipts/components" / (component + ".json")


def verify_component(out_dir, component, *, profile, common, paths, prefixes, lp_submodules):
    sources, inputs = component_arguments(component, common, paths, prefixes, lp_submodules)
    return provenance.verify_receipt(
        component_receipt(out_dir, component), profile=profile, stage=component,
        sources=sources, inputs=inputs, artifact_root=prefixes[component])


def previous_artifacts_match(path, artifact_root):
    """Whether a prior receipt itself is intact and the prefix is unchanged,
    even if a newer input identity calls for incremental rebuild."""
    try:
        payload = json.loads(path.read_text())
        expected = dict(payload)
        sha = expected.pop("receipt_sha256")
        return sha == provenance.digest(expected) and payload["artifacts"] == provenance.inventory(artifact_root)
    except (OSError, ValueError, KeyError, RuntimeError):
        return False


def quarantine_unknown(out_dir, component, build_dir, prefix):
    """Retain pre-receipt or corrupted caches rather than certifying them.
    Never delete or rename a foreign directory or a shared dependency prefix.
    """
    if not (build_dir.exists() or prefix.exists()):
        return
    out = out_dir.resolve(strict=True)
    for p in (build_dir, prefix):
        if p.is_symlink() or not p.resolve().is_relative_to(out):
            raise RuntimeError(f"Refusing to quarantine outside selected build output: {component}")
    q = out / "quarantine" / f"{component}-{time.time_ns()}"
    q.mkdir(parents=True, exist_ok=False)
    if build_dir.exists():
        build_dir.rename(q / "build")
    if prefix.exists():
        prefix.rename(q / "prefix")
    print(f"[receipt] retained unqualified old {component} build/prefix under quarantine/" + q.name)


def build_component(out_dir, component, *, profile, common, paths, prefixes, lp_submodules,
                    build_dir, run_build, force=False):
    prefix = prefixes[component]
    if prefix.is_symlink() or not prefix.resolve().is_relative_to(out_dir.resolve()):
        raise RuntimeError(f"Task/selected build cannot install into a shared prefix: {component}")
    receipt = component_receipt(out_dir, component)
    sources, inputs = component_arguments(component, common, paths, prefixes, lp_submodules)
    if not force:
        try:
            provenance.verify_receipt(receipt, profile=profile, stage=component, sources=sources,
                                      inputs=inputs, artifact_root=prefix)
            print(f"[receipt] verified {component}: exact source/dependency/toolchain/artefact identity")
            return
        except (OSError, RuntimeError):
            pass
    known = previous_artifacts_match(receipt, prefix)
    if not known:
        quarantine_unknown(out_dir, component, build_dir, prefix)
    # An interrupted or failed build cannot be mistaken for a completed install.
    receipt.unlink(missing_ok=True)
    # Existing compiler caches are allowed only with prior intact receipt and
    # changed-input configure key; unqualified caches have been quarantined.
    cfg = provenance.digest({"sources": sources, "inputs": inputs})
    run_build(cfg, force or not known)
    after_sources, after_inputs = component_arguments(component, common, paths, prefixes, lp_submodules)
    if sources != after_sources or inputs != after_inputs:
        raise RuntimeError(f"{component} build inputs changed while compiling; receipt not issued")
    provenance.write_receipt(receipt, profile=profile, stage=component,
                             sources=sources, inputs=inputs, artifact_root=prefix)


def all_sources(paths, lp_submodules):
    expected = {"ffmpeg", "libplacebo", "cb1", "hdr210-gpu", "mpv", "mpv-winbuild", "yuplayer"}
    if set(paths) != expected:
        raise RuntimeError("Complete seven source repositories required for artifact receipt")
    return provenance.collect_sources(paths, lp_submodules=lp_submodules)


def stage_inputs(common, prefixes, *, task, app=False, stage_root=None, app_dir=None, root=None):
    result = dict(common, task=task,
                  prefix_artifacts={name: inventory_digest(path) for name, path in prefixes.items()})
    if stage_root and app:
        result["stage"] = {mode: inventory_digest(stage_root / mode) for mode in ("embedded", "native")}
        # Flutter builds modify its tool cache, so fingerprint selected immutable
        # compiler/SDK sources and actual dependency manifests separately.
        ui = root / "deps/toolchains/ui"
        result["app_tools"] = {name: path_identity(ui / rel) for name, rel in (
            ("clang", "sysroot/usr/bin/clang-18"), ("clangxx", "sysroot/usr/bin/clang++-18"),
            ("dart", "flutter/bin/cache/dart-sdk/bin/dart"))}
        result["app_tools"]["flutter_revision"] = subprocess.check_output(
            ["git", "-C", str(ui/"flutter"), "rev-parse", "HEAD"], text=True).strip() if (ui/"flutter/.git").exists() else "packaged"
        result["app_tools"]["flutter_version"] = path_identity(ui/"flutter/bin/cache/flutter.version.json")
        result["app_dependencies"] = file_digest(app_dir/"pubspec.lock")
        result["app_tools"]["ui_sysroot"] = inventory_digest(ui/"sysroot")
        result["app_tools"]["offline_archives"] = inventory_digest(root/"deps/offline-archives")
        # The lock pins packages; hash actual offline hosted package bytes
        # selected in .dart_tool/package_config.json when available. Generated
        # Dart tool state is not itself an input identity.
        pub = root/"deps/pub-cache"
        hosted = pub/"hosted"
        result["app_tools"]["pub_hosted"] = inventory_digest(hosted)
        result["app_flags"] = [f"YU_LINUX_DV_PROFILE=cb1-dv-{common['profile']}", "--release", "--no-pub", "linux"]
    return result


def sdk_sources(paths, lp_submodules):
    return provenance.collect_sources({k:v for k,v in paths.items() if k!="yuplayer"},
                                      lp_submodules=lp_submodules)


def sdk_inputs(common, prefixes, *, task, app_dir):
    return dict(stage_inputs(common, prefixes, task=task),
                sdk_scripts=provenance.digest({str(p.relative_to(app_dir)): file_digest(p)
                    for p in sorted((app_dir/"scripts/linux").glob("*"))
                    if p.is_file() and not p.is_symlink()}))
