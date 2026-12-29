import pathlib
import tempfile
import unittest
from unittest import mock
import windows_tvled_helpers as helpers


class TvledContracts(unittest.TestCase):
    def test_allowlisted_mock_commands(self):
        self.assertEqual(len(helpers.CONTRACTS), 6)
        self.assertEqual(helpers.CONTRACTS["p1-supervisor-test"][0], ["--self-test"])
        self.assertEqual(helpers.CONTRACTS["p1-owner-lifetime-test"][0], ["--offscreen-lifecycle"])
        self.assertFalse(any("trial.exe" in n for n in helpers.CONTRACTS))

    def test_import_parser_delayed_and_duplicates(self):
        data="heading\n    AVUTIL-61.DLL\n    d3d11.dll\n more heading\n    avutil-61.dll\n    KERNEL32.dll\n"
        self.assertEqual(helpers.import_names(data),["avutil-61.dll","d3d11.dll","kernel32.dll"])

    def test_file_rejects_missing(self):
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(ValueError):
                helpers.file(pathlib.Path(d)/"nope")

    def test_source_location_is_vendored(self):
        q,v,p = helpers.source_paths(pathlib.Path("builder"),pathlib.Path("selected-mpv"))
        self.assertEqual(v, pathlib.Path("selected-mpv/third_party/kodi-tvled"))
        self.assertEqual(p, q/"tvled-v9")

    def test_complete_stage_rejects_unknown_and_changed_files(self):
        with tempfile.TemporaryDirectory() as d:
            job=pathlib.Path(d)
            stage=job/"stage"
            stage.mkdir()
            lib=stage/"one.dll"
            lib.write_bytes(b"one")
            expected={"artifacts":{"stage/one.dll":helpers.digest(lib)}}
            self.assertEqual(helpers.verified_native_stage(job,expected),stage)
            lib.write_bytes(b"changed")
            with self.assertRaisesRegex(ValueError,"inventory/hash"):
                helpers.verified_native_stage(job,expected)

    def test_native_build_rejects_reused_ffmpeg(self):
        import json
        with tempfile.TemporaryDirectory() as d:
            base=pathlib.Path(d)
            p=base/"builder/hdr210/dv-qa/tvled-v9"
            p.mkdir(parents=True)
            (p/"stream15-build-lock.json").write_text(json.dumps({"toolchain":{}}))
            native=base/"native"; native.mkdir()
            (native/"receipt.json").write_text(json.dumps({"state":"passed","rebuilt":[]}))
            job=base/"job"
            with mock.patch.object(helpers,"vs_tools",return_value=({"cl":pathlib.Path("cl.exe")},{})), \
                 mock.patch.object(helpers,"file",side_effect=lambda x:x):
                with self.assertRaisesRegex(ValueError,"source-built FFmpeg"):
                    helpers.compile_video_offscreen(base/"builder",base/"mpv",base/"cb1",native,job)
            self.assertFalse(job.exists())


if __name__=="__main__":
    unittest.main()
