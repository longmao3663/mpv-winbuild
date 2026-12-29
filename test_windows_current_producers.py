import tempfile
import unittest
from pathlib import Path
import windows_current_producers as c

class CurrentReuse(unittest.TestCase):
    def setUp(self):
        t=tempfile.TemporaryDirectory();self.addCleanup(t.cleanup)
        self.root=Path(t.name).resolve()

    def test_recipe_flags_allow_compiler_wrappers_only(self):
        old='args=(--target-os=mingw32 --cc=gcc --cxx=g++ --enable-libbluray)'
        new='args=(--target-os=mingw32 "--cc=$cc" "--cxx=$cxx" "--ld=flock gcc" --enable-libbluray)'
        self.assertEqual(c.recipe_flags(old),c.recipe_flags(new))
        self.assertNotEqual(c.recipe_flags(old),c.recipe_flags(new.replace("--enable-libbluray","--disable-libbluray")))

    def test_exact_prefix_rewrites(self):
        old={n:self.root/"old"/n for n in c.NAMES}
        dest={n:self.root/"new"/n for n in c.NAMES}
        inventory={}
        for n,p in dest.items():
            (p/"lib/pkgconfig").mkdir(parents=True)
            (p/"binary").write_bytes(b"unchanged")
            (p/"lib/pkgconfig/x.pc").write_text("prefix="+old[n].as_posix()+"\nLibs: -L"+old["libplacebo"].as_posix()+"/lib\n",encoding="utf-8")
            inventory[n]=c.inventory(p)
        receipts=c.relocate_pcs(dest,old,inventory)
        self.assertEqual(receipts["ffmpeg"]["files"],2)
        self.assertEqual(receipts["ffmpeg"]["manifest"]["binary"],inventory["ffmpeg"]["binary"])
        self.assertIn(dest["libplacebo"].as_posix(),(dest["ffmpeg"]/"lib/pkgconfig/x.pc").read_text())
        self.assertNotIn(old["ffmpeg"].as_posix(),(dest["ffmpeg"]/"lib/pkgconfig/x.pc").read_text())

    def test_prefix_tamper_rejected(self):
        old={n:self.root/"old"/n for n in c.NAMES}
        dest={n:self.root/"new"/n for n in c.NAMES}
        inventory={}
        for n,p in dest.items():
            p.mkdir(parents=True);(p/"dll").write_bytes(b"sealed");inventory[n]=c.inventory(p)
        (dest["ffmpeg"]/"dll").write_bytes(b"tampered")
        with self.assertRaises(ValueError):c.relocate_pcs(dest,old,inventory)

    def test_origin_receipt_sha_required(self):
        (self.root/"init_workspace.py").touch()
        p=self.root/"out/windows-x64/qa/build"
        origin=p/"origin";job=p/"job";origin.mkdir(parents=True);job.mkdir()
        (origin/"receipt.json").write_text("{}",encoding="utf-8")
        with self.assertRaisesRegex(ValueError,"origin receipt SHA"):
            c.import_current(origin,"0"*64,job,None,None,None,None,None,None,None,None,None)

if __name__=="__main__":unittest.main()
