"""Contract checks for the isolated Windows 2.7 / libplacebo 7.420 profile."""
from copy import deepcopy
from pathlib import Path
from tempfile import TemporaryDirectory
import json
import unittest
from unittest.mock import patch

from dual_artifacts import MASTER, publish_manifest, sha, verified_manifest, windows_sdk_placebo
from windows_sdk_420 import PLACEBO, PROFILE, read, validate_engine, verify_runtime


class WindowsSdk420Tests(unittest.TestCase):
    def setUp(self):
        self.profile = read(PROFILE)
        self.placebo = read(PLACEBO)
        self.engine = {
            "schema": 1,
            "client_api": "2.7",
            "repositories": {"mpv-src": "a" * 40, "hdr210-gpu": "b" * 40},
            "windows": {"fly_label_patch_sha256": "c" * 64, "runtime_dependencies": {
                "libplacebo": {"version": "7.420.0", "git_commit": self.placebo["commit"],
                              "dll": "libplacebo-420.dll"},
                "ffmpeg": self.profile["ffmpeg"],
            }},
        }

    def test_matching_engine_and_default_unchanged(self):
        validate_engine(self.engine, self.profile, self.placebo)
        self.assertEqual(MASTER["client_api"], "2.6")
        self.assertNotIn("runtime_dependencies", MASTER["windows"])

    def test_api_and_runtime_mismatch(self):
        for section, value in (("client_api", "2.6"), ("schema", 9)):
            with self.subTest(section=section), self.assertRaisesRegex(RuntimeError, "2.7"):
                validate_engine(dict(self.engine, **{section: value}), self.profile, self.placebo)
        previous = deepcopy(self.engine)
        previous["windows"]["runtime_dependencies"]["libplacebo"]["dll"] = "libplacebo-387.dll"
        with self.assertRaisesRegex(RuntimeError, "7.420 profile"):
            validate_engine(previous, self.profile, self.placebo)

    def test_manifest_requires_exact_app_lock_bytes(self):
        with TemporaryDirectory() as folder:
            root = Path(folder) / "sdk"
            root.mkdir()
            lock = Path(folder) / "app-lock.json"
            source = json.dumps(self.engine, indent=2)
            lock.write_bytes(source.encode())
            publish_manifest(root, engine=self.engine["repositories"], engine_lock_sha256=sha(lock),
                             client_api="2.7")
            self.assertEqual(verified_manifest(root, lock)["client_api"], "2.7")
            lock.write_bytes(source.encode() + b"\n")
            with self.assertRaisesRegex(RuntimeError, "engine lock mismatch"):
                verified_manifest(root, lock)

    def test_native_probe_rejects_mixed_dlls_and_wrong_consumer(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            bin_dir = root / "bin"
            bin_dir.mkdir()
            (bin_dir / "libplacebo-420.dll").touch()
            pins = self.engine["windows"]
            meta = {"libplacebo": ["libplacebo-420.dll"], "consumer": "flynarwhal",
                    "backend": "d3d11", "runtime_dependencies": pins["runtime_dependencies"],
                    "patch_sha256": pins["fly_label_patch_sha256"]}
            self.assertEqual(windows_sdk_placebo(root, meta, self.engine), "libplacebo-420.dll")
            with self.assertRaisesRegex(RuntimeError, "consumer or app patch"):
                windows_sdk_placebo(root, dict(meta, consumer="generic"), self.engine)
            with self.assertRaisesRegex(RuntimeError, "runtime pin mismatch"):
                windows_sdk_placebo(root, dict(meta, libplacebo="libplacebo-420.dll"), self.engine)
            (bin_dir / "libplacebo-387.dll").touch()
            with self.assertRaisesRegex(RuntimeError, "Unexpected libplacebo ABI"):
                windows_sdk_placebo(root, meta, self.engine)

    def test_prepared_runtime_rejects_previous_or_mixed_imports(self):
        with TemporaryDirectory() as folder:
            root = Path(folder)
            bin_dir = root / "bin"
            bin_dir.mkdir()
            (bin_dir / "libplacebo-420.dll").touch()
            (bin_dir / "avfilter-12.dll").touch()
            with patch("windows_sdk_420.output", side_effect=["7.420.0\n12.1.102", "ffmpeg version n9.0.2 test"]), \
                    patch("windows_sdk_420.import_libraries", return_value={"libplacebo-387.dll"}):
                with self.assertRaisesRegex(RuntimeError, "FFmpeg is not linked exclusively"):
                    verify_runtime(root, self.profile, self.placebo, {"PKG_CONFIG": "pkgconf"})

            (bin_dir / "libplacebo-387.dll").touch()
            with self.assertRaisesRegex(RuntimeError, "Expected only"):
                verify_runtime(root, self.profile, self.placebo, {})


if __name__ == "__main__":
    unittest.main()
