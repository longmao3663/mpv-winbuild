"""Offline tests for the dependency recovery path. Run with unittest discover."""
import hashlib
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
import zipfile

import restore_dependencies as deps


class RestoreTests(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cache = Path(tmp.name) / 'cache'
        self.archive = Path(tmp.name) / 'test.zip'
        self.files = {'packages/sdk.zst': b'sdk', 'civetweb.tar.gz': b'source'}
        with zipfile.ZipFile(self.archive, 'w') as bundle:
            for name, data in self.files.items():
                bundle.writestr(name, data)
        spec = {'sha256': deps.digest(self.archive), 'civetweb': deps.LOCK['civetweb'],
                'civetweb_sha256': hashlib.sha256(b'source').hexdigest()}
        self.enterContext(patch.dict(deps.RELEASE, spec))
        self.enterContext(patch.object(deps, 'packages', side_effect=lambda: {
            'packages/sdk.zst': hashlib.sha256(b'sdk').hexdigest()}))

    def test_repair_and_cache_hit(self):
        deps.restore(self.cache, self.archive)
        dest = self.cache / 'packages/sdk.zst'
        dest.write_bytes(b'bad')
        deps.restore(self.cache, self.archive)
        self.assertEqual(dest.read_bytes(), b'sdk')
        with patch.object(deps, 'download') as download:
            deps.restore(self.cache)
            download.assert_not_called()

    def test_reject_bad_zip_even_when_cache_is_full(self):
        deps.restore(self.cache, self.archive)
        self.archive.write_bytes(b'bad zip')
        with self.assertRaisesRegex(ValueError, 'ZIP SHA-256'):
            deps.restore(self.cache, self.archive)

    def test_reject_unexpected_files(self):
        with zipfile.ZipFile(self.archive, 'a') as bundle:
            bundle.writestr('../extra', b'bad')
        deps.RELEASE['sha256'] = deps.digest(self.archive)
        with self.assertRaisesRegex(ValueError, 'contents'):
            deps.restore(self.cache, self.archive)
        self.assertFalse((self.cache.parent / 'extra').exists())

    def test_failed_member_does_not_publish_partial_cache(self):
        deps.RELEASE['civetweb_sha256'] = '0' * 64
        with self.assertRaisesRegex(ValueError, 'civetweb'):
            deps.restore(self.cache, self.archive)
        self.assertFalse((self.cache / 'packages/sdk.zst').exists())
