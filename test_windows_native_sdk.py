"""Native SDK contract fixture tests (no execution of fixture PE bytes)."""
import json
from pathlib import Path
import tempfile
import unittest
from windows_sdk_contract import CORE, HEADER_NAMES, NOTICES, REPOSITORIES, digest, inventory, verify_sdk, verify_bundle

class ContractTests(unittest.TestCase):
    def setUp(self):
        self.tmp=tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root=Path(self.tmp.name).resolve()
        for name in CORE | {"ffprobe.exe", "mpv.exe", "mpv.com"}:
            self.make("bin/"+name, b"MZ"+b"\0"*58+b"\x40\0\0\0PE\0\0\x64\x86")
        for name in HEADER_NAMES:self.make("include/mpv/"+name, b"fixture")
        for name in NOTICES:self.make("licenses/"+name, b"fixture")
        for name in ("libmpv.lib", "libmpv.dll.a", "libmpv.def"):self.make("lib/"+name, b"fixture")
        self.manifest={"schema":1,"kind":"yu-windows-native-sdk","platform":"windows-x64","profile":"qa",
                       "publishable":False,"tv_led_signed_helpers":False,
                       "sources":{n:"1"*40 for n in REPOSITORIES},
                       "source_products":{n:digest(self.root/"bin"/n) for n in CORE|{"ffprobe.exe","mpv.exe","mpv.com"}}}
        self.seal()
    def make(self,name,content):
        p=self.root/name;p.parent.mkdir(parents=True,exist_ok=True);p.write_bytes(content)
        return p
    def seal(self):
        self.manifest["files"]=inventory(self.root)
        p=self.make("manifest.json", json.dumps(self.manifest).encode())
        self.pin=digest(p)
    def test_valid_fixture(self):
        self.assertEqual(verify_sdk(self.root,self.pin)["profile"],"qa")
    def test_final_bundle_must_match_native_sdk(self):
        import shutil
        with tempfile.TemporaryDirectory() as path:
            bundle=Path(path).resolve()
            (bundle/"data/windows-dv").mkdir(parents=True)
            (bundle/"licenses").mkdir()
            for dll in (self.root/"bin").glob("*.dll"):
                shutil.copy2(dll,bundle/dll.name)
            for notice in (self.root/"licenses").iterdir():
                shutil.copy2(notice,bundle/"licenses"/notice.name)
            shutil.copy2(self.root/"bin/ffprobe.exe",bundle/"data/windows-dv/ffprobe.exe")
            shutil.copy2(self.root/"bin/mpv.exe",bundle/"YUPlayer.exe")
            shutil.copy2(self.root/"manifest.json",bundle/"data/windows-dv/native-qa-sdk.json")
            (bundle/"data/windows-dv/ffprobe.sha256").write_text(self.manifest["files"]["bin/ffprobe.exe"],encoding="ascii")
            verify_bundle(self.root,self.pin,bundle)
            (bundle/"data/windows-dv/ffprobe.exe").write_bytes(b"stale probe")
            with self.assertRaises(ValueError):verify_bundle(self.root,self.pin,bundle)

    def test_tampered_manifest(self):
        with self.assertRaises(ValueError):verify_sdk(self.root,"a"*64)
    def test_tampered_binary(self):
        self.make("bin/ffprobe.exe",b"wrong")
        with self.assertRaises(ValueError):verify_sdk(self.root,self.pin)
    def test_extra_file(self):
        self.make("bin/foreign.dll",b"wrong")
        with self.assertRaises(ValueError):verify_sdk(self.root,self.pin)
    def test_missing_probe_even_with_resealed_inventory(self):
        (self.root/"bin/ffprobe.exe").unlink();self.seal()
        with self.assertRaises(ValueError):verify_sdk(self.root,self.pin)
    def test_wrong_producer_even_with_resealed_inventory(self):
        self.make("bin/ffprobe.exe", b"MZ"+b"\0"*58+b"\x40\0\0\0PE\0\0\x64\x86x");self.seal()
        with self.assertRaises(ValueError):verify_sdk(self.root,self.pin)
    def test_wrong_profile(self):
        self.manifest["publishable"]=True;self.seal()
        with self.assertRaises(ValueError):verify_sdk(self.root,self.pin)
    def test_signed_helper_refused(self):
        self.manifest["tv_led_signed_helpers"]=True;self.seal()
        with self.assertRaises(ValueError):verify_sdk(self.root,self.pin)
    def test_unexpected_executable(self):
        self.make("bin/yu-tvled-p1-trial.exe",b"wrong");self.seal()
        with self.assertRaises(ValueError):verify_sdk(self.root,self.pin)
if __name__=="__main__":unittest.main()
