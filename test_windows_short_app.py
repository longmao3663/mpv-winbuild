import tempfile,json,unittest
from pathlib import Path
from windows_short_app import allocate,resolve_job
class ShortApp(unittest.TestCase):
 def setUp(self):
  self.t=tempfile.TemporaryDirectory();self.addCleanup(self.t.cleanup);self.r=Path(self.t.name).resolve()
  (self.r/"init_workspace.py").write_text("")
  self.out=self.r/"out/windows-x64/qa/tasks/very-long-developer-task";self.out.mkdir(parents=True)
 def test_real_short_job(self):
  job,p=allocate(self.r,self.out,"20261229-001122-aabbcc")
  self.assertLess(len(str(job)),len(str(self.out/"build/app-20261229-001122-aabbcc")))
  (job/"receipt.json").write_text(json.dumps(p)); self.assertEqual(resolve_job(self.out,p),job)
  with self.assertRaises(ValueError):resolve_job(self.out,dict(p,job_path="out/windows-x64/qa/a/foreign"))
 def test_other_task(self):
  job,p=allocate(self.r,self.out,"20261229-001122-aabbcc")
  (job/"receipt.json").write_text(json.dumps(p))
  other=self.out.parent/"other";other.mkdir()
  with self.assertRaises(ValueError):resolve_job(other,p)
if __name__=="__main__":unittest.main()
