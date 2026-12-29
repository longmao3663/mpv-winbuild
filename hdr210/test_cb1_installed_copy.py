import importlib.util
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("check",Path(__file__).parent/"check-cb1-linux.py")
checker = importlib.util.module_from_spec(spec);spec.loader.exec_module(checker)

class InstalledCopyTests(unittest.TestCase):
    def test_exact_local_content_only(self):
        with tempfile.TemporaryDirectory() as td:
            root=Path(td);bin=root/"mpv/bin/mpv";bin.parent.mkdir(parents=True);bin.touch()
            authorized=root/"lp/libplacebo.so.420";authorized.parent.mkdir();authorized.write_bytes(b"correct")
            copy=root/"mpv/lib/libplacebo.so.420";copy.parent.mkdir();copy.write_bytes(b"correct")
            expected={"libplacebo.so.420":authorized,"libmadvr.so":root/"hdr/libmadvr.so"}
            actual=dict(expected, **{"libplacebo.so.420":copy})
            self.assertEqual(checker.installed_copies(bin,actual,expected,True)["libplacebo.so.420"],copy)
            self.assertEqual(checker.installed_copies(bin,actual,expected,False),expected)
            copy.write_bytes(b"wrong")
            self.assertEqual(checker.installed_copies(bin,actual,expected,True),expected)
            foreign=root/"foreign.so";foreign.write_bytes(b"correct")
            actual["libplacebo.so.420"]=foreign
            self.assertEqual(checker.installed_copies(bin,actual,expected,True),expected)

if __name__=="__main__":
    unittest.main()
