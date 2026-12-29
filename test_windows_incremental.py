"""Negative cases for FFmpeg's exact in-place configure cache."""
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

import windows_incremental as c

class CacheContract(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory()
        self.addCleanup(t.cleanup)
        self.root = Path(t.name).resolve()
        self.ns = c.namespace(self.root, "qa", "unit")
        self.build = self.ns/"build"
        self.build.mkdir(parents=True)
        self.source = self.root/"source"
        self.source.mkdir()
        (self.source/"configure").write_bytes(b"configure")
        self.prefix = self.ns/"prefix"
        self.deps = self.root/"deps"
        self.deps.mkdir()
        (self.deps/"codec.dll").write_bytes(b"dependency")
        self.tools = self.root/"gcc.exe"
        self.tools.write_bytes(b"compiler")
        self.env = {"PATH": self.root.as_posix(), "TOKEN": "dummy"}
        self.args = {"namespace_root": self.ns, "build": self.build,
                     "source": self.source, "prefix": self.prefix,
                     "command": ["configure", "--enable-shared"],
                     "env": self.env, "source_revisions": {"ffmpeg":"1" * 40},
                     "input_roots": {"sdk": self.deps}, "input_files":{"gcc":self.tools}}

    def fingerprint(self, **overrides):
        return c.fingerprint(**dict(self.args, **overrides))

    def test_key_repeat_and_inputs(self):
        key = self.fingerprint()
        self.assertEqual(key, self.fingerprint())
        self.assertNotEqual(key, self.fingerprint(prefix=self.ns/"different-prefix"))
        self.assertNotEqual(key, self.fingerprint(command=["configure"]))
        self.assertNotEqual(key, self.fingerprint(env=dict(self.env,TOKEN="different")))
        self.assertNotEqual(key, self.fingerprint(source_revisions={"ffmpeg":"2" * 40}))
        (self.source/"configure").write_bytes(b"new")
        self.assertNotEqual(key, self.fingerprint())

    def test_tool_and_dependency_bytes(self):
        key = self.fingerprint()
        (self.deps/"codec.dll").write_bytes(b"other")
        self.assertNotEqual(key, self.fingerprint())
        (self.deps/"codec.dll").write_bytes(b"dependency")
        self.assertEqual(key, self.fingerprint())
        self.tools.write_bytes(b"other")
        self.assertNotEqual(key, self.fingerprint())

    def test_namespace(self):
        for invalid in ("../escape", "a/b", ".", ""):
            with self.assertRaises(ValueError):
                c.namespace(self.root, "qa", invalid)
        self.assertNotEqual(self.ns, c.namespace(self.root, "full", "unit"))
        self.assertNotEqual(self.ns, c.namespace(self.root, "qa", "other"))

    def test_no_incomplete_identity(self):
        for field in ("input_roots", "input_files", "source_revisions"):
            with self.assertRaises(ValueError):
                self.fingerprint(**{field:{}})

    def make_config(self):
        for name in c.CONFIG_FILES:
            path = self.build/name
            path.parent.mkdir(exist_ok=True, parents=True)
            path.write_text("generated", encoding="utf-8")
        (self.build/"ffbuild/config.sh").write_text(
            f"source_path={self.source.as_posix()}\nprefix={self.prefix.as_posix()}\n",
            encoding="utf-8")
        (self.build/"ffbuild/config.mak").write_text(
            f"SRC_PATH={self.source.as_posix()}\nprefix={self.prefix.as_posix()}\n",
            encoding="utf-8")
        try:
            (self.build/"src").symlink_to(self.source, target_is_directory=True)
        except OSError as ex:
            self.skipTest(f"source symlink unavailable: {ex}")

    def test_seal_and_mutation(self):
        self.make_config()
        key = self.fingerprint()
        self.assertFalse(c.cache_hit(self.build,self.source,self.prefix,key))
        with c.cache_lock(self.ns):
            c.seal_config(self.build,self.source,self.prefix,key)
            self.assertTrue(c.cache_hit(self.build,self.source,self.prefix,key))
        marker = (self.build/c.MARKER).read_text()
        self.assertNotIn("TOKEN", marker)
        self.assertFalse(c.cache_hit(self.build,self.source,self.prefix,"different"))
        self.assertFalse(c.cache_hit(self.build,self.source,self.ns/"other",key))
        (self.build/"config.h").write_bytes(b"other")
        self.assertFalse(c.cache_hit(self.build,self.source,self.prefix,key))

    def test_config_wrong_prefix(self):
        self.make_config()
        with self.assertRaises(ValueError):
            c.seal_config(self.build,self.source,self.ns/"other",self.fingerprint())

    def test_missing_generated_file(self):
        self.make_config()
        (self.build/"ffbuild/config.mak").unlink()
        with self.assertRaises(OSError):
            c.seal_config(self.build,self.source,self.prefix,self.fingerprint())

    def test_reparse_input_rejected(self):
        link = self.deps/"foreign"
        try:
            link.symlink_to(self.source,target_is_directory=True)
        except OSError as ex:
            self.skipTest(f"source symlink unavailable: {ex}")
        with self.assertRaises(ValueError):
            self.fingerprint()

if __name__ == "__main__":
    unittest.main()
