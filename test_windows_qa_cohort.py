"""Verify that orchestration fails closed across independently-qualified steps."""
import argparse,json,tempfile,unittest
from pathlib import Path
from unittest.mock import patch
from windows_qa_cohort import workflow

class Cycle(unittest.TestCase):
 def setUp(self):
  self.tt=tempfile.TemporaryDirectory();self.addCleanup(self.tt.cleanup);self.root=Path(self.tt.name).resolve();self.out=self.root/"out";self.out.mkdir()
  self.n=self.out/"native"; self.n.mkdir(); self.a=self.out/"build/app-20261229-010101-a0a0a0";self.a.mkdir(parents=True)
  self.nr={"native_sdk":{"manifest_sha256":"a"*64}}
  (self.n/"receipt.json").write_text(json.dumps(self.nr))
  from windows_sdk_contract import digest
  ar={"native_id":self.n.name,"native_receipt_sha256":digest(self.n/"receipt.json")}
  (self.a/"receipt.json").write_text(json.dumps(ar));(self.out/"app-latest.json").write_text('{"id":"20261229-010101-a0a0a0"}')
  self.aargs=argparse.Namespace(source_ffmpeg=True,reuse_root=None,sdk_archive=None,sdk_lock=None,nvapi_sdk=self.root,
        fel_fixture=self.root/"synthetic.mp4",fixture_root=self.root,jobs=2)
  self.aargs.fel_fixture.write_bytes(b"synthetic")
  self.heads={"yuplayer":"a"*40}
  self.paths={k:self.root for k in ("yuplayer","mpv-winbuild","cb1","mpv")}
 def stub(self,spot):
  spot.mkdir();(spot/"receipt.json").write_text('{"mode":"test"}')
 def check(self,malformed_app=False):
  if malformed_app:
   (self.a/"receipt.json").write_text('{"native_id":"not-current","native_receipt_sha256":"wrong"}')
  with patch('windows_sdk_contract.digest', wraps=__import__('windows_sdk_contract').digest), patch('windows_qa_cohort.digest',side_effect=lambda p: "8354b1e90e394ef671fe4e387731d8b4c0b23c1ef0d03410288860c177a24db3" if Path(p)==self.aargs.fel_fixture else __import__('hashlib').sha256(Path(p).read_bytes()).hexdigest()),patch('windows_tvled_helpers.verify_nvapi'),patch('windows_tasks.job_budget',return_value=2),patch('windows_workspace.build'),patch('windows_workspace.verified',return_value=self.n),patch('windows_p3_helpers.execute',side_effect=lambda n,p,nv,s,f:self.stub(s)),patch('windows_workspace.appbuild'),patch('windows_workspace.verify_app'),patch('windows_workspace.tool',return_value=Path('dart.bat')),patch('windows_workspace.run') as run,patch('windows_workspace.attest_selected'):
   if malformed_app:
    with self.assertRaisesRegex(ValueError,"different native job"):workflow(self.root,self.out,self.aargs,self.heads,self.paths)
    self.assertEqual(run.call_count,0)
   else:
    workflow(self.root,self.out,self.aargs,self.heads,self.paths)
    self.assertEqual(run.call_count,5)
  rec=json.loads(next((self.out/'cohorts').glob('*/receipt.json')).read_text())
  self.assertFalse(rec['physical_hdmi_tested']);self.assertFalse(rec['publishable']);self.assertEqual(rec['state'],'failed' if malformed_app else 'passed')
 def test_pass(self):self.check()
 def test_mismatched_application(self):self.check(True)
 def test_legacy_rejected(self):
  self.aargs.reuse_root=self.root
  with self.assertRaisesRegex(ValueError,"new toolchain"):workflow(self.root,self.out,self.aargs,self.heads,self.paths)
if __name__=="__main__":unittest.main()
