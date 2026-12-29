import json, tempfile, unittest
from pathlib import Path
from unittest.mock import patch
from windows_p3_helpers import prefixes, execute
class Helpers(unittest.TestCase):
 def setUp(self):
  self.tt=tempfile.TemporaryDirectory(); self.addCleanup(self.tt.cleanup)
  self.root=Path(self.tt.name).resolve(); self.native=self.root/"native";self.native.mkdir()
  self.paths={k:self.root for k in ("mpv-winbuild","mpv","cb1")}
  self.nr={"sources":{},"state":"passed","source_products":{"libmpv-p1-audio.dll":"a","libbluray-4.dll":"b"},"source_prefixes":{}}
  for k in ("ffmpeg","libplacebo","cb1","hdr210-gpu","mpv","libbluray"):
   (self.native/k).mkdir();self.nr["source_prefixes"][k]=k
  (self.native/"receipt.json").write_text(json.dumps(self.nr))
 def test_clean(self):self.assertEqual(prefixes(self.native,self.nr)["mpv"],self.native/"mpv")
 def test_escape(self):
  self.nr["source_prefixes"]["mpv"]="../"
  with self.assertRaises(ValueError):prefixes(self.native,self.nr)
 def test_omitted_audio(self):
  self.nr["source_products"].pop("libmpv-p1-audio.dll")
  with self.assertRaises(ValueError):prefixes(self.native,self.nr)
 def test_mixed_trial(self):
  with patch("windows_tvled_helpers.compile_contracts"),patch("windows_tvled_helpers.compile_video_offscreen"),patch("windows_tvled_helpers.compile_disarmed_hosts"),patch("windows_tvled_helpers.build_p1_trial",return_value={"integrated_native_job":False}):
   with self.assertRaisesRegex(ValueError,"Invalid same-job"):execute(self.native,self.paths,self.root,self.root/"proof")
if __name__=='__main__':unittest.main()
