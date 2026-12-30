"""Generate and strictly verify Windows x64 worker-manifest.json (P1-contract-v1 §4)."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import stat
import subprocess
import sys
from typing import Callable, Mapping

from windows_sdk_contract import (
    CORE,
    NOTICES,
    REPOSITORIES,
    clean_entry,
    digest,
    pe_x64,
    require,
)

WORKER_MANIFEST_SCHEMA = 1
WORKER_MANIFEST_KIND = "yu-player-worker-manifest"
WORKER_MANIFEST_PLATFORM = "windows-x64"
WORKER_PROTOCOL_MAJOR = 1
WORKER_PROTOCOL_MINOR = 0
WORKER_EXE_NAME = "mpv.exe"
GUARDIAN_EXE_NAME = "yu-display-guardian.exe"
WORKER_MANIFEST_FILENAME = "worker-manifest.json"

_RESERVED_WIN_NAMES = re.compile(r"^(?:con|prn|aux|nul|com[1-9]|lpt[1-9])$", re.IGNORECASE)
_SAFE_PART = re.compile(r"^[A-Za-z0-9_.+-]+$")
_SHA256_RE = re.compile(r"^[a-f0-9]{64}$")
_SHA1_RE = re.compile(r"^[a-f0-9]{40}$")
_DLL_IMPORT_RE = re.compile(r"^\s*DLL Name:\s*(.+?)\s*$", re.MULTILINE | re.IGNORECASE)


def is_system_dll(name: str) -> bool:
    """Return True for OS-provided DLLs excluded from app-root manifest pinning."""
    key = name.casefold()
    return (
        key == "d3dcompiler_47.dll"
        or key.startswith("api-ms-win-")
        or key.startswith("ext-ms-win-")
    )


def validate_safe_relpath(rel: str) -> str:
    """Validate a POSIX-style relative manifest path; forbid traversal/abs/reserved."""
    require(isinstance(rel, str) and bool(rel), f"Empty or non-string relative path: {rel!r}")
    require("\\" not in rel and ":" not in rel and not rel.startswith("/"),
            f"Non-relative or backslash path forbidden: {rel}")
    parts = rel.split("/")
    for part in parts:
        require(
            part not in ("", ".", "..")
            and bool(_SAFE_PART.fullmatch(part))
            and not part.startswith(".")
            and not part.endswith(".")
            and not _RESERVED_WIN_NAMES.fullmatch(part.split(".")[0]),
            f"Unsafe manifest path segment: {rel}",
        )
    return rel


def validate_single_filename(name: str) -> str:
    """Validate a single basename (no directory separators)."""
    validated = validate_safe_relpath(name)
    require("/" not in validated, f"Expected single filename without '/', got: {name}")
    return validated


def _check_unique_casefold(seen: set[str], rel: str) -> None:
    key = rel.casefold()
    require(key not in seen, f"Case-fold collision in manifest/bundle: {rel}")
    seen.add(key)


def _check_no_redirect_in_root(root: Path, rel: str) -> Path:
    """Walk every path segment under root to reject symlinks and reparse points."""
    validate_safe_relpath(rel)
    cur = root
    for part in rel.split("/"):
        cur = cur / part
        require(cur.exists() or cur.is_symlink(), f"Missing manifest entry: {rel}")
        clean_entry(cur)
    return cur


def _validate_sources(sources: Mapping[str, str]) -> dict[str, str]:
    require(isinstance(sources, Mapping), "sources must be a mapping")
    require(set(sources) == REPOSITORIES,
            f"sources must contain exact 8 repositories, got {sorted(sources)}")
    out: dict[str, str] = {}
    for repo in sorted(REPOSITORIES):
        rev = sources[repo]
        require(isinstance(rev, str) and bool(_SHA1_RE.fullmatch(rev)),
                f"Invalid 40-hex commit SHA for {repo}: {rev!r}")
        out[repo] = rev
    return out


def scan_pe_imports_with_objdump(objdump: Path, binary: Path) -> list[str]:
    """Extract imported DLL names from a PE binary using objdump -p."""
    trace = subprocess.check_output([str(objdump), "-p", str(binary)], text=True, errors="replace")
    return [m.strip() for m in _DLL_IMPORT_RE.findall(trace)]


def collect_recursive_dlls(
    app_root: Path,
    seeds: list[str],
    *,
    import_scanner: Callable[[Path], list[str]],
    system_dir: Path | None = None,
) -> list[str]:
    """Recursively collect non-system DLLs imported by seeds inside app_root."""
    seen_casefold: set[str] = set()
    collected: list[str] = []
    available: dict[str, str] = {}
    for entry in app_root.iterdir():
        if entry.is_file() and entry.suffix.casefold() == ".dll":
            clean_entry(entry)
            _check_unique_casefold(set(available), entry.name)
            available[entry.name.casefold()] = entry.name

    pending = list(seeds)
    visited: set[str] = set()
    while pending:
        rel = pending.pop(0)
        key = rel.casefold()
        if key in visited:
            continue
        visited.add(key)
        target = _check_no_redirect_in_root(app_root, rel)
        for dll in import_scanner(target):
            validate_single_filename(dll)
            if is_system_dll(dll):
                continue
            dll_key = dll.casefold()
            if dll_key in available:
                canonical = available[dll_key]
                if dll_key not in seen_casefold:
                    seen_casefold.add(dll_key)
                    collected.append(canonical)
                    pending.append(canonical)
            elif system_dir is not None and (system_dir / dll).exists():
                continue
            else:
                raise ValueError(f"Missing non-system DLL dependency '{dll}' required by '{rel}'")
    return sorted(collected)


def _validate_bluray_runtime(
    root: Path,
    br_rt: dict,
    seen_entries: set[str],
    *,
    check_pe: bool,
) -> dict:
    """Strictly validate optional P3 `bluray_runtime` section (P3-contract-v1 §3.3)."""
    require(isinstance(br_rt, dict), "bluray_runtime must be a JSON object")
    ver = br_rt.get("libbluray_version")
    require(isinstance(ver, str) and bool(ver.strip()), "bluray_runtime.libbluray_version required")
    java_home = br_rt.get("java_home")
    require(java_home == "runtime/java",
            f"bluray_runtime.java_home must be 'runtime/java', got {java_home!r}")
    for key in ("java_source", "java_version", "license_notice"):
        val = br_rt.get(key)
        require(isinstance(val, str) and bool(val.strip()), f"bluray_runtime.{key} required")
    require(br_rt.get("java_arch") == "x64", "bluray_runtime.java_arch must be 'x64'")

    lic_rel = validate_safe_relpath(br_rt["license_notice"])
    lic_path = _check_no_redirect_in_root(root, lic_rel)
    require(lic_path.is_file() and lic_path.stat().st_size > 0,
            f"bluray_runtime license_notice missing or empty: {lic_rel}")

    java_files = br_rt.get("java_files")
    require(isinstance(java_files, dict) and bool(java_files),
            "bluray_runtime.java_files must be a nonempty mapping")
    jvm_rel = "runtime/java/bin/server/jvm.dll"
    require(jvm_rel in java_files, f"bluray_runtime.java_files missing {jvm_rel}")
    for rel, expected_sha in java_files.items():
        validate_safe_relpath(rel)
        require(rel.startswith("runtime/java/"), f"java_files entry outside runtime/java/: {rel}")
        require(isinstance(expected_sha, str) and bool(_SHA256_RE.fullmatch(expected_sha)),
                f"Invalid SHA256 for {rel}")
        _check_unique_casefold(seen_entries, rel)
        target = _check_no_redirect_in_root(root, rel)
        require(target.is_file() and target.stat().st_size > 0, f"Invalid java runtime file: {rel}")
        if check_pe and rel.casefold().endswith((".dll", ".exe")):
            pe_x64(target)
        require(digest(target) == expected_sha, f"SHA256 mismatch for {rel}")

    bluray_jars = br_rt.get("bluray_jars")
    require(isinstance(bluray_jars, dict), "bluray_runtime.bluray_jars must be a mapping")
    required_j2se = f"runtime/bluray/libbluray-j2se-{ver}.jar"
    required_awt = f"runtime/bluray/libbluray-awt-j2se-{ver}.jar"
    require(required_j2se in bluray_jars, f"Missing main BD-J JAR in manifest: {required_j2se}")
    require(required_awt in bluray_jars, f"Missing paired BD-J AWT JAR in manifest: {required_awt}")
    for rel, expected_sha in bluray_jars.items():
        validate_safe_relpath(rel)
        require(rel.startswith("runtime/bluray/"), f"bluray_jars entry outside runtime/bluray/: {rel}")
        require(isinstance(expected_sha, str) and bool(_SHA256_RE.fullmatch(expected_sha)),
                f"Invalid SHA256 for {rel}")
        _check_unique_casefold(seen_entries, rel)
        target = _check_no_redirect_in_root(root, rel)
        require(target.is_file() and target.stat().st_size > 0, f"Invalid BD-J JAR file: {rel}")
        require(digest(target) == expected_sha, f"SHA256 mismatch for {rel}")

    # REV-033: separate static file inventory verification from live BD-J runtime proof.
    static_inv = br_rt.get("static_inventory_verified", True)
    require(isinstance(static_inv, bool) and static_inv,
            "bluray_runtime.static_inventory_verified must be true when bluray_runtime is present")
    rt_verified = br_rt.get("bdj_runtime_verified", False)
    require(isinstance(rt_verified, bool), "bluray_runtime.bdj_runtime_verified must be boolean")
    if rt_verified:
        ev = br_rt.get("bdj_runtime_evidence")
        require(isinstance(ev, dict),
                "bluray_runtime.bdj_runtime_verified=true requires bdj_runtime_evidence object")
        require(ev.get("jvm_loaded") is True and ev.get("disc_menu_tested") is True,
                "bdj_runtime_evidence requires jvm_loaded=true and disc_menu_tested=true")
        rec_sha = ev.get("receipt_sha256")
        require(isinstance(rec_sha, str) and bool(_SHA256_RE.fullmatch(rec_sha)),
                "bdj_runtime_evidence.receipt_sha256 must be 64 lowercase hex chars")
    else:
        level = br_rt.get("verification_level", "static_inventory_only")
        require(level == "static_inventory_only",
                f"Unverified bluray_runtime must declare verification_level='static_inventory_only', got {level!r}")
    br_rt.setdefault("static_inventory_verified", True)
    br_rt.setdefault("bdj_runtime_verified", False)
    if not br_rt["bdj_runtime_verified"]:
        br_rt.setdefault("verification_level", "static_inventory_only")
    return br_rt


def generate_worker_manifest(
    *,
    app_root: str | Path,
    build_id: str,
    sources: Mapping[str, str],
    profile: str = "qa",
    protocol_major: int = WORKER_PROTOCOL_MAJOR,
    protocol_minor: int = WORKER_PROTOCOL_MINOR,
    shared_dlls: list[str] | None = None,
    license_names: list[str] | None = None,
    bluray_runtime: dict | None = None,
    output_path: str | Path | None = None,
    import_scanner: Callable[[Path], list[str]] | None = None,
    system_dir: Path | None = None,
    check_pe: bool = True,
) -> tuple[dict, str]:
    """Generate worker-manifest.json for an app runtime directory sharing DLLs (A6)."""
    root = Path(app_root).absolute()
    clean_entry(root)
    require(root.is_dir(), f"app_root is not a directory: {root}")
    require(isinstance(build_id, str) and bool(build_id.strip()), "build_id must be non-empty")
    require(profile in ("qa", "full"), f"Unsupported profile: {profile}")
    require(isinstance(protocol_major, int) and protocol_major >= 1, "Invalid protocol_major")
    require(isinstance(protocol_minor, int) and protocol_minor >= 0, "Invalid protocol_minor")

    clean_sources = _validate_sources(sources)
    worker_path = _check_no_redirect_in_root(root, WORKER_EXE_NAME)
    guardian_path = _check_no_redirect_in_root(root, GUARDIAN_EXE_NAME)
    require(worker_path.is_file() and worker_path.stat().st_size > 0, "mpv.exe must be a nonempty file")
    require(guardian_path.is_file() and guardian_path.stat().st_size > 0,
            "yu-display-guardian.exe must be a nonempty file")
    if check_pe:
        pe_x64(worker_path)
        pe_x64(guardian_path)

    # Discover or recursively resolve shared non-system DLLs.
    if shared_dlls is None:
        if import_scanner is not None:
            dll_list = collect_recursive_dlls(
                root,
                [WORKER_EXE_NAME, GUARDIAN_EXE_NAME],
                import_scanner=import_scanner,
                system_dir=system_dir,
            )
            # Ensure CORE DLLs are also included when present in app_root.
            by_fold = {d.casefold(): d for d in dll_list}
            for p in sorted(root.iterdir()):
                if p.is_file() and p.suffix.casefold() == ".dll" and not is_system_dll(p.name):
                    clean_entry(p)
                    if p.name.casefold() not in by_fold:
                        by_fold[p.name.casefold()] = p.name
            dll_list = sorted(by_fold.values())
        else:
            dll_list = []
            seen_dlls: set[str] = set()
            for p in sorted(root.iterdir()):
                if p.is_file() and p.suffix.casefold() == ".dll" and not is_system_dll(p.name):
                    clean_entry(p)
                    validate_single_filename(p.name)
                    _check_unique_casefold(seen_dlls, p.name)
                    dll_list.append(p.name)
    else:
        dll_list = list(shared_dlls)

    seen_entries: set[str] = set()
    _check_unique_casefold(seen_entries, WORKER_EXE_NAME)
    _check_unique_casefold(seen_entries, GUARDIAN_EXE_NAME)

    dll_hashes: dict[str, str] = {}
    for dll_name in sorted(dll_list):
        validate_single_filename(dll_name)
        require(not is_system_dll(dll_name), f"System DLL must not be pinned: {dll_name}")
        _check_unique_casefold(seen_entries, dll_name)
        dll_path = _check_no_redirect_in_root(root, dll_name)
        require(dll_path.is_file() and dll_path.stat().st_size > 0, f"Invalid DLL file: {dll_name}")
        if check_pe:
            pe_x64(dll_path)
        dll_hashes[dll_name] = digest(dll_path)

    missing_core = sorted(CORE - set(dll_hashes.keys()))
    require(not missing_core, f"Missing CORE shared DLLs: {missing_core}")

    lic_dir = _check_no_redirect_in_root(root, "licenses")
    require(lic_dir.is_dir(), "licenses/ directory missing in app_root")
    if license_names is None:
        lic_files = [p.name for p in sorted(lic_dir.iterdir()) if p.is_file()]
    else:
        lic_files = list(license_names)

    lic_hashes: dict[str, str] = {}
    for lic_name in sorted(lic_files):
        validate_single_filename(lic_name)
        rel_lic = f"licenses/{lic_name}"
        _check_unique_casefold(seen_entries, rel_lic)
        lic_path = _check_no_redirect_in_root(root, rel_lic)
        require(lic_path.is_file() and lic_path.stat().st_size > 0, f"Invalid license file: {rel_lic}")
        lic_hashes[lic_name] = digest(lic_path)

    missing_notices = sorted(NOTICES - set(lic_hashes.keys()))
    require(not missing_notices, f"Missing required license notices: {missing_notices}")

    manifest = {
        "schema": WORKER_MANIFEST_SCHEMA,
        "kind": WORKER_MANIFEST_KIND,
        "platform": WORKER_MANIFEST_PLATFORM,
        "profile": profile,
        "build_id": build_id,
        "protocol_major": protocol_major,
        "protocol_minor": protocol_minor,
        "worker_exe": {
            "path": WORKER_EXE_NAME,
            "sha256": digest(worker_path),
        },
        "guardian_exe": {
            "path": GUARDIAN_EXE_NAME,
            "sha256": digest(guardian_path),
        },
        "sources": clean_sources,
        "shared_dlls": dll_hashes,
        "licenses": lic_hashes,
    }
    if bluray_runtime is not None:
        manifest["bluray_runtime"] = _validate_bluray_runtime(
            root, bluray_runtime, seen_entries, check_pe=check_pe
        )

    encoded = json.dumps(manifest, sort_keys=True, indent=2) + "\n"
    encoded_bytes = encoded.encode("utf-8")
    manifest_sha = hashlib.sha256(encoded_bytes).hexdigest()

    if output_path is not None:
        out = Path(output_path).absolute()
        tmp = out.with_suffix(out.suffix + ".tmp")
        # REV-038: write exact LF UTF-8 bytes in binary mode so Windows never
        # rewrites line endings to CRLF and disk SHA256 always equals manifest_sha.
        tmp.write_bytes(encoded_bytes)
        os.replace(tmp, out)
        written_sha = digest(out)
        require(written_sha == manifest_sha,
                f"worker-manifest.json on-disk SHA256 mismatch: wrote {written_sha}, expected {manifest_sha}")

    return manifest, manifest_sha


def verify_worker_manifest(
    app_root: str | Path,
    *,
    manifest_path: str | Path | None = None,
    expected_manifest_sha256: str | None = None,
    expected_protocol_major: int = WORKER_PROTOCOL_MAJOR,
    expected_protocol_minor: int = WORKER_PROTOCOL_MINOR,
    check_pe: bool = True,
    require_no_extra_dlls: bool = True,
) -> dict:
    """Strictly verify worker-manifest.json and every referenced runtime file."""
    root = Path(app_root).absolute()
    clean_entry(root)
    require(root.is_dir(), f"app_root is not a directory: {root}")

    mpath = Path(manifest_path).absolute() if manifest_path else root / WORKER_MANIFEST_FILENAME
    clean_entry(mpath)
    require(mpath.is_file(), f"Missing worker manifest: {mpath}")

    if expected_manifest_sha256 is not None:
        require(bool(_SHA256_RE.fullmatch(expected_manifest_sha256)),
                "expected_manifest_sha256 must be 64 lowercase hex chars")
        require(digest(mpath) == expected_manifest_sha256, "worker-manifest.json SHA256 mismatch")

    data = json.loads(mpath.read_bytes().decode("utf-8"))
    require(isinstance(data, dict), "worker-manifest.json must be a JSON object")
    require(data.get("schema") == WORKER_MANIFEST_SCHEMA, "Unsupported worker manifest schema")
    require(data.get("kind") == WORKER_MANIFEST_KIND, "Unexpected worker manifest kind")
    require(data.get("platform") == WORKER_MANIFEST_PLATFORM, "Unexpected worker manifest platform")
    require(data.get("profile") in ("qa", "full"), "Unsupported worker manifest profile")
    require(isinstance(data.get("build_id"), str) and bool(data["build_id"].strip()),
            "Missing build_id in worker manifest")

    proto_major = data.get("protocol_major")
    proto_minor = data.get("protocol_minor")
    require(isinstance(proto_major, int) and isinstance(proto_minor, int),
            "protocol_major/protocol_minor must be integers")
    require(proto_major == expected_protocol_major,
            f"Incompatible protocol_major: got {proto_major}, expected {expected_protocol_major}")
    require(proto_minor >= expected_protocol_minor,
            f"Incompatible protocol_minor: got {proto_minor}, need >= {expected_protocol_minor}")

    _validate_sources(data.get("sources"))

    seen_entries: set[str] = set()

    def verify_exe_entry(field: str, expected_name: str) -> None:
        entry = data.get(field)
        require(isinstance(entry, dict), f"Missing {field} object")
        rel = entry.get("path")
        expected_sha = entry.get("sha256")
        validate_single_filename(rel)
        require(rel == expected_name, f"{field}.path must be '{expected_name}', got {rel!r}")
        require(isinstance(expected_sha, str) and bool(_SHA256_RE.fullmatch(expected_sha)),
                f"Invalid SHA256 for {field}")
        _check_unique_casefold(seen_entries, rel)
        target = _check_no_redirect_in_root(root, rel)
        require(target.is_file() and target.stat().st_size > 0, f"{field} not a regular nonempty file")
        if check_pe:
            pe_x64(target)
        require(digest(target) == expected_sha, f"SHA256 mismatch for {rel}")

    verify_exe_entry("worker_exe", WORKER_EXE_NAME)
    verify_exe_entry("guardian_exe", GUARDIAN_EXE_NAME)

    shared_dlls = data.get("shared_dlls")
    require(isinstance(shared_dlls, dict), "shared_dlls must be a JSON object")
    missing_core = sorted(CORE - set(shared_dlls.keys()))
    require(not missing_core, f"Missing CORE DLLs in manifest: {missing_core}")
    for dll_name, expected_sha in shared_dlls.items():
        validate_single_filename(dll_name)
        require(not is_system_dll(dll_name), f"System DLL must not appear in shared_dlls: {dll_name}")
        require(isinstance(expected_sha, str) and bool(_SHA256_RE.fullmatch(expected_sha)),
                f"Invalid SHA256 for DLL {dll_name}")
        _check_unique_casefold(seen_entries, dll_name)
        target = _check_no_redirect_in_root(root, dll_name)
        require(target.is_file() and target.stat().st_size > 0, f"DLL not a regular nonempty file: {dll_name}")
        if check_pe:
            pe_x64(target)
        require(digest(target) == expected_sha, f"SHA256 mismatch for DLL {dll_name}")

    # Detect case-fold collisions and unmanifested extra non-system DLLs in app_root.
    disk_seen: set[str] = set()
    for p in root.iterdir():
        clean_entry(p)
        _check_unique_casefold(disk_seen, p.name)
        if require_no_extra_dlls and p.is_file() and p.suffix.casefold() == ".dll":
            if not is_system_dll(p.name):
                require(p.name in shared_dlls, f"Unmanifested non-system DLL in app_root: {p.name}")

    licenses = data.get("licenses")
    require(isinstance(licenses, dict), "licenses must be a JSON object")
    missing_notices = sorted(NOTICES - set(licenses.keys()))
    require(not missing_notices, f"Missing required licenses in manifest: {missing_notices}")
    for lic_name, expected_sha in licenses.items():
        validate_single_filename(lic_name)
        require(isinstance(expected_sha, str) and bool(_SHA256_RE.fullmatch(expected_sha)),
                f"Invalid SHA256 for license {lic_name}")
        rel_lic = f"licenses/{lic_name}"
        _check_unique_casefold(seen_entries, rel_lic)
        target = _check_no_redirect_in_root(root, rel_lic)
        require(target.is_file() and target.stat().st_size > 0, f"License not a nonempty file: {rel_lic}")
        require(digest(target) == expected_sha, f"SHA256 mismatch for license {rel_lic}")

    # Reject redirected entries under licenses/ as well.
    lic_root = root / "licenses"
    clean_entry(lic_root)
    lic_seen: set[str] = set()
    for p in lic_root.iterdir():
        clean_entry(p)
        _check_unique_casefold(lic_seen, p.name)

    if "bluray_runtime" in data and data["bluray_runtime"] is not None:
        _validate_bluray_runtime(root, data["bluray_runtime"], seen_entries, check_pe=check_pe)

    return data


def create_worker_manifest_from_sdk(
    *,
    sdk_dir: str | Path,
    app_root: str | Path,
    build_id: str,
    objdump: str | Path | None = None,
    system_dir: Path | None = None,
    check_pe: bool = True,
) -> tuple[dict, str]:
    """Generate worker-manifest.json matching a verified windows_native_sdk directory."""
    sdk = Path(sdk_dir).absolute()
    clean_entry(sdk)
    sdk_manifest = json.loads((sdk / "manifest.json").read_text(encoding="utf-8"))
    scanner = None
    if objdump is not None:
        od = Path(objdump)
        scanner = lambda bin_path: scan_pe_imports_with_objdump(od, bin_path)
    out = Path(app_root).absolute() / WORKER_MANIFEST_FILENAME
    return generate_worker_manifest(
        app_root=app_root,
        build_id=build_id,
        sources=sdk_manifest["sources"],
        profile=sdk_manifest.get("profile", "qa"),
        output_path=out,
        import_scanner=scanner,
        system_dir=system_dir,
        check_pe=check_pe,
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="Generate or verify worker-manifest.json")
    sub = parser.add_subparsers(dest="command", required=True)

    ver = sub.add_parser("verify")
    ver.add_argument("app_root")
    ver.add_argument("--manifest", default=None)
    ver.add_argument("--sha256", default=None)
    ver.add_argument("--major", type=int, default=WORKER_PROTOCOL_MAJOR)
    ver.add_argument("--minor", type=int, default=WORKER_PROTOCOL_MINOR)
    ver.add_argument("--no-pe-check", action="store_true")

    gen = sub.add_parser("generate-from-sdk")
    gen.add_argument("sdk_dir")
    gen.add_argument("app_root")
    gen.add_argument("--build-id", required=True)
    gen.add_argument("--objdump", default=None)
    gen.add_argument("--no-pe-check", action="store_true")

    args = parser.parse_args(argv)
    if args.command == "verify":
        data = verify_worker_manifest(
            args.app_root,
            manifest_path=args.manifest,
            expected_manifest_sha256=args.sha256,
            expected_protocol_major=args.major,
            expected_protocol_minor=args.minor,
            check_pe=not args.no_pe_check,
        )
        print(f"OK worker-manifest verified: build_id={data['build_id']} protocol={data['protocol_major']}.{data['protocol_minor']}")
        return 0

    manifest, sha = create_worker_manifest_from_sdk(
        sdk_dir=args.sdk_dir,
        app_root=args.app_root,
        build_id=args.build_id,
        objdump=args.objdump,
        check_pe=not args.no_pe_check,
    )
    print(json.dumps({"build_id": manifest["build_id"], "manifest_sha256": sha}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
