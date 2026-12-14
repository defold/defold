import contextlib
import io
import os
from pathlib import Path
import shlex
import stat
import sys
import tarfile
import tempfile
import threading
from types import SimpleNamespace
import unittest
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ci'))
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'editor' / 'scripts'))

import build
import bundle
import ci


class EditorCITests(unittest.TestCase):
    def setUp(self):
        self.enterContext(contextlib.redirect_stdout(io.StringIO()))
        self.enterContext(mock.patch.dict(os.environ, {'BUILD_BRANCH': 'dev', 'GITHUB_REPOSITORY': 'defold/defold'}))
        self.enterContext(mock.patch.object(ci, 'is_repo_private', return_value=False))

    def run_ci(self, arguments):
        with mock.patch.object(sys, 'argv', ['ci.py'] + arguments), \
                mock.patch.object(ci, 'call') as call:
            ci.main(arguments)
        return [shlex.split(invocation.args[0]) for invocation in call.call_args_list]

    # CI must request all editor targets in one build invocation while retaining Linux as the dependency host.
    def test_build_all_targets_uses_one_invocation(self):
        platforms = ','.join(ci.PLATFORMS_DESKTOP)
        commands = self.run_ci(['build-editor', '--platform=x86_64-linux', '--platforms=' + platforms,
                                '--skip-install-ext', '--skip-tests', '--engine-artifacts=dynamo-home'])
        self.assertEqual(1, len(commands))
        command = commands[0]
        self.assertIn('build_editor2', command)
        self.assertIn('--platform=x86_64-linux', command)
        self.assertIn('--engine-artifacts=dynamo-home', command)
        self.assertIn('--skip-tests', command)
        self.assertNotIn('install_ext', command)
        self.assertEqual(['--editor-platform=' + platform for platform in ci.PLATFORMS_DESKTOP],
                         [option for option in command if option.startswith('--editor-platform=')])

    # The Mac finalization command must not clean prepared artifacts or install build dependencies.
    def test_finalize_reuses_prepared_apps_and_forwards_signing_options(self):
        commands = self.run_ci(['finalize-editor', '--platforms=x86_64-macos,arm64-macos', '--codesign',
                                '--notarization-username=test@example.invalid', '--notarization-password=test password',
                                '--notarization-itc-provider=test-team'])
        self.assertEqual(1, len(commands))
        command = commands[0]
        self.assertIn('finalize_editor2', command)
        self.assertNotIn('distclean', command)
        self.assertNotIn('install_ext', command)
        self.assertIn('--editor-platform=x86_64-macos', command)
        self.assertIn('--editor-platform=arm64-macos', command)
        self.assertIn('--codesign', command)
        self.assertIn('--notarization-password=test password', command)

    # Each job must archive only its completed platforms, leaving macOS publication to finalization.
    def test_archive_platform_selection(self):
        commands = self.run_ci(['archive-editor', '--platforms=x86_64-linux,x86_64-win32', '--skip-install-ext'])
        self.assertEqual(3, len(commands))
        self.assertIn('install_release_dependencies', commands[0])
        self.assertEqual(['--platform=x86_64-linux', '--platform=x86_64-win32'],
                         [option for command in commands for option in command if option.startswith('--platform=')])
        self.assertTrue(all('archive_editor2' in command and 'install_ext' not in command for command in commands[1:]))

    # A bad target list must fail before CI starts a build or signs any files.
    def test_invalid_target_selection_is_rejected(self):
        for platforms in ('x86_64-linux,wasm-web', 'x86_64-linux,x86_64-linux', 'x86_64-linux,'):
            arguments = ['build-editor', '--platforms=' + platforms]
            with self.subTest(platforms=platforms), mock.patch.object(ci, 'call') as call, \
                    mock.patch.object(sys, 'argv', ['ci.py'] + arguments):
                with self.assertRaises(ValueError):
                    ci.main(arguments)
                call.assert_not_called()

    # Existing single-platform callers must continue selecting exactly one editor target.
    def test_single_platform_build_remains_supported(self):
        commands = self.run_ci(['build-editor', '--platform=arm64-macos', '--skip-install-ext'])
        self.assertEqual(['--editor-platform=arm64-macos'],
                         [option for option in commands[0] if option.startswith('--editor-platform=')])


class EditorBuildDriverTests(unittest.TestCase):
    # The build driver must preserve the full target list and route finalization without recompilation.
    def test_build_and_finalize_forward_all_targets(self):
        with tempfile.TemporaryDirectory(prefix='editor build driver ') as directory:
            configuration = build.Configuration(dynamo_home=directory, target_platform='x86_64-linux',
                                                editor_platforms=['x86_64-macos', 'arm64-macos'],
                                                channel='alpha', engine_artifacts='engine-sha', skip_tests=True)
            with mock.patch.object(configuration, 'run_editor_script') as run:
                configuration.build_editor2()
                configuration.finalize_editor2()
            self.assertEqual(2, run.call_count)
            for invocation, expected in zip(run.call_args_list, ('build', 'finalize')):
                command = invocation.args[0]
                self.assertIn(expected, command)
                self.assertEqual(['--platform=x86_64-macos', '--platform=arm64-macos'],
                                 [option for option in command if option.startswith('--platform=')])


class EditorArchiveTests(unittest.TestCase):
    # Unsigned siblings may overlap, but nested JARs and pre-signed files must survive the rewrite.
    def test_windows_jar_signs_independent_files_together(self):
        pair = threading.Barrier(2, timeout=10)

        def signed(filename):
            return Path(filename).read_bytes().startswith(b'signed:')

        def sign(_options, filename):
            path = Path(filename)
            data = path.read_bytes()
            if data in (b'first', b'second'):
                pair.wait()
            path.write_bytes(b'signed:' + data)

        with tempfile.TemporaryDirectory() as directory, contextlib.redirect_stdout(io.StringIO()), \
                mock.patch.dict(os.environ, {'GITHUB_ACTIONS': 'true'}), \
                mock.patch.object(bundle.codesigning, 'has_windows_signature', side_effect=signed), \
                mock.patch.object(bundle.codesigning, 'sign_windows_file', side_effect=sign) as signer:
            nested = io.BytesIO()
            with zipfile.ZipFile(nested, 'w') as archive:
                archive.writestr('third.dll', b'third')
            jar = Path(directory, 'editor.jar')
            with zipfile.ZipFile(jar, 'w') as archive:
                archive.writestr('first.dll', b'first')
                archive.writestr('inner.jar', nested.getvalue())
                archive.writestr('second.EXE', b'second')
                archive.writestr('existing.dll', b'signed:existing')
                archive.writestr('data', b'untouched')
            self.assertTrue(bundle.codesigning.sign_windows_jar(None, jar))
            with zipfile.ZipFile(jar) as archive:
                self.assertEqual(['first.dll', 'inner.jar', 'second.EXE', 'existing.dll', 'data'], archive.namelist())
                self.assertEqual(b'signed:first', archive.read('first.dll'))
                self.assertEqual(b'signed:second', archive.read('second.EXE'))
                self.assertEqual(b'signed:existing', archive.read('existing.dll'))
                self.assertEqual(b'untouched', archive.read('data'))
                with zipfile.ZipFile(io.BytesIO(archive.read('inner.jar'))) as inner:
                    self.assertEqual(b'signed:third', inner.read('third.dll'))
            self.assertFalse(bundle.codesigning.sign_windows_jar(None, jar))
            self.assertEqual(3, signer.call_count)

    # A failed check must stop subsequent signing batches and leave the original archive intact.
    def test_windows_jar_rejects_missing_signature_before_replacement(self):
        with tempfile.TemporaryDirectory() as directory, contextlib.redirect_stdout(io.StringIO()), \
                mock.patch.dict(os.environ, {'GITHUB_ACTIONS': 'true'}), \
                mock.patch.object(bundle.codesigning, 'has_windows_signature', return_value=False), \
                mock.patch.object(bundle.codesigning, 'sign_windows_file') as signer:
            jar = Path(directory, 'editor.jar')
            with zipfile.ZipFile(jar, 'w') as archive:
                for name in ('first.dll', 'second.exe', 'third.dll'):
                    archive.writestr(name, b'unsigned')
            original = jar.read_bytes()
            with self.assertRaisesRegex(ValueError, 'no embedded signature'):
                bundle.codesigning.sign_windows_jar(None, jar)
            self.assertEqual(2, signer.call_count)
            self.assertEqual(original, jar.read_bytes())
            self.assertEqual([jar], list(Path(directory).iterdir()))

    # Never overwrite a Java signature, even when native entries in that JAR need signing.
    def test_windows_jar_preserves_java_signed_archives(self):
        with tempfile.TemporaryDirectory() as directory, \
                mock.patch.object(bundle.codesigning, 'has_windows_signature', return_value=False), \
                mock.patch.object(bundle.codesigning, 'sign_windows_file') as signer:
            jar = Path(directory, 'library.jar')
            with zipfile.ZipFile(jar, 'w') as archive:
                archive.writestr('entry.dll', b'unsigned')
                archive.writestr('META-INF/library.SF', b'signature')
            original = jar.read_bytes()
            with self.assertRaisesRegex(ValueError, 'Cannot modify Java-signed JAR'):
                bundle.codesigning.sign_windows_jar(None, jar)
            signer.assert_not_called()
            self.assertEqual(original, jar.read_bytes())

    # Unsigned and single-target builds keep their requested order and ordinary staging path.
    def test_build_without_background_signing(self):
        for targets, codesign in [(['x86_64-linux', 'x86_64-win32'], False), (['x86_64-win32'], True)]:
            with self.subTest(targets=targets), tempfile.TemporaryDirectory() as directory, \
                    contextlib.chdir(directory), mock.patch.object(bundle, 'current_platform', return_value='x86_64-linux'), \
                    mock.patch.object(bundle, 'prepare_bundle', return_value='tmp/Defold') as prepare, \
                    mock.patch.object(bundle, 'finish_bundle') as finish:
                options = SimpleNamespace(target_platform=targets, codesign=codesign)
                bundle.create_bundles('jdk', options, 'project.jar')
                self.assertEqual([mock.call('jdk', target, options, 'project.jar', 'tmp') for target in targets],
                                 prepare.call_args_list)
                self.assertEqual([mock.call('tmp/Defold', target, options) for target in targets],
                                 finish.call_args_list)

    # Windows signing must survive reuse of the other targets' staging directory and finish before upload.
    def test_windows_signing_overlaps_bundle_preparation(self):
        with tempfile.TemporaryDirectory() as directory, contextlib.chdir(directory), \
                contextlib.redirect_stdout(io.StringIO()):
            platforms = ['x86_64-linux', 'x86_64-win32', 'x86_64-macos', 'arm64-macos']
            options = SimpleNamespace(target_platform=platforms.copy(), codesign=True)
            prepared = {}
            signing = threading.Barrier(2, timeout=10)
            last_target = threading.Event()

            def prepare(_jdk, platform, _options, _jar, stage):
                app = Path(stage, 'Defold.app' if platform.endswith('macos') else 'Defold')
                app.mkdir(parents=True)
                (app / 'config').write_text(platform)
                prepared[platform] = app
                if platform == 'x86_64-linux':
                    signing.wait()
                if platform == 'arm64-macos':
                    last_target.set()
                return str(app)

            def sign(app, platform, _options):
                if platform == 'x86_64-win32':
                    signing.wait()
                    self.assertTrue(last_target.wait(timeout=10))
                    config = Path(app, 'config')
                    self.assertEqual(platform, config.read_text())
                    config.write_text('signed')

            with mock.patch.object(bundle, 'current_platform', return_value='x86_64-linux'), \
                    mock.patch.object(bundle, 'prepare_bundle', side_effect=prepare), \
                    mock.patch.object(bundle, 'sign', side_effect=sign):
                bundle.create_bundles('jdk', options, 'project.jar')
            self.assertEqual(platforms, options.target_platform)
            self.assertFalse(prepared['x86_64-win32'].exists())
            for platform, expected in [('x86_64-win32', b'signed'), ('x86_64-linux', b'x86_64-linux')]:
                with zipfile.ZipFile('target/editor/Defold-%s.zip' % platform) as archive:
                    self.assertEqual(expected, archive.read('Defold/config'))
            for platform in platforms[2:]:
                with tarfile.open('target/editor/prepared/Defold-%s.tar' % platform) as archive:
                    with archive.extractfile('Defold.app/config') as config:
                        self.assertEqual(platform.encode(), config.read())

    # A signing error must reach CI even when all other platforms have finished successfully.
    def test_background_signing_failure_stops_the_build(self):
        with tempfile.TemporaryDirectory() as directory, contextlib.chdir(directory), \
                contextlib.redirect_stdout(io.StringIO()):
            options = SimpleNamespace(target_platform=['x86_64-win32', 'x86_64-linux'], codesign=True)
            completed = threading.Event()

            def finish(_app, platform, _options):
                if platform == 'x86_64-win32':
                    self.assertTrue(completed.wait(timeout=10))
                    raise OSError('Signing failed')
                completed.set()

            with mock.patch.object(bundle, 'current_platform', return_value='x86_64-linux'), \
                    mock.patch.object(bundle, 'prepare_bundle', return_value='Defold'), \
                    mock.patch.object(bundle, 'finish_bundle', side_effect=finish):
                with self.assertRaisesRegex(OSError, 'Signing failed'):
                    bundle.create_bundles('jdk', options, 'project.jar')
            self.assertEqual([], list(Path('target').glob('defold-win32-*')))

    # Linux compresses both formats concurrently, after signing, without changing their contents or executable modes.
    def test_linux_archives_overlap_and_contain_the_signed_bundle(self):
        with tempfile.TemporaryDirectory(prefix='editor archives ') as directory, \
                contextlib.chdir(directory), contextlib.redirect_stdout(io.StringIO()):
            app = Path('Defold')
            (app / 'packages').mkdir(parents=True)
            (app / 'empty').mkdir()
            executable = app / 'Defold'
            executable.write_bytes(b'unsigned launcher')
            executable.chmod(0o755)
            (app / 'packages' / 'content.bin').write_bytes(bytes(range(256)) * 16)
            (app / 'license-\u03bb.txt').write_text('Editor license\n', encoding='utf-8')
            if os.name != 'nt':
                (app / 'license-link').symlink_to('license-\u03bb.txt')
            Path('target/editor').mkdir(parents=True)
            started = threading.Barrier(2, timeout=10)
            signed = threading.Event()

            def sign(*_args):
                executable.write_bytes(b'signed launcher')
                signed.set()

            def compress(function):
                def create(*args):
                    self.assertTrue(signed.is_set())
                    self.assertFalse(any(file.is_symlink() for file in app.rglob('*')))
                    started.wait()
                    return function(*args)
                return create

            with mock.patch.object(bundle, 'sign', side_effect=sign), \
                    mock.patch.object(bundle, 'ziptree', side_effect=compress(bundle.ziptree)), \
                    mock.patch.object(bundle, 'gz_tree', side_effect=compress(bundle.gz_tree)):
                bundle.finish_bundle(str(app), 'x86_64-linux', SimpleNamespace(codesign=True))

            expected = {file.as_posix(): (file.read_bytes(), stat.S_IMODE(file.stat().st_mode))
                        for file in app.rglob('*') if file.is_file()}
            with zipfile.ZipFile('target/editor/Defold-x86_64-linux.zip') as archive:
                self.assertIsNone(archive.testzip())
                self.assertEqual(set(expected), set(archive.namelist()))
                for name, (contents, mode) in expected.items():
                    self.assertEqual(contents, archive.read(name))
                    self.assertEqual(mode, stat.S_IMODE(archive.getinfo(name).external_attr >> 16))
            with tarfile.open('target/editor/Defold-x86_64-linux.tar.gz') as archive:
                self.assertEqual(set(expected), set(archive.getnames()))
                for name, (contents, mode) in expected.items():
                    entry = archive.getmember(name)
                    self.assertTrue(entry.isfile())
                    self.assertEqual(mode, entry.mode)
                    with archive.extractfile(entry) as member:
                        self.assertEqual(contents, member.read())

    # Either compression failure must fail finalization while the other archive worker still finishes.
    def test_linux_archive_failure_is_propagated_after_workers_finish(self):
        for failing_format in ('zip', 'gzip'):
            with self.subTest(format=failing_format), tempfile.TemporaryDirectory() as directory, \
                    contextlib.chdir(directory), contextlib.redirect_stdout(io.StringIO()):
                Path('Defold').mkdir()
                started = threading.Barrier(2, timeout=10)
                completed = threading.Event()

                def compress(format):
                    def create(*_args):
                        started.wait()
                        if format == failing_format:
                            raise OSError('Failed ' + format)
                        completed.set()
                    return create

                with mock.patch.object(bundle, 'ziptree', side_effect=compress('zip')), \
                        mock.patch.object(bundle, 'gz_tree', side_effect=compress('gzip')):
                    with self.assertRaisesRegex(OSError, 'Failed ' + failing_format):
                        bundle.finish_bundle('Defold', 'x86_64-linux', SimpleNamespace(codesign=False))
                self.assertTrue(completed.is_set())


@unittest.skipIf(os.name == 'nt', 'Symlink creation requires additional privileges on Windows')
class EditorFinalizationTests(unittest.TestCase):
    # Existing updaters need full file contents, and signing must see the same materialized files as ZIP/DMG packaging.
    def test_symlinks_are_materialized_before_signing_and_packaging(self):
        for codesign in (False, True):
            with self.subTest(codesign=codesign), tempfile.TemporaryDirectory() as directory, \
                    contextlib.chdir(directory), contextlib.redirect_stdout(io.StringIO()):
                app = Path('Defold.app')
                resources = app / 'Contents' / 'Resources'
                legal = resources / 'packages' / 'jdk-new' / 'legal'
                (legal / 'java.base').mkdir(parents=True)
                (legal / 'java.desktop').mkdir()
                license_text = b'The complete license text must survive an editor update.\n'
                (legal / 'java.base' / 'LICENSE').write_bytes(license_text)
                (legal / 'java.desktop' / 'LICENSE').symlink_to('../java.base/LICENSE')
                (legal / 'LICENSE').symlink_to('java.desktop/LICENSE')
                shared = resources / 'shared'
                shared.mkdir()
                (shared / 'asset').write_bytes(b'shared asset')
                (shared / 'license').symlink_to('../packages/jdk-new/legal/java.base/LICENSE')
                (resources / 'shared-alias').symlink_to('shared', target_is_directory=True)
                executables = app / 'Contents' / 'MacOS'
                executables.mkdir()
                (executables / 'launcher').write_bytes(b'launcher')
                (executables / 'launcher').chmod(0o755)
                (executables / 'Defold').symlink_to('launcher')
                Path('target/editor').mkdir(parents=True)
                options = SimpleNamespace(codesign=codesign)

                def snapshot():
                    files = {}
                    for root, dirs, names in os.walk(app):
                        for name in dirs + names:
                            self.assertFalse((Path(root) / name).is_symlink())
                        for name in names:
                            file = Path(root) / name
                            files[file.as_posix()] = (file.read_bytes(), stat.S_IMODE(file.stat().st_mode))
                    return files

                signed_files = []
                with mock.patch.object(bundle, 'sign', side_effect=lambda *_: signed_files.append(snapshot())) as sign, \
                        mock.patch.object(bundle, 'create_dmg', side_effect=lambda *_: snapshot()) as create_dmg:
                    bundle.finish_bundle(str(app), 'arm64-macos', options)
                self.assertEqual(int(codesign), sign.call_count)
                create_dmg.assert_called_once_with(str(app), options, 'arm64-macos')
                files = snapshot()
                if codesign:
                    self.assertEqual(files, signed_files[0])
                with zipfile.ZipFile('target/editor/Defold-arm64-macos.zip') as archive:
                    self.assertEqual(set(files), set(archive.namelist()))
                    for name, (contents, mode) in files.items():
                        entry = archive.getinfo(name)
                        self.assertTrue(stat.S_ISREG(entry.external_attr >> 16))
                        self.assertEqual(mode, stat.S_IMODE(entry.external_attr >> 16))
                        self.assertEqual(contents, archive.read(entry))
                    self.assertEqual(license_text, archive.read((legal / 'java.desktop' / 'LICENSE').as_posix()))
                    self.assertEqual(license_text, archive.read((resources / 'shared-alias' / 'license').as_posix()))
                    self.assertEqual(b'launcher', archive.read((executables / 'Defold').as_posix()))

    # Reject missing symlink targets before signing instead of shipping link paths as updater file contents.
    def test_broken_symlink_stops_finalization_before_signing(self):
        with tempfile.TemporaryDirectory() as directory, contextlib.chdir(directory):
            app = Path('Defold.app')
            app.mkdir()
            link = app / 'LICENSE'
            link.symlink_to('missing-license')
            Path('target/editor').mkdir(parents=True)
            with mock.patch.object(bundle, 'sign') as sign, mock.patch.object(bundle, 'create_dmg') as create_dmg:
                with self.assertRaises(FileNotFoundError):
                    bundle.finish_bundle(str(app), 'arm64-macos', SimpleNamespace(codesign=True))
            sign.assert_not_called()
            create_dmg.assert_not_called()
            self.assertTrue(link.is_symlink())


if __name__ == '__main__':
    unittest.main()
