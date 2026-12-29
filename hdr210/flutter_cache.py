#!/usr/bin/env python3
"""Preserve per-profile Linux Flutter CMake caches, never move other OS builds.

Caller must hold the workspace's global build lock and run pub get and
flutter build linux with the requested profile Dart define afterwards.
Flutter's .dart_tool is shared package metadata; don't relocate it: Flutter
regenerates its package/target metadata and keys AOT builds on DartDefines.
"""
from pathlib import Path
import os
import re
import tempfile

PROFILES = {"qa", "full"}


def _directory(path: Path) -> bool:
    if path.is_symlink() or (path.exists() and not path.is_dir()):
        raise RuntimeError(f"Unsafe Flutter cache path: {path}")
    return path.is_dir()


def switch_linux_profile(workspace_root: Path, app_dir: Path, profile: str, *,
                         task: str | None = None) -> None:
    if profile not in PROFILES:
        raise ValueError("Unknown Linux Flutter build profile")
    if task is not None and not re.fullmatch(r"[a-z0-9][a-z0-9._-]{0,31}", task):
        raise ValueError("Invalid Flutter cache task identifier")
    workspace_root = workspace_root.resolve(strict=True)
    app_dir = app_dir.resolve(strict=True)
    try:
        app_dir.relative_to(workspace_root)
    except ValueError as exc:
        raise RuntimeError("Flutter application must be inside the workspace") from exc
    build = app_dir / "build"
    linux_flutter = app_dir / "linux/flutter"
    _directory(build)
    _directory(app_dir / "linux")
    _directory(linux_flutter)
    marker = build / ".yu-linux-profile"
    if marker.is_symlink() or (marker.exists() and not marker.is_file()):
        raise RuntimeError(f"Invalid Flutter profile marker: {marker}")
    current = marker.read_text(encoding="utf-8").strip() if marker.is_file() else None
    if current not in PROFILES:
        current = None  # never guess the identity of a pre-existing build
    live = {"linux": build / "linux",
            "ephemeral": linux_flutter / "ephemeral"}
    def cache(which: str) -> Path:
        out = workspace_root / "out/linux-x64" / which
        if task:
            out = out / "tasks" / task
        return out / "flutter-build"

    # Fail closed on redirected caches; symlinks within the generated contents
    # are preserved, never followed or deleted.
    def validate_cache(path: Path):
        for parent in (*reversed(path.parents), path):
            if parent == workspace_root or parent.is_relative_to(workspace_root):
                _directory(parent)

    for path in live.values():
        _directory(path)
    target = cache(profile)
    validate_cache(target)
    if current == profile:
        # A prior switch may have restored only one subtree, e.g. a legacy
        # Linux build without saved ephemeral metadata. Keep the live subtree.
        for name, path in live.items():
            if _directory(target / name):
                if path.exists():
                    raise RuntimeError(f"Conflicting live and parked Linux Flutter caches: {path}")
        moves = [(target / name, path) for name, path in live.items()
                 if (target / name).exists()]
    else:
        parking = cache(current) if current else None
        if parking:
            validate_cache(parking)
            # If an old parked cache conflicts, preserve both and refuse to
            # overwrite; operator can archive the stale slot explicitly.
            for name, path in live.items():
                if _directory(parking / name) and path.exists():
                    raise RuntimeError(f"Conflicting Linux Flutter caches: {parking / name}")
        elif any(path.exists() for path in live.values()):
            quarantine = workspace_root / "out/linux-x64/.cache"
            validate_cache(quarantine)
            quarantine.mkdir(parents=True, exist_ok=True)
            parking = Path(tempfile.mkdtemp(prefix="flutter-unknown-", dir=quarantine))
        moves = []
        if parking:
            moves.extend((path, parking / name) for name, path in live.items()
                         if path.exists())
        for name, path in live.items():
            if _directory(target / name):
                moves.append((target / name, path))

    completed = []
    try:
        for src, dst in moves:
            dst.parent.mkdir(parents=True, exist_ok=True)
            if dst.exists() or dst.is_symlink():
                raise RuntimeError(f"Refusing to overwrite Flutter cache: {dst}")
            src.rename(dst)
            completed.append((src, dst))
        build.mkdir(parents=True, exist_ok=True)
        # Preserve old marker until every filesystem move succeeds.
        with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=build,
                                         prefix=".yu-linux-profile-", delete=False) as f:
            f.write(profile + "\n")
            tmp = Path(f.name)
        try:
            os.replace(tmp, marker)
        finally:
            tmp.unlink(missing_ok=True)
    except BaseException:
        for src, dst in reversed(completed):
            dst.rename(src)
        raise
