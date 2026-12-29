import tempfile,unittest
from pathlib import Path
import windows_cohort as w
class Cohort(unittest.TestCase):
 def setUp(self):
  self.tmp=tempfile.TemporaryDirectory(); self.addCleanup(self.tmp.cleanup)
  self.root=Path(self.tmp.name)
 def test_mpv(self):
  for f in ["meson.options","meson.build"]:(self.root/f).write_text("")
  self.assertEqual(w.mpv_configuration(self.root),([],w.BASE))
  (self.root/"meson.options").write_text("option('windows-p1-audio',")
  with self.assertRaises(ValueError):w.mpv_configuration(self.root)
  (self.root/"meson.build").write_text(" shared_library('mpv-p1-audio',")
  self.assertEqual(w.mpv_configuration(self.root),(["-Dwindows-p1-audio=true"],(*w.BASE,w.AUDIO)))
 def test_prefixes(self):
  a=self.root/"build"; b=a/"prefix"; b.mkdir(parents=True)
  self.assertEqual(w.capture_prefixes(a,ffmpeg=b),{"ffmpeg":"prefix"})
  with self.assertRaises(ValueError):w.capture_prefixes(a,ffmpeg=self.root)
 def test_audio(self):
  stage=self.root/"stage";stage.mkdir()
  (stage/w.AUDIO).write_bytes(b"audio"); (stage/"libmpv-2.dll").write_bytes(b"base")
  (self.root/w.AUDIO).write_bytes(b"audio"); w.verify_audio(stage,self.root/w.AUDIO)
  (stage/"libmpv-2.dll").write_bytes(b"audio")
  with self.assertRaises(ValueError):w.verify_audio(stage,self.root/w.AUDIO)
if __name__=="__main__":unittest.main()
