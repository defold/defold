import os
from pathlib import Path
import subprocess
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
        for name in ('setup-android', 'setup-dotnet', 'build-external'):
            step = next(s for s in steps if s.get('uses') == f'./.github/actions/{name}')
            self.assertEqual(policy, step['with']['cache'], name)
        cache, install, pin = action_steps('setup-dotnet')
        self.assertEqual("inputs.cache == 'true'", cache['if'])
        self.assertNotIn('if', install)
        self.assertNotIn('if', pin)
        node = next(s for s in action_steps('setup-wasm') if s.get('uses', '').startswith('actions/setup-node@'))
        self.assertEqual("inputs.platform == 'wasm-web'", node['if'])
        self.assertFalse(node['with']['package-manager-cache'])
