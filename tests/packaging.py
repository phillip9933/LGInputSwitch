#!/usr/bin/env python3
"""Hardware-free provenance and recipe export regression."""
import hashlib
import importlib.util
import shlex
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest

MODULE = Path(__file__).resolve().parents[1] / 'scripts/prepare-arch-package.py'
sys.path.insert(0, str(MODULE.parent))
spec = importlib.util.spec_from_file_location('arch_export', MODULE)
export = importlib.util.module_from_spec(spec)
spec.loader.exec_module(export)


class Packaging(unittest.TestCase):
    def test_configure_dependencies_available_without_checks(self):
        recipe = (MODULE.parent.parent / 'packaging/arch/PKGBUILD.in').read_text()
        build_dependencies = next(line for line in recipe.splitlines() if line.startswith('makedepends='))
        dependencies = shlex.split(build_dependencies.split('(', 1)[1].rsplit(')', 1)[0])
        self.assertIn('python', dependencies, 'CMake requires Python even when makepkg skips checks')

    def test_exact_committed_source_and_checksum(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            subprocess.run(['git', 'init', '-q', str(root)], check=True)
            (root / 'packaging/arch').mkdir(parents=True)
            (root / 'packaging/arch/PKGBUILD.in').write_text('@VERSION@ @SHA256@')
            (root / 'resource').mkdir()
            version_header = root / 'resource/app_version.h'
            version_header.write_text('#define LG_APPLICATION_VERSION "1.1.0"\n')
            (root / 'tracked').write_text('committed')
            (root / 'platform').mkdir()
            (root / 'platform/backend.cpp').write_text('complete backend source')
            subprocess.run(['git', '-C', str(root), 'add', '.'], check=True)
            subprocess.run(['git', '-C', str(root), '-c', 'user.name=Test',
                            '-c', 'user.email=test@example.invalid', 'commit', '-qm', 'fixture'], check=True)
            revision = subprocess.check_output(['git', '-C', str(root), 'rev-parse', 'HEAD'], text=True).strip()
            (root / 'tracked').write_text('uncommitted')
            version_header.write_text('#define LG_APPLICATION_VERSION "2.0.0-beta.1"\n')
            (root / 'private-config').write_text('must not ship')
            output = root / 'out'
            export.prepare(root, output, None, 'HEAD')
            archive = output / 'lginputswitch-source.tar.gz'
            digest = hashlib.sha256(archive.read_bytes()).hexdigest()
            self.assertEqual((output / 'PKGBUILD').read_text(), '1.1.0 ' + digest)
            with tarfile.open(archive) as source:
                self.assertEqual(source.extractfile('LGInputSwitch/tracked').read(), b'committed')
                self.assertEqual(source.extractfile('LGInputSwitch/SOURCE_REVISION').read(),
                                 (revision + '\n').encode())
                self.assertNotIn('LGInputSwitch/private-config', source.getnames())
                self.assertIn('LGInputSwitch/platform/backend.cpp', source.getnames())
            with self.assertRaises(FileExistsError):
                export.prepare(root, output, '1.1.0', 'HEAD')
            with self.assertRaises(ValueError):
                export.prepare(root, root / 'invalid', '1;bad', 'HEAD')
            subprocess.run(['git', '-C', str(root), 'rm', '--force', 'resource/app_version.h'], check=True)
            subprocess.run(['git', '-C', str(root), '-c', 'user.name=Test',
                            '-c', 'user.email=test@example.invalid', 'commit', '-qm', 'legacy fixture'], check=True)
            legacy_output = root / 'legacy-out'
            export.prepare(root, legacy_output, '1.0.0', 'HEAD')
            self.assertTrue((legacy_output / 'PKGBUILD').read_text().startswith('1.0.0 '))


if __name__ == '__main__':
    unittest.main()
