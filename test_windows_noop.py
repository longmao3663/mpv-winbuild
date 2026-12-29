import argparse,json,tempfile,unittest
from pathlib import Path
import windows_noop as w
class Noop(unittest.TestCase):
 def setUp(self):
  self.tmp=tempfile.TemporaryDirectory();self.addCleanup(self.tmp.cleanup)
  self.out=Path(self.tmp.name).resolve();self.j=self.out/'build/20261229-012345-a1b2c3';self.j.mkdir(parents=True)
  (self.out/'latest.json').write_text('{"id":"20261229-012345-a1b2c3"}')
  self.c={"sources":{"mpv":"a"*40},"jobs":2,"tools":{"gcc":"b"}}
  self.r={"build_request_contract":self.c,"state":"passed","native_sdk":{"hash":"x"},"physical_output_tested":False}
  self.write()
 def write(self):(self.j/"receipt.json").write_text(json.dumps(self.r))
 def test_exact(self):self.assertEqual(w.match(self.out,self.c),self.j)
 def test_explicit_reconfigure(self):self.assertIsNone(w.match(self.out,self.c,reconfigure=True))
 def test_input_change(self):self.assertIsNone(w.match(self.out,{**self.c,"jobs":1}))
 def test_false_match_rejected(self):
  self.r["state"]="building";self.write()
  with self.assertRaises(ValueError):w.match(self.out,self.c)
 def test_sdk_missing(self):
  self.r.pop("native_sdk");self.write()
  with self.assertRaises(ValueError):w.match(self.out,self.c)
if __name__=="__main__":unittest.main()
