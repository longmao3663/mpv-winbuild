"""Pure-Python regressions for package metadata; native integration is separate."""
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from dual_artifacts import LOCKFILE, MASTER, inventory, publish_manifest, sha, verified_manifest


class ArtifactTests(unittest.TestCase):
    def setUp(self):
        self.temp = TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.payload = self.root / 'runtime.bin'
        self.payload.write_bytes(b'engine')
        self.fields = {
            'engine': MASTER['repositories'],
            'engine_lock_sha256': sha(LOCKFILE),
            'client_api': MASTER['client_api'],
        }

    def test_exact_inventory_and_no_overwrite(self):
        publish_manifest(self.root, **self.fields)
        self.assertEqual(verified_manifest(self.root)['files'], inventory(self.root, ('manifest.json',)))
        with self.assertRaisesRegex(RuntimeError, 'exists'):
            publish_manifest(self.root, **self.fields)

    def test_byte_tamper_is_rejected(self):
        publish_manifest(self.root, **self.fields)
        self.payload.write_bytes(b'other')
        with self.assertRaisesRegex(RuntimeError, 'inventory/hash'):
            verified_manifest(self.root)

    def test_extra_file_is_rejected(self):
        publish_manifest(self.root, **self.fields)
        (self.root / 'surprise').touch()
        with self.assertRaisesRegex(RuntimeError, 'inventory/hash'):
            verified_manifest(self.root)

    def test_relabeling_old_engine_is_rejected(self):
        publish_manifest(self.root, **self.fields)
        mf = self.root / 'manifest.json'
        data = json.loads(mf.read_text())
        data['engine']['mpv-src'] = '0' * 40
        mf.write_text(json.dumps(data))
        with self.assertRaisesRegex(RuntimeError, 'source pin'):
            verified_manifest(self.root)


if __name__ == '__main__':
    unittest.main()
