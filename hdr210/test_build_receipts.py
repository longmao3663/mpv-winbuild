import json
from pathlib import Path
import subprocess
import tempfile
import unittest

import build_receipts as receipts
import build_provenance as provenance


class Receipts(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.paths = {}
        for name in ("libplacebo", "mpv-winbuild"):
            d = self.root / name; d.mkdir()
            self.git(d,"init","-q")
            self.git(d,"config","user.email","test@example.invalid")
            self.git(d,"config","user.name","test")
            (d/"source.c").write_text("initial")
            self.git(d,"add",".");self.git(d,"commit","-qm","initial")
            self.paths[name] = d
        self.out = self.root/"out"; self.out.mkdir()
        self.build = self.out/"build/libplacebo"
        self.prefix = self.out/"prefix/libplacebo"
        self.prefixes = {"libplacebo":self.prefix}
        self.common = {"profile":"qa","toolchain":"A"}
        self.calls = []
    def git(self,d,*args):
        return subprocess.check_output(["git","-C",str(d),*args])
    def compile(self, force=False, prefix=None):
        def callback(key,fresh):
            self.calls.append((key,fresh))
            self.build.mkdir(parents=True,exist_ok=True)
            self.prefix.mkdir(parents=True,exist_ok=True)
            (self.prefix/"libplacebo.so").write_text("built:"+key)
        receipts.build_component(self.out,"libplacebo",profile="qa",common=self.common,
              paths=self.paths,prefixes=prefix or self.prefixes,lp_submodules=[],
              build_dir=self.build,run_build=callback,force=force)
    def test_no_old_cache_certification_and_exact_reuse(self):
        self.build.mkdir(parents=True); self.prefix.mkdir(parents=True)
        (self.build/"old.o").write_text("unknown")
        (self.prefix/"libplacebo.so").write_text("unknown")
        self.compile()
        self.assertTrue(self.calls[-1][1])
        self.assertEqual(len(list((self.out/"quarantine").glob("*"))),1)
        self.compile(); self.assertEqual(len(self.calls),1)
        (self.prefix/"libplacebo.so").write_text("tampered")
        self.compile(); self.assertEqual(len(self.calls),2)
        self.assertTrue(self.calls[-1][1])
    def test_source_and_toolchain_change(self):
        self.compile()
        (self.paths["libplacebo"]/"new.c").write_bytes(b"new source")
        self.compile(); self.assertEqual(len(self.calls),2)
        self.assertNotEqual(self.calls[0][0],self.calls[1][0])
        self.common["toolchain"]="B"
        self.compile(); self.assertEqual(len(self.calls),3)
    def test_never_install_shared_prefix(self):
        original = self.root/"baseline"; original.mkdir()
        sentinel = original/"libplacebo.so";sentinel.write_text("keep baseline")
        with self.assertRaisesRegex(RuntimeError,"shared prefix"):
            self.compile(prefix={"libplacebo":original})
        self.assertEqual(sentinel.read_text(),"keep baseline")
        self.assertEqual(self.calls,[])
    def test_tamper_receipt_reject(self):
        self.compile()
        receipt = self.out/"receipts/components/libplacebo.json"
        data = json.loads(receipt.read_text());data["inputs"]["profile"]="full"
        receipt.write_text(json.dumps(data))
        with self.assertRaises(RuntimeError):
            receipts.verify_component(self.out,"libplacebo",profile="qa",common=self.common,
                paths=self.paths,prefixes=self.prefixes,lp_submodules=[])
        self.compile(); self.assertTrue(self.calls[-1][1])


if __name__ == "__main__":
    unittest.main()
