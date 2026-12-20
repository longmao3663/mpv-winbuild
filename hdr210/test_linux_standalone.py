"""Offline Linux standalone archive policy regressions."""
from io import BytesIO
from pathlib import Path
import tarfile
import tempfile
import unittest

import linux_standalone as linux


class LinuxStandaloneTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)
        self.root = self.tmp/"standalone"
        self.assets = {path: b"committed source" for path in linux.ASSETS}
        self.assets["hdr210/menu.json"] = b'{"fields":[{"key":"peak"}],"builtin_profiles":[{}]}'
        for config in ("etc/mpv", "portable_config"):
            for name, asset in self.assets.items():
                self.f(f"{config}/{name}", asset)
        self.f("bin/mpv").chmod(0o755)
        for p in (*linux.LICENSES, *("lib/"+str(n) for n in linux.CORE)):
            self.f(p)

    def f(self, name, content=b"fixture"):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(content)
        return path

    def test_stage_keeps_elf_and_materializes_only_canonical_config(self):
        engine = (self.root/"bin/mpv").read_bytes()
        linux.stage(self.root, self.assets)
        self.assertEqual(linux.BINDINGS, (self.root/"portable_config/input.conf").read_bytes())
        self.assertIn("madVR HDR210".encode(), (self.root/"README-LINUX.txt").read_bytes())
        self.assertEqual(engine, (self.root/"bin/mpv").read_bytes())
        self.assertEqual(linux.LAUNCHER, (self.root/"run-mpv.sh").read_bytes())
        self.assertFalse((self.root/"portable_config/script-opts").exists())
        self.assertEqual(linux.render_config(linux.PROFILE).encode("utf-8"),
                         (self.root/"portable_config/mpv.conf").read_bytes())
        with self.assertRaises(FileExistsError):
            linux.stage(self.root, self.assets)
        archive = self.tmp/"linux-r2.tar.gz"
        linux.pack_archive(self.root, archive)
        self.assertEqual(linux.sha(archive), linux.archive_sha(archive))
        destination = self.tmp/"relocated QA 中文"
        destination.mkdir()
        linux.audit(linux.unpack(archive, destination), self.assets)

    def test_user_state_not_allowed_even_when_under_expected_tree(self):
        self.f("portable_config/script-opts/hdr210-profiles.json")
        with self.assertRaisesRegex(RuntimeError, "Unexpected Linux portable"):
            linux.stage(self.root, self.assets)

    def test_windows_assets_not_allowed(self):
        self.f("portable_config/scripts/modernz.lua")
        with self.assertRaisesRegex(RuntimeError, "Unexpected Linux portable"):
            linux.stage(self.root, self.assets)

    def test_missing_luajit_is_not_a_valid_cli(self):
        (self.root/"lib/libluajit-5.1.so.2").unlink()
        with self.assertRaisesRegex(RuntimeError, "Missing Linux portable"):
            linux.stage(self.root, self.assets)

    def test_corrupted_script_refused_even_if_still_present(self):
        self.f("portable_config/scripts/hdr210.lua", b"changed")
        with self.assertRaisesRegex(RuntimeError, "differs from locked mpv source"):
            linux.stage(self.root, self.assets)

    def test_extra_soname_and_symlink_refused(self):
        extra = self.f("lib/libmpv.so.2")
        with self.assertRaisesRegex(RuntimeError, "Unexpected Linux portable file"):
            linux.stage(self.root, self.assets)
        extra.unlink()
        core = self.root/"lib/libmadvr.so"
        core.unlink()
        core.symlink_to(linux.PLACEBO)
        with self.assertRaisesRegex(RuntimeError, "Unsafe or colliding"):
            linux.audit(self.root, self.assets)

    def test_reject_member_escapes_hardlinks_and_duplicate_names(self):
        def invalid_members(names, hardlink=False):
            archive = self.tmp/"bad.tar.gz"
            with tarfile.open(archive, "w:gz") as bundle:
                for name in names:
                    member = tarfile.TarInfo(name)
                    member.type = tarfile.LNKTYPE if hardlink else tarfile.REGTYPE
                    if hardlink:
                        member.linkname = "standalone/bin/mpv"
                    bundle.addfile(member, BytesIO(b""))
            dest = self.tmp/"target"
            dest.mkdir(exist_ok=True)
            with self.assertRaisesRegex(RuntimeError, "Unsafe Linux archive member"):
                linux.unpack(archive, dest)
            self.assertFalse(list(dest.iterdir()))
        invalid_members(["standalone/../other"])
        invalid_members(["standalone/pack", "standalone/PACK"])
        invalid_members(["standalone/link"], hardlink=True)

    def test_reject_stale_or_manual_configuration(self):
        linux.stage(self.root, self.assets)
        self.f("portable_config/mpv.conf", b"vo=libmpv\n")
        with self.assertRaisesRegex(RuntimeError, "not the canonical profile"):
            linux.audit(self.root, self.assets)

    def test_archive_corruption_refused_before_extract(self):
        archive = self.tmp/"linux-r2.tar.gz"
        linux.pack_archive(self.root, archive)
        with archive.open("ab") as file:
            file.write(b"unexpected tail")
        with self.assertRaisesRegex(RuntimeError, "Archive SHA-256 sidecar mismatch"):
            linux.archive_sha(archive)


if __name__ == "__main__":
    unittest.main()
