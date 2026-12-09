#!/usr/bin/env python3

import os
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import installer


@unittest.skipIf(os.name == "nt", "the fixture uses a POSIX executable script")
class InstallerLayoutTests(unittest.TestCase):
    def test_installs_current_layout_and_removes_stale_environments(self):
        with tempfile.TemporaryDirectory(prefix="xenon-installer-test-") as temporary:
            install_dir = Path(temporary)
            bin_dir = install_dir / "bin"
            bin_dir.mkdir()
            executable = bin_dir / "xec"
            executable.write_text("#!/bin/sh\nprintf '0.1.3\\n'\n", encoding="utf-8")
            executable.chmod(0o755)

            environments = install_dir / "environments"
            (environments / "xenon").mkdir(parents=True)
            (environments / "caesium").mkdir()
            (environments / "custom").mkdir()
            (environments / "custom" / "keep.txt").write_text("keep", encoding="utf-8")

            installer.install_runtime_files(install_dir)

            config = (install_dir / "config" / "config.toml").read_text(encoding="utf-8")
            self.assertIn('version = "0.1.3"', config)
            self.assertTrue((install_dir / "stdlib").is_dir())
            self.assertEqual(list((install_dir / "stdlib").iterdir()), [])
            for name in ("environment.toml", "runtime.xe", "libruntime.c", "libruntime.h"):
                self.assertTrue((environments / "hosted" / name).is_file(), name)
            self.assertFalse((environments / "xenon").exists())
            self.assertFalse((environments / "caesium").exists())
            self.assertEqual((environments / "custom" / "keep.txt").read_text(encoding="utf-8"), "keep")


if __name__ == "__main__":
    unittest.main()
