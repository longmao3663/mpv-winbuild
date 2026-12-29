import json
from pathlib import Path
import tempfile
import unittest
from windows_dependencies import MANIFEST, PACKS, relocate_pc, sha, verify


class Imported(unittest.TestCase):
    def setUp(self):
        tmp=tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base=Path(tmp.name).resolve()
        for name in PACKS:
            (self.base/name).mkdir()
        self.lib=self.base/PACKS[0]/"a.lib"
        self.lib.write_bytes(b"a")
        (self.base/MANIFEST).write_text(json.dumps({"schema":1,"packs":list(PACKS),"files":{self.lib.relative_to(self.base).as_posix():sha(self.lib)}}))
    def test_known_snapshot(self):
        self.assertEqual(verify(self.base)["files"],1)
    def test_changed_file(self):
        self.lib.write_bytes(b"other")
        with self.assertRaises(ValueError): verify(self.base)
    def test_missing_file(self):
        self.lib.unlink()
        with self.assertRaises(ValueError): verify(self.base)
    def test_extra_file(self):
        (self.lib.parent/"alien.lib").write_bytes(b"other")
        with self.assertRaises(ValueError): verify(self.base)
    def test_relocate_every_flag(self):
        name=Path("ucrt64/lib/pkgconfig/libav.pc")
        old=(self.base/"ucrt64").as_posix()
        raw=f"prefix={old}\r\nlibdir={old}/lib\r\nLibs.private: -L{old}/lib -lav\r\n".encode()
        result=relocate_pc(raw,self.base,name)
        self.assertNotIn(old.encode(),result)
        self.assertEqual(result.count(b"${pcfiledir}/../.."),3)
        self.assertEqual(result.count(b"\r\n"),3)
    def test_foreign_references_are_not_relabelled(self):
        with self.assertRaises(ValueError):
            relocate_pc(f"Libs: -L{self.base.as_posix()}/some-other-private/path/lib".encode(),self.base,Path("ucrt64/lib/pkgconfig/bad.pc"))
if __name__=="__main__": unittest.main()
