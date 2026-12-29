#!/usr/bin/env python3
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import os

from flutter_cache import switch_linux_profile


class FlutterCacheTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.app = self.root / "src/yuplayer"
        self.marker = self.app / "build/.yu-linux-profile"
        self.put(self.app / "build/windows/binary", "win")
        self.put(self.app / "build/android/binary", "android")
        self.put(self.app / ".dart_tool/flutter_build/abc/stamp", "shared")
        self.put(self.app / "build/linux/x64/release/engine", "qa")
        self.put(self.app / "linux/flutter/ephemeral/generated_config.cmake", "qa")
        self.put(self.marker, "qa\n")

    @staticmethod
    def put(path, content):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)

    def switch(self, profile, **kwargs):
        switch_linux_profile(self.root, self.app, profile, **kwargs)

    def untouched(self):
        self.assertEqual((self.app / "build/windows/binary").read_text(), "win")
        self.assertEqual((self.app / "build/android/binary").read_text(), "android")
        self.assertEqual((self.app / ".dart_tool/flutter_build/abc/stamp").read_text(), "shared")

    def test_round_trip_existing_legacy_build(self):
        parked = self.root / "out/linux-x64/full/flutter-build"
        self.put(parked / "linux/x64/release/engine", "full")
        self.put(parked / "windows/legacy", "keep")
        self.switch("full")
        live = self.app / "build/linux/x64/release/engine"
        ephemeral = self.app / "linux/flutter/ephemeral/generated_config.cmake"
        self.assertEqual(live.read_text(), "full")
        self.assertFalse(ephemeral.exists())
        self.put(ephemeral, "full")
        self.switch("qa")
        self.assertEqual(live.read_text(), "qa")
        self.assertEqual(ephemeral.read_text(), "qa")
        self.assertEqual((parked / "windows/legacy").read_text(), "keep")
        self.switch("qa")
        self.untouched()

    def test_unknown_never_reused(self):
        self.marker.write_text("../../invalid\n")
        self.switch("full")
        self.assertFalse((self.app / "build/linux").exists())
        files = list(self.root.glob("out/linux-x64/.cache/flutter-unknown-*/linux/x64/release/engine"))
        self.assertEqual(len(files), 1)
        self.assertEqual(files[0].read_text(), "qa")
        self.untouched()

    def test_conflict_fails_preserving_both(self):
        parked = self.root / "out/linux-x64/qa/flutter-build/linux/old"
        self.put(parked, "old")
        with self.assertRaises(RuntimeError):
            self.switch("full")
        self.assertEqual(parked.read_text(), "old")
        self.assertEqual(self.marker.read_text(), "qa\n")
        self.assertEqual((self.app / "build/linux/x64/release/engine").read_text(), "qa")

    def test_task_cache_isolation(self):
        self.switch("full", task="foo")
        self.assertTrue((self.root / "out/linux-x64/qa/tasks/foo/flutter-build/linux").is_dir())
        self.assertFalse((self.root / "out/linux-x64/qa/flutter-build/linux").exists())
        self.switch("qa", task="foo")
        self.untouched()

    def test_marker_failure_rolls_back(self):
        with patch.object(os, "replace", side_effect=OSError("fake disk failure")):
            with self.assertRaises(OSError):
                self.switch("full")
        self.assertEqual(self.marker.read_text(), "qa\n")
        self.assertEqual((self.app / "build/linux/x64/release/engine").read_text(), "qa")
        self.assertTrue((self.app / "linux/flutter/ephemeral").is_dir())
        self.untouched()


if __name__ == "__main__":
    unittest.main()
