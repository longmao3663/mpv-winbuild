"""Optical QA fixture: original generated content, no protected media.

This creates a minimal sequential, unencrypted BDMV title, not a full Blu-ray
authoring utility or seek/menu compliance fixture. Run producer tests via
unittest, then optionally run the fixture using the source-built player's FFmpeg.
"""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

import windows_bluray as b


def _make_jar(path: Path, entry: str = 'META-INF/MANIFEST.MF', data: bytes = b'Manifest-Version: 1.0\n') -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, 'w') as zf:
        zf.writestr(entry, data)
    return path


def u(n, w=2):
    return n.to_bytes(w, 'big')


def sized(data, w=4):
    return u(len(data), w) + data


def hdmv(i):
    return u(1 << 30, 4) + u(0) + u(i) + bytes(4)


def make_fixture(root, ffmpeg, env):
    """Generate a sequential synthetic MPEG2 title, 181 s, 720x480, 24 fps."""
    d = root / 'BDMV'
    for name in ('PLAYLIST', 'STREAM', 'CLIPINF'):
        (d / name).mkdir(parents=True)
    m2ts = d / 'STREAM/00001.m2ts'
    subprocess.run([str(ffmpeg), '-nostdin', '-hide_banner', '-loglevel', 'error',
                    '-f', 'lavfi', '-i', 'testsrc2=size=720x480:rate=24:duration=181',
                    '-c:v', 'mpeg2video', '-b:v', '1M', '-pix_fmt', 'yuv420p',
                    '-streamid', '0:0x1011', '-mpegts_m2ts_mode', '1',
                    '-muxdelay', '0', '-muxrate', '4M', '-f', 'mpegts', str(m2ts)],
                   env=env, check=True)
    if m2ts.stat().st_size % 192:
        raise ValueError('unaligned M2TS fixture')
    index = sized(hdmv(0xffff) + hdmv(0xffff) + u(1) + hdmv(0))
    (d / 'index.bdmv').write_bytes(b'INDX0200' + u(78, 4) + u(0, 4)
                                 + bytes(24) + sized(bytes(34)) + index)
    start, end = 0, 181 * 45000
    stn = sized(bytes([0, 0, 1, 0] + [0] * 10)
                + sized(b'\x01\x10\x11' + bytes(6), 1)
                + sized(b'\x02\x31' + bytes(3), 1), 2)
    pi = sized(b'00001M2TS' + u(1) + bytes(1) + struct.pack('>II', start, end)
               + bytes(12) + stn, 2)
    pl = sized(bytes(2) + u(1) + u(0) + pi)
    mark = sized(u(1) + struct.pack('>BBHIHI', 0, 1, 0, start, 65535, 0))
    (d / 'PLAYLIST/00001.mpls').write_bytes(
        b'MPLS0200' + u(58, 4) + u(58 + len(pl), 4) + bytes(24)
        + sized(b'\0\1' + bytes(12)) + pl + mark)
    clip = sized(bytes(2) + b'\x01\x01' + bytes(4) + u(500000, 4)
                 + u(m2ts.stat().st_size // 192, 4) + bytes(128) + u(0))
    seq = sized(b'\0\1' + u(0, 4) + b'\1\0' + u(0x1011)
                + u(0, 4) + u(start, 4) + u(end, 4))
    attr = b'\x02\x31\x30' + bytes(14)
    prog = sized(b'\0\1' + u(0, 4) + u(0x100) + b'\1\0'
                 + u(0x1011) + sized(attr, 1))
    pos = 40
    clpi = b'HDMV0200' + u(pos+len(clip), 4) + u(pos+len(clip)+len(seq), 4) \
        + u(pos+len(clip)+len(seq)+len(prog), 4) + u(0, 4) + u(0, 4) \
        + bytes(12) + clip + seq + prog + u(0, 4)
    (d / 'CLIPINF/00001.clpi').write_bytes(clpi)
    return m2ts


class SourceContract(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name).resolve()
        self.nested = self.root / 'contrib/libudfread'
        self.nested.mkdir(parents=True)
        self.head = 'a' * 40
        self.pin = 'b' * 40

    def fake_git(self, repo, *args):
        if args[0] == 'ls-tree':
            return f'160000 commit {self.pin}\tcontrib/libudfread'
        if args[0] == 'rev-parse':
            return self.pin if repo == self.nested else self.head
        return ''

    def test_gitlink(self):
        with patch.object(b, 'git', self.fake_git):
            self.assertEqual(b.dependency_source(self.root),
                             {'libbluray': self.head, 'libudfread': self.pin})

    def test_wrong_submodule_head(self):
        def fake(repo, *args):
            if args[0] == 'rev-parse' and repo == self.nested:
                return 'c' * 40
            return self.fake_git(repo, *args)
        with patch.object(b, 'git', fake), self.assertRaises(ValueError):
            b.dependency_source(self.root)

    def test_dirty_nested(self):
        def fake(repo, *args):
            return 'M  src/x.c' if args[0] == 'status' and repo == self.nested else self.fake_git(repo, *args)
        with patch.object(b, 'git', fake), self.assertRaises(ValueError):
            b.dependency_source(self.root)

    def test_hidden_index(self):
        def fake(repo, *args):
            return 'S src/x.c' if args[0] == 'ls-files' and repo == self.nested else self.fake_git(repo, *args)
        with patch.object(b, 'git', fake), self.assertRaises(ValueError):
            b.dependency_source(self.root)


class BdjRuntimeContract(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.app = Path(self.tmp.name).resolve() / 'app'
        self.java_home = self.app / 'runtime/java'
        self.jar_dir = self.app / 'runtime/bluray'
        (self.app / 'licenses').mkdir(parents=True)
        (self.app / 'licenses/OpenJDK-JRE').write_text('GPLv2+CE notice\n', encoding='utf-8')
        jvm = self.java_home / 'bin/server/jvm.dll'
        jvm.parent.mkdir(parents=True)
        jvm.write_bytes(b'MZ' + b'\0' * 128)
        (self.java_home / 'bin/java.exe').write_bytes(b'MZ' + b'\0' * 128)
        _make_jar(self.jar_dir / b.BDJ_J2SE_JAR)
        _make_jar(self.jar_dir / b.BDJ_AWT_JAR)

    def test_complete_bdj_runtime_passes_static_inventory_only(self):
        # REV-033: file existence proves static inventory ONLY, never live BD-J execution.
        res = b.probe_bluray_runtime(self.app)
        self.assertTrue(res['libjvm_detected'])
        self.assertTrue(res['static_inventory_verified'])
        self.assertFalse(res['bdj_runtime_verified'])
        self.assertFalse(res['bdj_handled'])
        self.assertEqual(res['verification_level'], 'static_inventory_only')
        self.assertEqual(res['jar_status'], 'ok')
        self.assertEqual(res['failure_stage'], 'none')
        self.assertEqual(set(res['bluray_jars']), {b.BDJ_J2SE_JAR, b.BDJ_AWT_JAR})

    def test_missing_jvm_never_falls_back_to_system_java(self):
        (self.java_home / 'bin/server/jvm.dll').unlink()
        fake_sys = Path(self.tmp.name).resolve() / 'sysjava'
        (fake_sys / 'bin/server').mkdir(parents=True)
        (fake_sys / 'bin/server/jvm.dll').write_bytes(b'MZ' + b'\0' * 128)
        with patch.dict(os.environ, {'JAVA_HOME': str(fake_sys)}):
            res = b.probe_bluray_runtime(self.app)
        self.assertFalse(res['libjvm_detected'])
        self.assertFalse(res['static_inventory_verified'])
        self.assertFalse(res['bdj_runtime_verified'])
        self.assertFalse(res['bdj_handled'])
        self.assertEqual(res['failure_stage'], 'missing_jvm')

    def test_missing_awt_jar_diagnosed(self):
        (self.jar_dir / b.BDJ_AWT_JAR).unlink()
        res = b.probe_bluray_runtime(self.app)
        self.assertTrue(res['libjvm_detected'])
        self.assertFalse(res['static_inventory_verified'])
        self.assertFalse(res['bdj_runtime_verified'])
        self.assertFalse(res['bdj_handled'])
        self.assertEqual(res['jar_status'], 'missing_awt')
        self.assertEqual(res['failure_stage'], 'missing_jar')

    def test_missing_main_j2se_jar_diagnosed(self):
        (self.jar_dir / b.BDJ_J2SE_JAR).unlink()
        res = b.probe_bluray_runtime(self.app)
        self.assertFalse(res['static_inventory_verified'])
        self.assertFalse(res['bdj_runtime_verified'])
        self.assertFalse(res['bdj_handled'])
        self.assertEqual(res['jar_status'], 'missing_j2se')
        self.assertEqual(res['failure_stage'], 'missing_jar')

    def test_corrupt_jar_diagnosed(self):
        (self.jar_dir / b.BDJ_AWT_JAR).write_bytes(b'not-a-valid-jar-file-at-all')
        res = b.probe_bluray_runtime(self.app)
        self.assertTrue(res['libjvm_detected'])
        self.assertFalse(res['static_inventory_verified'])
        self.assertFalse(res['bdj_runtime_verified'])
        self.assertFalse(res['bdj_handled'])
        self.assertEqual(res['jar_status'], 'corrupt_jar')
        self.assertEqual(res['failure_stage'], 'corrupt_jar')

    def test_build_bluray_requires_explicit_ant_and_jdk_when_enabled(self):
        with self.assertRaises(ValueError):
            b.build_bluray(self.app, self.app / 'b', self.app / 'p', self.app / 'n',
                           'meson', 'ninja', {}, None, '1', lambda *a: None,
                           build_bdj_jar=True, ant_exe=None, jdk_home=None)

    def test_manifest_entry_builder(self):
        entry = b.build_bluray_runtime_manifest_entry(
            self.app,
            java_source='adoptium-temurin-x64',
            java_version='17.0.14',
        )
        self.assertEqual(entry['libbluray_version'], '1.5.2')
        self.assertEqual(entry['java_arch'], 'x64')
        self.assertTrue(entry['static_inventory_verified'])
        self.assertFalse(entry['bdj_runtime_verified'])
        self.assertEqual(entry['verification_level'], 'static_inventory_only')
        self.assertIn('runtime/java/bin/server/jvm.dll', entry['java_files'])
        self.assertIn(f'runtime/bluray/{b.BDJ_J2SE_JAR}', entry['bluray_jars'])
        self.assertIn(f'runtime/bluray/{b.BDJ_AWT_JAR}', entry['bluray_jars'])

    def test_manifest_entry_builder_requires_license_notice(self):
        (self.app / 'licenses/OpenJDK-JRE').unlink()
        with self.assertRaises(ValueError):
            b.build_bluray_runtime_manifest_entry(
                self.app,
                java_source='adoptium-temurin-x64',
                java_version='17.0.14',
            )


if __name__ == '__main__':
    if len(sys.argv) == 4 and sys.argv[1] == '--fixture':
        print(make_fixture(Path(sys.argv[2]), Path(sys.argv[3]), os.environ.copy()))
    else:
        unittest.main()
