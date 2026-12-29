"""Offline regressions for the Windows developer build receipt."""
import json
from pathlib import Path
import tempfile
import unittest
import windows_workspace as w

class Staging(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.out = Path(self.tmp.name).resolve()
        self.tag = "20261229-000000-abc123"
        self.job = self.out / "build" / self.tag
        self.stage = self.job / "stage"
        self.stage.mkdir(parents=True)
        self.dll = self.stage / "libmpv-2.dll"
        self.dll.write_bytes(b"fixture only")
        self.heads = {"mpv":"123"}
        self.r = {"state":"passed","sources":self.heads,
                  "artifacts":{"stage/libmpv-2.dll":w.digest(self.dll)}}
        w.save(self.job/"receipt.json",self.r)
        w.save(self.out/"latest.json",{"id":self.tag})

    def test_recorded_stage(self):
        self.assertEqual(w.verified(self.out,self.heads),self.job)
    def test_changed_source(self):
        with self.assertRaises(ValueError):w.verified(self.out,{"mpv":"new"})
    def test_wrong_bytes(self):
        self.dll.write_bytes(b"wrong")
        with self.assertRaises(ValueError):w.verified(self.out,self.heads)
    def test_forgotten_runtime_file(self):
        (self.stage/"foreign.dll").write_bytes(b"x")
        with self.assertRaises(ValueError):w.verified(self.out,self.heads)
    def test_partial_build_not_ready(self):
        self.r["state"]="building"
        w.save(self.job/"receipt.json",self.r)
        with self.assertRaises(ValueError):w.verified(self.out,self.heads)
    def test_invalid_pointer(self):
        w.save(self.out/"latest.json",{"id":"../invalid"})
        with self.assertRaises(ValueError):w.verified(self.out,self.heads)
    def test_escape(self):
        for rel in ("../outside",self.out.as_posix()):
            with self.subTest(rel=rel), self.assertRaises(ValueError): w.inside(self.out,rel)

if __name__=="__main__":
    unittest.main()
