"""Offline R2 profile, trust-boundary, and archive regressions."""
import io
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
import zipfile

from windows_portable_profile import (
    HERE, MENU, archived_members, build_candidate, compose_profile,
    extract_pinned_r2, filter_legacy_bindings, member_name, profile_bytes, read_profile_lock,
)


class WindowsStandaloneR2Tests(unittest.TestCase):
    def setUp(self):
        self.root = self.enterContext(TemporaryDirectory())
        self.profile = read_profile_lock()
        self.lock = {'schema':1, 'backend':'d3d11', 'output_stem':'test-standalone-cn',
                     'application_source':'1'*40, 'engine':{'mpv-src':'2'*40,'hdr210-gpu':'3'*40},
                     'engine_archive':{'root':'mpv-test','sha256':'4'*64},
                     'key_binaries':{n:'5'*64 for n in ('mpv.exe','mpv.com','libmadvr.dll','libplacebo-420.dll')},
                     'clock_and_label_patches':{'test.patch':'6'*64},
                     'dependencies':{'libplacebo':{'version':'7.420.0','git_commit':'7'*40,'dll':'libplacebo-420.dll'},
                                     'ffmpeg':{'version':'9.0.2','git_commit':'8'*40}}}
        self.artifact_lock = Path(self.root)/'synthetic-lock.json'
        self.artifact_lock.write_text(json.dumps(self.lock),encoding='utf-8')

    def test_reference_manifest_zh_and_14_unique_menu_actions(self):
        stage = compose_profile(profile_bytes(HERE/'reference/portable_config', self.profile))
        self.assertIn(b'load-context-menu=yes', stage['mpv.conf'])
        self.assertIn(b'osc=no', stage['mpv.conf'])
        self.assertIn(b'language=zh', stage['script-opts/modernz.conf'])
        self.assertIn('zh', json.loads(stage['script-opts/modernz-locale.json']))
        self.assertNotIn(b'open_add_total_menu', stage['script-opts/modernz.conf'])
        self.assertNotIn('scripts/config-update.lua',stage)
        self.assertNotIn('scripts/interp_switch.lua',stage)
        entries=[line for line in stage['input.conf'].decode().splitlines() if '#menu: madVR HDR210 >' in line]
        self.assertEqual(entries, [line for line in MENU.splitlines() if '#menu:' in line])
        self.assertEqual(len(set(entries)),14)
        for term in (b'cycle_interp',b'_danmaku',b'check-config-update',b'open-browser-link',
                     b' set video-sync',b' cycle interpolation',b' mpvnet ',b' recentmenu/'):
            self.assertNotIn(term,stage['input.conf'])

    def test_unsafe_input_removed_but_retains_local_options(self):
        unwanted=(
            'z script-message-to mpvnet quit #menu: bad',
            'h script-message update-code #menu: bad',
            'm script-binding phantom/menu #menu: bad',
            'a cycle interpolation #menu: bad',
            'b osd-msg set video-sync audio #menu: bad',
            'c script-message cycle_interp #menu: bad',
            'd run fake.exe #menu: bad',
        )
        good='q quit #menu: 退出\nTAB script-binding stats/display-stats-toggle #menu: 信息'
        output=filter_legacy_bindings('\n'.join([good,*unwanted]))
        self.assertIn(good,output)
        self.assertFalse(any(x in output for x in unwanted))

    def test_reference_byte_drift_stops_packaging(self):
        ref=Path(self.root)
        (ref/'input.conf').write_text('diff')
        with self.assertRaisesRegex(ValueError,'Unpinned reference'):
            profile_bytes(ref, {'files':{'input.conf':'0'*64}})

    def test_invalid_paths_and_case_alias_are_blocked(self):
        for name in ('../../evil.exe','C:/evil.exe','x/aux.txt','x/x.txt ','.hidden'):
            with self.subTest(name=name), self.assertRaises(ValueError):
                member_name(name)
        content=io.BytesIO()
        with zipfile.ZipFile(content,'w') as z:
            z.writestr('root/MPV.exe','a')
            z.writestr('root/mpv.exe','b')
        with zipfile.ZipFile(content) as z, self.assertRaisesRegex(ValueError,'Duplicate'):
            archived_members(z,'root')

    def test_foreign_r2_archive_stops_before_extraction(self):
        foreign=Path(self.root)/'x.zip'
        foreign.write_bytes(b'not the pinned artifact')
        dest=Path(self.root)/'out'
        with self.assertRaisesRegex(ValueError,'archive SHA mismatch'):
            extract_pinned_r2(foreign,dest,self.lock)
        self.assertFalse(dest.exists())

    def test_release_is_never_published_before_final_zip_smoke(self):
        base=Path(self.root)
        run=base/'out'
        arc=base/'stub-r2'
        arc.write_bytes(b'fixture')
        def fake_archive(_stage,path,_stem):
            path.write_bytes(b'zip cooked for unit test only')
        def fake_verify(_arc,dest,_lock,_profile):
            dest.mkdir()
        def fail_runtime(qa,clips,output):
            self.assertTrue(qa.is_dir())
            raise RuntimeError('no app-level QA')
        with patch('windows_portable_profile.extract_pinned_r2'), patch('windows_portable_profile.check_contract'), \
             patch('windows_portable_profile.write_archive',side_effect=fake_archive), \
             patch('windows_portable_profile.verify_archive',side_effect=fake_verify):
            with self.assertRaisesRegex(RuntimeError,'app-level QA'):
                build_candidate(arc,run,{'sdr':arc,'hdr':arc},smoke=fail_runtime,lockfile=self.artifact_lock)
        self.assertFalse(list(run.glob('*.zip')))
        self.assertFalse(list(run.glob('*.sha256')))


if __name__=='__main__':
    unittest.main()
