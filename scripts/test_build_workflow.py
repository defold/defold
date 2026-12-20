import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

import yaml


ROOT = Path(__file__).resolve().parents[1]
JOBS = yaml.safe_load((ROOT / '.github/workflows/main-ci.yml').read_text())['jobs']


def action_steps(name):
    return yaml.safe_load((ROOT / '.github/actions' / name / 'action.yml').read_text())['runs']['steps']


class MainWorkflowTests(unittest.TestCase):
    # A dispatch can build an older commit which lacks the actions used by the current workflow.
    @unittest.skipIf(os.name == 'nt', 'Exercise the workflow with a local Git remote and Bash')
    def test_dispatch_loads_actions_without_switching_the_build(self):
        step = next(step for step in JOBS['bld-eng']['steps']
                    if step.get('name') == 'Load workflow actions for the dispatched build')
        self.assertIn("github.event_name == 'repository_dispatch'", step['if'])
        for job in ('bld-eng', 'build-bob', 'test-bob', 'build-editor', 'test-editor-linux', 'test-editor-windows'):
            steps = JOBS[job]['steps']
            self.assertLess(steps.index(next(s for s in steps if s['name'] == 'Checkout')), steps.index(step), job)
            first_action = next(i for i, s in enumerate(steps) if s.get('uses', '').startswith('./.github/actions/'))
            self.assertLess(steps.index(step), first_action, job)

        with tempfile.TemporaryDirectory() as directory:
            origin = Path(directory) / 'origin'
            checkout = Path(directory) / 'checkout'
            origin.mkdir()

            def git(repo, *args):
                return subprocess.check_output(['git', '-c', 'user.name=CI', '-c', 'user.email=ci@example.invalid',
                                                '-c', 'commit.gpgSign=false', *args], cwd=repo, text=True).strip()

            git(origin, 'init', '-q')
            git(origin, 'config', 'uploadpack.allowFilter', 'true')
            (origin / 'VERSION').write_text('build')
            git(origin, 'add', '.')
            git(origin, 'commit', '-qm', 'build')
            build = git(origin, 'rev-parse', 'HEAD')
            git(origin, 'clone', '-q', '--depth=1', origin.as_uri(), str(checkout))

            action = Path('.github/actions/setup-macos/action.yml')
            (origin / action).parent.mkdir(parents=True)
            (origin / action).write_text('new action')
            (origin / 'VERSION').write_text('new version')
            git(origin, 'add', '.')
            git(origin, 'commit', '-qm', 'workflow')
            env = dict(os.environ, GITHUB_WORKFLOW_SHA=git(origin, 'rev-parse', 'HEAD'))
            result = subprocess.run(['bash', '-eo', 'pipefail', '-c', step['run']], cwd=checkout, env=env,
                                    capture_output=True, text=True)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertEqual(build, git(checkout, 'rev-parse', 'HEAD'))
            self.assertEqual('build', (checkout / 'VERSION').read_text())
            self.assertEqual('new action', (checkout / action).read_text())

    # Intel tests need working x86_64 execution even when the Rosetta installer reports success.
    @unittest.skipIf(os.name == 'nt', 'Rosetta setup runs in a macOS shell')
    def test_rosetta_install_retry(self):
        setup = next(step for step in JOBS['bld-eng']['steps'] if step.get('uses') == './.github/actions/setup-macos')
        self.assertEqual("runner.os == 'macOS'", setup['if'])
        self.assertEqual('${{ matrix.platform }}', setup['with']['platform'])
        step = next(step for step in action_steps('setup-macos') if step.get('name') == 'Install Rosetta for Intel macOS tests')
        self.assertEqual("inputs.platform == 'x86_64-macos'", step['if'])
        stubs = """
            attempts=0
            arch() {
                [[ "$*" == "-x86_64 /usr/bin/true" && $attempts -ge $READY_AFTER ]]
            }
            sudo() {
                [[ "$*" == "softwareupdate --install-rosetta --agree-to-license" ]] || exit 99
                echo install
                attempts=$((attempts + 1))
                [[ $attempts -gt $FAILURES ]]
            }
            sleep() { echo "sleep $1"; }
        """
        retry = ['install', 'sleep 10', 'install']
        for ready_after, failures, expected, calls in (
            (0, 0, 0, []),
            (1, 0, 0, ['install']),
            (1, 1, 0, ['install']),
            (2, 1, 0, retry),
            (3, 2, 1, retry),
            (3, 0, 1, retry),
        ):
            with self.subTest(ready_after=ready_after, failures=failures):
                env = dict(os.environ, READY_AFTER=str(ready_after), FAILURES=str(failures))
                result = subprocess.run(['bash', '-eo', 'pipefail', '-c', stubs + step['run']],
                                        env=env, capture_output=True, text=True)
                self.assertEqual(expected, result.returncode, result.stdout + result.stderr)
                self.assertEqual(calls, [line for line in result.stdout.splitlines() if not line.startswith('::')])

    # Contrib and repository dispatch builds must disable automatic tool caches as well as explicit cache steps.
    def test_engine_tool_caches_use_the_same_event_policy(self):
        steps = JOBS['bld-eng']['steps']
        cmake = next(step for step in steps if step.get('name') == 'Install CMake')
        policy = cmake['with']['useCloudCache']
        self.assertIn("github.event_name != 'repository_dispatch'", policy)
        for ref in ('github.ref', 'github.event.client_payload.branch', 'github.head_ref'):
            self.assertIn(f'startsWith({ref},', policy)
        for name in ('setup-android', 'setup-dotnet', 'build-external', 'setup-browser-tests'):
            step = next(s for s in steps if s.get('uses') == f'./.github/actions/{name}')
            self.assertEqual(policy, step['with']['cache'], name)
        cache, install, pin = action_steps('setup-dotnet')
        self.assertEqual("inputs.cache == 'true'", cache['if'])
        self.assertNotIn('if', install)
        self.assertNotIn('if', pin)
        node = next(s for s in action_steps('setup-wasm') if s.get('uses', '').startswith('actions/setup-node@'))
        self.assertEqual("inputs.platform == 'wasm-web'", node['if'])
        self.assertFalse(node['with']['package-manager-cache'])

    # Bob and the editor must obtain the engine outputs directly and initialize the Defold environment on cache hits.
    def test_cached_engine_dependencies_bootstrap_environment(self):
        if os.name == 'nt':
            # A bare bash can start the WSL launcher from System32. Use the
            # Git Bash installation that provided the CI shell's POSIX tools.
            cygpath = shutil.which('cygpath')
            bash = Path(cygpath).with_name('bash.exe') if cygpath else None
        else:
            bash = shutil.which('bash')
        if not bash:
            self.skipTest('CI bootstraps the build environment with Bash')

        restore = next(s for s in JOBS['build-bob']['steps'] if s.get('id') == 'engine-ext-cache')
        self.assertEqual('./.github/actions/restore-engine-dependencies', restore['uses'])
        for job in ('build-bob', 'test-bob', 'build-editor', 'test-editor-linux', 'test-editor-windows'):
            self.assertIn('bld-eng', JOBS[job]['needs'], job)
            self.assertIn(restore, JOBS[job]['steps'], job)
            fallback = next(s for s in JOBS[job]['steps'] if s.get('uses') == './.github/actions/build-external')
            self.assertEqual("steps.engine-ext-cache.outputs.cache-hit != 'true'", fallback['if'], job)
        for host, platform in (('Linux', 'x86_64-linux'), ('Windows', 'x86_64-win32')):
            for name in ('key', 'path'):
                output = JOBS['bld-eng']['outputs'][f'{host}-ext-cache-{name}']
                self.assertIn(f"matrix.platform == '{platform}'", output)
        download, step = action_steps('restore-engine-dependencies')
        self.assertTrue(download['continue-on-error'])
        self.assertEqual("steps.restore.outputs.cache-hit == 'true'", step['if'])
        self.assertNotIn('continue-on-error', step)
        with tempfile.TemporaryDirectory(prefix='cached environment ') as directory:
            root = Path(directory)
            (root / 'ci').mkdir()
            for name in ('scripts', 'build_tools'):
                shutil.copytree(ROOT / name, root / name,
                                ignore=shutil.ignore_patterns('__pycache__'))
            shutil.copy2(ROOT / 'VERSION', root / 'VERSION')
            cache = root / 'cache'
            cache.mkdir()
            (cache / 'cached-tool').write_text('restored')
            # A directory added by save_env must not select a different Python.
            shadow = root / 'tmp/dynamo_home/bin/python'
            shadow.parent.mkdir(parents=True)
            shadow.write_text('#!/bin/sh\nexit 49\n')
            shadow.chmod(0o755)
            env = os.environ.copy()
            for name in ('DEFOLD_HOME', 'DYNAMO_HOME', 'PYTHONPATH', 'JAVA_HOME'):
                env.pop(name, None)
            env['EXT_CACHE_PATH'] = str(cache)
            env['PATH'] = os.pathsep.join((str(Path(sys.executable).parent), env['PATH']))
            # Keep the real CLI startup checks, but replace destructive/expensive commands with a no-op.
            script = step['run'].replace('distclean install_ext_packages', 'wait_uploads')
            result = subprocess.run([bash, '-eo', 'pipefail', '-c', script], cwd=root, env=env,
                                    capture_output=True, text=True)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertEqual('restored', (root / 'tmp/dynamo_home/ext/cached-tool').read_text())

    # The engine and editor installs must retry a failed APT download once and propagate other errors.
    @unittest.skipIf(os.name == 'nt', 'APT setup runs in a Linux shell')
    def test_apt_download_retry(self):
        step = next(step for step in JOBS['build-editor']['steps'] if step.get('name') == 'Install dependencies')
        engine_install = next(step for step in JOBS['bld-eng']['steps']
                              if step.get('name') == 'Install dependencies' and step.get('if') == "runner.os == 'Linux'")
        self.assertEqual('ci/ci.sh install --platform=${{ matrix.platform }}', engine_install['env']['APT_SETUP'])
        self.assertEqual(step['run'], engine_install['run'])
        browser = next(s for s in action_steps("setup-browser-tests") if "run" in s)
        self.assertEqual(step["run"], browser["run"])
        sudo = """#!/bin/sh
            echo "$2"
            if [ "$2" != "$FAIL_AT" ]; then exit 0; fi
            if [ -e attempted ]; then exit "$RETRY_STATUS"; fi
            touch attempted
            echo "$APT_ERROR" >&2
            exit 100
        """
        fetch_error = 'E: Failed to fetch https://mirror.example/package.deb  Connection failed'
        for fail_at, message, retry_status, expected, calls in (
            ('', '', 0, 0, ['update', 'install']),
            ('install', fetch_error, 0, 0, ['update', 'install', 'backoff', 'update', 'install']),
            ('install', 'W: Failed to fetch https://mirror.example/Packages\nE: Unable to locate package clang',
             0, 0, ['update', 'install', 'backoff', 'update', 'install']),
            ('update', fetch_error, 100, 100, ['update', 'backoff', 'update']),
            ('install', 'E: Unable to locate package missing', 0, 100, ['update', 'install']),
        ):
            with self.subTest(fail_at=fail_at, message=message), tempfile.TemporaryDirectory() as directory:
                for name, content in (('sudo', sudo), ('sleep', '#!/bin/sh\necho backoff\n')):
                    path = Path(directory) / name
                    path.write_text(content)
                    path.chmod(0o755)
                env = dict(os.environ, **step['env'], GITHUB_WORKSPACE=str(ROOT), FAIL_AT=fail_at,
                           APT_ERROR=message, RETRY_STATUS=str(retry_status),
                           PATH=os.pathsep.join((directory, os.environ['PATH'])))
                result = subprocess.run(['bash', '-e', '-c', step['run']], env=env, cwd=directory,
                                        capture_output=True, text=True)
                self.assertEqual(expected, result.returncode, result.stdout + result.stderr)
                self.assertEqual(calls, [line for line in result.stdout.splitlines() if line in ('update', 'install', 'backoff')])

    # Keep release cache files in the sparse checkout and opt in to extension caching only for editor tests.
    def test_dependency_cache_scopes(self):
        steps = JOBS['bld-eng']['steps']
        policy = next(step for step in steps if step.get('name') == 'Install CMake')['with']['useCloudCache']
        for job in ('bld-eng', 'test-bob', 'build-editor', 'test-editor-linux', 'test-editor-windows', 'release'):
            steps = JOBS[job]['steps']
            cache = next(s for s in steps if s.get('uses') == './.github/actions/cache-dependencies')
            inputs = cache.get('with', {})
            self.assertEqual(job.startswith('test-editor-'), inputs.get('editor-libraries', False), job)
            self.assertEqual(job in ('bld-eng', 'test-editor-windows'), 'platform' in inputs, job)
            if job == 'release':
                checkout = next(s for s in steps if s.get('name') == 'Checkout')
                self.assertIn('/.github/actions/cache-dependencies/', checkout['with']['sparse-checkout'])
                self.assertIn("steps.release.outputs.should_release == 'true'", cache['if'])
                self.assertIn("github.event_name != 'repository_dispatch'", cache['if'])
            else:
                self.assertEqual(policy, cache['if'], job)

    # Contrib packaging needs all targets. Editor tests need just their host and the shared ARM64 output.
    def test_contrib_engine_artifacts(self):
        upload = next(s for s in JOBS['bld-eng']['steps'] if s.get('with', {}).get('name') == 'dynamo-home-${{ matrix.platform }}')
        for job, platform, share in (
            ('build-bob', None, False),
            ('build-editor', None, True),
            ('test-editor-linux', 'x86_64-linux', True),
            ('test-editor-windows', '${{ matrix.platform }}', True),
        ):
            steps = JOBS[job]['steps']
            fetch = next(s for s in steps if s.get('uses') == './.github/actions/download-engine-artifacts')
            self.assertEqual(upload['if'], fetch['if'], job)
            inputs = fetch.get('with', {})
            self.assertEqual(platform, inputs.get('platform'), job)
            self.assertEqual(share, inputs.get('include-share', False), job)
        targets, host, chmod, shared = action_steps('download-engine-artifacts')
        self.assertEqual('dynamo-home-*', targets['with']['pattern'])
        self.assertTrue(targets['with']['merge-multiple'])
        self.assertEqual('dynamo-home-${{ inputs.platform }}', host['with']['name'])
        self.assertEqual("runner.os != 'Windows'", chmod['if'])
        self.assertEqual('engine-share', shared['with']['name'])
        self.assertEqual('tmp/dynamo_home/share', shared['with']['path'])
