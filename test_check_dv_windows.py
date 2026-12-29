import contextlib
import importlib.util
import io
from pathlib import Path
import unittest

spec=importlib.util.spec_from_file_location("check_dv_windows", Path(__file__).with_name("hdr210")/"check-dv-windows.py")
check=importlib.util.module_from_spec(spec);spec.loader.exec_module(check)

class Modes(unittest.TestCase):
    def test_historical_default(self):
        self.assertEqual(check.parse(["--sdk","sdk","--engine-lock","lock"]).profile,"native")
    def test_explicit_qa(self):
        v=check.parse(["--sdk","sdk","--native-qa","--manifest-sha256","a"*64])
        self.assertTrue(v.native_qa);self.assertIsNone(v.profile)
    def test_refuse_mix_and_missing_pin(self):
        for args in (["--native-qa"],["--engine-lock","lock","--manifest-sha256","a"*64],
                     ["--native-qa","--engine-lock","lock","--manifest-sha256","a"*64],
                     ["--native-qa","--profile","native","--manifest-sha256","a"*64],
                     ["--native-qa","--manifest-sha256","bad"],[]):
            with self.subTest(args=args), contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                check.parse(["--sdk","sdk"]+args)
if __name__=="__main__":unittest.main()
