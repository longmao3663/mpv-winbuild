from pathlib import Path
import tempfile
import unittest
import windows_meson_cache as m


class PersistentGeneration(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.base=Path(self.tmp.name).resolve()
        self.root=self.base/"cache";self.root.mkdir()
        self.src=self.base/"src";self.src.mkdir()
        self.native=self.base/"native.ini";self.native.write_text("[binaries]\nc='cc'\n")
    def plan(self,opts=(),sdk="sdk",tool="tool",force=False):
        return m.plan(self.root,self.src,self.native,opts,{"hash":sdk},{"hash":tool},reconfigure=force)
    def produce(self,p):
        (p.build/"meson-private").mkdir(parents=True)
        (p.build/"meson-private/coredata.dat").write_bytes(b"core")
        (p.build/"build.ninja").write_bytes(b"ninja")
        p.prefix.mkdir()
        (p.prefix/"libplacebo.dll").write_bytes(b"dll")
        m.finish(p)
    def test_source_edit_reuses_meson_generation(self):
        a=self.plan();self.produce(a)
        (self.src/"a.c").write_bytes(b"new file")
        b=self.plan()
        self.assertEqual(a.build,b.build)
        self.assertIsNone(b.setup_args("meson"))
    def test_sdk_option_tool_and_force_new_generation(self):
        a=self.plan();self.produce(a)
        for b in (self.plan(sdk="other"),self.plan(tool="other"),self.plan(opts=["-Dfoo=true"]),self.plan(force=True)):
            self.assertTrue(b.setup_required)
            self.assertNotEqual(a.build,b.build)
        self.assertTrue((a.prefix/"libplacebo.dll").exists())
    def test_modified_build_cache_rejected(self):
        a=self.plan();self.produce(a)
        (a.build/"build.ninja").write_bytes(b"changed")
        with self.assertRaises(ValueError):self.plan()
    def test_failed_interrupted_reuse_requires_reconfigure(self):
        a=self.plan();self.produce(a)
        m.invalidate_before_build(a)
        with self.assertRaises(OSError):self.plan()
    def test_prefix_cannot_be_overridden(self):
        with self.assertRaises(ValueError):self.plan(opts=["--prefix=/other"])
    def test_native_file_change_new_generation(self):
        a=self.plan();self.produce(a)
        self.native.write_text("[binaries]\nc='other-gcc'\n")
        self.assertNotEqual(a.build,self.plan().build)
if __name__=="__main__":unittest.main()
