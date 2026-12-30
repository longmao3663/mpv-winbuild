"""Unit tests for worker-manifest.json generation and strict verification (P1-01)."""
import json
import os
from pathlib import Path
import tempfile
import unittest

from windows_sdk_contract import CORE, NOTICES, REPOSITORIES, digest
from worker_manifest import (
    GUARDIAN_EXE_NAME,
    WORKER_EXE_NAME,
    WORKER_MANIFEST_FILENAME,
    create_worker_manifest_from_sdk,
    generate_worker_manifest,
    is_system_dll,
    validate_safe_relpath,
    verify_worker_manifest,
)

FAKE_PE_X64 = b"MZ" + b"\0" * 58 + b"\x40\0\0\0PE\0\0\x64\x86"


class WorkerManifestTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name).resolve() / "app"
        self.root.mkdir()
        self.sources = {repo: f"{i + 1:01x}" * 40 for i, repo in enumerate(sorted(REPOSITORIES))}
        self._write(WORKER_EXE_NAME, FAKE_PE_X64 + b"worker")
        self._write(GUARDIAN_EXE_NAME, FAKE_PE_X64 + b"guardian")
        for dll in CORE:
            self._write(dll, FAKE_PE_X64 + dll.encode("ascii"))
        for notice in NOTICES:
            self._write(f"licenses/{notice}", f"license-{notice}".encode("utf-8"))

    def _write(self, rel: str, data: bytes) -> Path:
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_bytes(data)
        return p

    def _generate(self, **kwargs):
        out = self.root / WORKER_MANIFEST_FILENAME
        return generate_worker_manifest(
            app_root=self.root,
            build_id="mpv-winbuild-p1-test",
            sources=self.sources,
            output_path=out,
            **kwargs,
        )

    def test_generate_and_verify_roundtrip(self):
        manifest, sha = self._generate()
        self.assertEqual(manifest["schema"], 1)
        self.assertEqual(manifest["kind"], "yu-player-worker-manifest")
        self.assertEqual(manifest["protocol_major"], 1)
        self.assertEqual(manifest["protocol_minor"], 0)
        verified = verify_worker_manifest(self.root, expected_manifest_sha256=sha)
        self.assertEqual(verified["build_id"], "mpv-winbuild-p1-test")
        self.assertEqual(set(verified["shared_dlls"]), CORE)
        self.assertEqual(set(verified["licenses"]), NOTICES)

    def test_system_dll_exclusion(self):
        self.assertTrue(is_system_dll("d3dcompiler_47.dll"))
        self.assertTrue(is_system_dll("D3DCompiler_47.DLL"))
        self.assertTrue(is_system_dll("api-ms-win-crt-runtime-l1-1-0.dll"))
        self.assertTrue(is_system_dll("ext-ms-win-kernel32-package-l1-1-0.dll"))
        self.assertFalse(is_system_dll("libmpv-2.dll"))
        # System DLL sitting beside app does not get pinned or trigger extra-DLL error.
        self._write("d3dcompiler_47.dll", FAKE_PE_X64)
        self._write("api-ms-win-core-file-l1-1-0.dll", FAKE_PE_X64)
        manifest, sha = self._generate()
        self.assertNotIn("d3dcompiler_47.dll", manifest["shared_dlls"])
        verify_worker_manifest(self.root, expected_manifest_sha256=sha)

    def test_recursive_import_scanner(self):
        self._write("extra-dep.dll", FAKE_PE_X64 + b"extra")
        self._write("leaf-dep.dll", FAKE_PE_X64 + b"leaf")
        imports = {
            WORKER_EXE_NAME: ["libmpv-2.dll", "extra-dep.dll", "api-ms-win-crt-stdio-l1-1-0.dll"],
            "extra-dep.dll": ["leaf-dep.dll", "d3dcompiler_47.dll"],
        }
        manifest, sha = self._generate(import_scanner=lambda p: imports.get(p.name, []))
        self.assertIn("extra-dep.dll", manifest["shared_dlls"])
        self.assertIn("leaf-dep.dll", manifest["shared_dlls"])
        verify_worker_manifest(self.root, expected_manifest_sha256=sha)

    def test_missing_imported_dll_rejected(self):
        with self.assertRaises(ValueError):
            self._generate(import_scanner=lambda p: ["missing-foo.dll"] if p.name == WORKER_EXE_NAME else [])

    def test_tampered_worker_and_dll_rejected(self):
        _, sha = self._generate()
        self._write(WORKER_EXE_NAME, FAKE_PE_X64 + b"tampered")
        with self.assertRaises(ValueError):
            verify_worker_manifest(self.root, expected_manifest_sha256=sha)
        self._write(WORKER_EXE_NAME, FAKE_PE_X64 + b"worker")
        self._write("libmpv-2.dll", FAKE_PE_X64 + b"tampered")
        with self.assertRaises(ValueError):
            verify_worker_manifest(self.root, expected_manifest_sha256=sha)

    def test_missing_guardian_rejected(self):
        (self.root / GUARDIAN_EXE_NAME).unlink()
        with self.assertRaises(ValueError):
            self._generate()

    def test_extra_unmanifested_dll_rejected(self):
        _, sha = self._generate()
        self._write("rogue.dll", FAKE_PE_X64 + b"rogue")
        with self.assertRaises(ValueError):
            verify_worker_manifest(self.root, expected_manifest_sha256=sha)

    def test_path_traversal_and_absolute_paths_rejected(self):
        for bad in ("../mpv.exe", "sub/../mpv.exe", "/usr/bin/mpv", "C:\\mpv.exe", "a\\b.dll", ".hidden", "nul.dll", ""):
            with self.assertRaises(ValueError, msg=f"Should reject {bad!r}"):
                validate_safe_relpath(bad)
        manifest, _ = self._generate()
        manifest["worker_exe"]["path"] = "../mpv.exe"
        (self.root / WORKER_MANIFEST_FILENAME).write_text(json.dumps(manifest), encoding="utf-8")
        with self.assertRaises(ValueError):
            verify_worker_manifest(self.root)

    def test_symlink_rejected(self):
        if not hasattr(os, "symlink"):
            self.skipTest("symlink unavailable")
        outside = Path(self.tmp.name).resolve() / "outside.dll"
        outside.write_bytes(FAKE_PE_X64 + b"outside")
        (self.root / "libmpv-2.dll").unlink()
        os.symlink(outside, self.root / "libmpv-2.dll")
        with self.assertRaises(ValueError):
            self._generate()

    def test_casefold_collision_in_manifest_rejected(self):
        manifest, _ = self._generate()
        manifest["shared_dlls"]["LIBMPV-2.DLL"] = manifest["shared_dlls"]["libmpv-2.dll"]
        (self.root / WORKER_MANIFEST_FILENAME).write_text(json.dumps(manifest), encoding="utf-8")
        with self.assertRaises(ValueError):
            verify_worker_manifest(self.root)

    def test_protocol_version_mismatch_rejected(self):
        self._generate(protocol_major=1, protocol_minor=0)
        with self.assertRaises(ValueError):
            verify_worker_manifest(self.root, expected_protocol_major=2, expected_protocol_minor=0)
        with self.assertRaises(ValueError):
            verify_worker_manifest(self.root, expected_protocol_major=1, expected_protocol_minor=1)

    def test_incomplete_sources_and_missing_license_rejected(self):
        bad_sources = dict(self.sources)
        bad_sources.pop("mpv")
        with self.assertRaises(ValueError):
            generate_worker_manifest(
                app_root=self.root,
                build_id="bad",
                sources=bad_sources,
            )
        (self.root / "licenses/CB1").unlink()
        with self.assertRaises(ValueError):
            self._generate()

    def test_no_path_fallback_for_worker_exe(self):
        # Even if a fake mpv.exe exists on PATH, removing app_root/mpv.exe must fail.
        bin_dir = Path(self.tmp.name).resolve() / "fakebin"
        bin_dir.mkdir()
        (bin_dir / WORKER_EXE_NAME).write_bytes(FAKE_PE_X64)
        old_path = os.environ.get("PATH", "")
        os.environ["PATH"] = f"{bin_dir}{os.pathsep}{old_path}"
        try:
            (self.root / WORKER_EXE_NAME).unlink()
            with self.assertRaises(ValueError):
                self._generate()
        finally:
            os.environ["PATH"] = old_path

    def test_generate_from_sdk_compat(self):
        sdk = Path(self.tmp.name).resolve() / "sdk"
        sdk.mkdir()
        (sdk / "manifest.json").write_text(
            json.dumps({"schema": 1, "profile": "qa", "sources": self.sources}),
            encoding="utf-8",
        )
        manifest, sha = create_worker_manifest_from_sdk(
            sdk_dir=sdk, app_root=self.root, build_id="sdk-compat-001"
        )
        self.assertEqual(manifest["sources"], self.sources)
        self.assertEqual(digest(self.root / WORKER_MANIFEST_FILENAME), sha)
        verify_worker_manifest(self.root, expected_manifest_sha256=sha)

    def _setup_bluray_runtime(self) -> dict:
        self._write("runtime/java/bin/server/jvm.dll", FAKE_PE_X64 + b"jvm")
        self._write("runtime/java/bin/java.exe", FAKE_PE_X64 + b"java")
        self._write("runtime/bluray/libbluray-j2se-1.5.2.jar", b"PK\x03\x04j2se-payload-0123456789")
        self._write("runtime/bluray/libbluray-awt-j2se-1.5.2.jar", b"PK\x03\x04awt-payload-0123456789")
        self._write("licenses/OpenJDK-JRE", b"OpenJDK GPLv2+CE")
        return {
            "libbluray_version": "1.5.2",
            "java_home": "runtime/java",
            "java_source": "adoptium-temurin-jre-x64",
            "java_version": "17.0.14",
            "java_arch": "x64",
            "license_notice": "licenses/OpenJDK-JRE",
            "java_files": {
                "runtime/java/bin/server/jvm.dll": digest(self.root / "runtime/java/bin/server/jvm.dll"),
                "runtime/java/bin/java.exe": digest(self.root / "runtime/java/bin/java.exe"),
            },
            "bluray_jars": {
                "runtime/bluray/libbluray-j2se-1.5.2.jar": digest(self.root / "runtime/bluray/libbluray-j2se-1.5.2.jar"),
                "runtime/bluray/libbluray-awt-j2se-1.5.2.jar": digest(self.root / "runtime/bluray/libbluray-awt-j2se-1.5.2.jar"),
            },
        }

    def test_bluray_runtime_manifest_roundtrip(self):
        br_rt = self._setup_bluray_runtime()
        manifest, sha = self._generate(bluray_runtime=br_rt)
        self.assertIn("bluray_runtime", manifest)
        verified = verify_worker_manifest(self.root, expected_manifest_sha256=sha)
        self.assertEqual(verified["bluray_runtime"]["libbluray_version"], "1.5.2")

    def test_bluray_runtime_missing_awt_jar_rejected(self):
        br_rt = self._setup_bluray_runtime()
        br_rt["bluray_jars"].pop("runtime/bluray/libbluray-awt-j2se-1.5.2.jar")
        with self.assertRaises(ValueError):
            self._generate(bluray_runtime=br_rt)

    def test_bluray_runtime_tampered_jar_rejected(self):
        br_rt = self._setup_bluray_runtime()
        _, sha = self._generate(bluray_runtime=br_rt)
        self._write("runtime/bluray/libbluray-j2se-1.5.2.jar", b"PK\x03\x04TAMPERED-0123456789")
        with self.assertRaises(ValueError):
            verify_worker_manifest(self.root, expected_manifest_sha256=sha)

    def test_bluray_runtime_missing_jvm_rejected(self):
        br_rt = self._setup_bluray_runtime()
        (self.root / "runtime/java/bin/server/jvm.dll").unlink()
        with self.assertRaises(ValueError):
            self._generate(bluray_runtime=br_rt)

    def test_manifest_written_bytes_exact_lf_sha256_parity(self):
        # REV-002 / REV-038: declared manifest SHA256 MUST match raw on-disk bytes (no CRLF rewrite).
        manifest, sha = self._generate()
        raw = (self.root / "worker-manifest.json").read_bytes()
        self.assertNotIn(b"\r\n", raw)
        import hashlib
        self.assertEqual(hashlib.sha256(raw).hexdigest(), sha)
        verified = verify_worker_manifest(self.root, expected_manifest_sha256=sha)
        self.assertEqual(verified["build_id"], manifest["build_id"])

    def test_manifest_missing_exe_sha_or_wrong_type_rejected(self):
        # REV-018: missing/non-string sha256 or path must be cleanly rejected, never crash.
        import json
        self._generate()
        mpath = self.root / "worker-manifest.json"
        data = json.loads(mpath.read_bytes().decode("utf-8"))
        data["worker_exe"].pop("sha256")
        mpath.write_bytes((json.dumps(data, sort_keys=True, indent=2) + "\n").encode("utf-8"))
        with self.assertRaises(ValueError):
            verify_worker_manifest(self.root)

    def test_bluray_runtime_verified_flag_requires_evidence(self):
        # REV-033: manifest must not claim bdj_runtime_verified=true without evidence.
        br_rt = self._setup_bluray_runtime()
        br_rt["bdj_runtime_verified"] = True
        with self.assertRaises(ValueError):
            self._generate(bluray_runtime=br_rt)
        br_rt["bdj_runtime_evidence"] = {
            "jvm_loaded": True,
            "disc_menu_tested": False,
            "receipt_sha256": "a" * 64,
        }
        with self.assertRaises(ValueError):
            self._generate(bluray_runtime=br_rt)
        br_rt["bdj_runtime_evidence"]["disc_menu_tested"] = True
        manifest, sha = self._generate(bluray_runtime=br_rt)
        verified = verify_worker_manifest(self.root, expected_manifest_sha256=sha)
        self.assertTrue(verified["bluray_runtime"]["bdj_runtime_verified"])

    def test_bluray_runtime_unverified_requires_static_inventory_level(self):
        br_rt = self._setup_bluray_runtime()
        br_rt["bdj_runtime_verified"] = False
        br_rt["verification_level"] = "full_runtime_verified"
        with self.assertRaises(ValueError):
            self._generate(bluray_runtime=br_rt)
        br_rt["verification_level"] = "static_inventory_only"
        _, sha = self._generate(bluray_runtime=br_rt)
        verified = verify_worker_manifest(self.root, expected_manifest_sha256=sha)
        self.assertFalse(verified["bluray_runtime"]["bdj_runtime_verified"])
        self.assertTrue(verified["bluray_runtime"]["static_inventory_verified"])


if __name__ == "__main__":
    unittest.main()
