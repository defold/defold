import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ci'))

import editor_only


class EditorOnlyTests(unittest.TestCase):
    head = 'a' * 40
    engine = 'b' * 40

    def setUp(self):
        self.enterContext(mock.patch.dict(os.environ, {
            'GITHUB_SHA': self.head, 'GITHUB_REF_NAME': 'editor/feature',
            'GITHUB_REPOSITORY': 'defold/defold',
            'GITHUB_RUN_ID': '100', 'DM_ARCHIVE_DOMAIN': 'example.invalid'}))

    # Skipping the selector job used to skip Bob, SDK and editor jobs on manual and release builds.
    def test_full_build_keeps_selector_job(self):
        import yaml

        workflow = Path(__file__).resolve().parents[1] / '.github/workflows/main-ci.yml'
        selector = yaml.safe_load(workflow.read_text())['jobs']['select-engine']
        self.assertEqual("github.event_name != 'pull_request'", selector['if'])
        steps = {step['id']: step for step in selector['steps'] if 'id' in step}
        self.assertIn("github.event_name == 'push'", steps['history']['if'])
        self.assertNotIn('github.event.created', steps['history']['if'])
        self.assertIn('!github.event.deleted', steps['history']['if'])
        self.assertIn("!startsWith(github.ref, 'refs/heads/contrib/')", steps['history']['if'])
        for branch in ('dev', 'beta', 'master'):
            self.assertIn(f"github.ref_name != '{branch}'", steps['history']['if'])
        self.assertTrue(steps['history']['continue-on-error'])
        self.assertTrue(steps['select']['continue-on-error'])
        self.assertEqual("steps.history.outcome == 'success'", steps['select']['if'])

    # Only editor files may change, and both sides of renames must be checked.
    def test_change_filter(self):
        for paths, expected in (
            ([], False),
            (['editor/src/clj/editor/app_view.clj', 'editor/test/a b.clj'], True),
            (['editor/resources/scene.fxml', 'editor/styling/main.scss', 'editor/README_BUILD.md'], True),
            (['editor/src/java/com/defold/editor/Main.java'], True),
            (['editor/test/moved', 'engine/old'], False),
            (['editor/test/test.clj', 'com.dynamo.cr/build.gradle'], False),
            (['editor/src/docs/editor/docs.clj'], False),
            (['editor/src/clj/editor/editor_extensions/docs.clj'], False),
            (['editor/src/clj/editor/util.clj'], False),
            (['editor/project.clj'], False),
            (['editor/scripts/bundle.py'], False),
            (['.github/workflows/main-ci.yml'], False),
        ):
            diff = b''.join(os.fsencode(path) + b'\0' for path in paths)
            with self.subTest(paths=paths), mock.patch.object(subprocess, 'check_output', return_value=diff) as git:
                self.assertEqual(expected, editor_only.only_editor_changes(self.engine, self.head))
                self.assertIn('--no-renames', git.call_args.args[0])

    # A previous build can be on the current branch, dev or another feature branch.
    def test_full_build_by_commit(self):
        passed = [{'name': name, 'conclusion': 'success'} for name in ('build-bob', 'test-bob', 'build-sdk')]
        run = {'id': 99, 'head_sha': self.engine, 'head_branch': 'dev',
               'head_repository': {'full_name': 'defold/defold'}}
        for branch in ('dev', 'editor/feature', 'another-feature'):
            responses = [{'workflow_runs': [dict(run, head_branch=branch)]}, {'jobs': passed}]
            with self.subTest(branch=branch), mock.patch.object(editor_only, 'github', side_effect=responses) as api:
                self.assertTrue(editor_only.has_full_build(self.engine))
                self.assertEqual([
                    mock.call('actions/workflows/main-ci.yml/runs', head_sha=self.engine, event='push',
                              status='success', per_page=20),
                    mock.call('actions/runs/99/jobs', per_page=100)], api.call_args_list)

    # An unrelated, external, stable or incomplete build must never supply engine artifacts.
    def test_ineligible_runs(self):
        run = {'id': 99, 'head_sha': self.engine, 'head_branch': 'dev',
               'head_repository': {'full_name': 'defold/defold'}}
        runs = [dict(run, id=100), dict(run, id=101), dict(run, head_sha=self.head),
                dict(run, head_branch='contrib/123'), dict(run, head_branch='master'),
                dict(run, head_repository={'full_name': 'someone/defold'}), run]
        jobs = [{'name': name, 'conclusion': 'success'} for name in ('build-bob', 'test-bob')]
        jobs.append({'name': 'build-sdk', 'conclusion': 'skipped'})
        with mock.patch.object(editor_only, 'github', side_effect=[{'workflow_runs': runs}, {'jobs': jobs}]):
            self.assertFalse(editor_only.has_full_build(self.engine))

    # Exercise real Git trees for a new branch, a second push and a mixed push with an editor-only tip.
    def test_first_and_subsequent_pushes(self):
        def git(*args):
            return subprocess.check_output(['git', '-c', 'user.name=CI', '-c', 'user.email=ci@example.invalid',
                                            '-c', 'commit.gpgSign=false', *args], text=True).strip()

        def commit(filename, contents):
            Path(filename).write_text(contents)
            git('add', filename)
            git('commit', '-qm', contents)
            os.environ['GITHUB_SHA'] = git('rev-parse', 'HEAD')
            return os.environ['GITHUB_SHA']

        with tempfile.TemporaryDirectory() as directory, contextlib.chdir(directory), \
                mock.patch.object(editor_only, 'archive_available') as archive, \
                mock.patch.object(editor_only, 'has_full_build', return_value=True) as built:
            git('init', '-q', '-b', 'dev')
            base = commit('VERSION', 'base')
            git('switch', '-qc', 'editor/feature')
            Path('editor').mkdir()
            first = commit('editor/README.md', 'first')
            archive.side_effect = lambda sha: sha == base
            self.assertEqual(base, editor_only.select_engine())
            built.assert_called_once_with(base)

            commit('editor/README.md', 'second')
            self.assertEqual(base, editor_only.select_engine())
            archive.side_effect = lambda sha: sha in (first, base)
            self.assertEqual(first, editor_only.select_engine())

            mixed = commit('VERSION', 'changed')
            commit('editor/README.md', 'third')
            archive.reset_mock()
            self.assertIsNone(editor_only.select_engine())
            archive.assert_called_once_with(mixed)

    # A merged dev build may be nearer than the first parent's base. Visit a shared base only once.
    def test_merge_and_history_boundary(self):
        left, right, older = 'c' * 40, 'd' * 40, 'e' * 40
        history = (f'{self.head} {left} {right}\n{left} {self.engine}\n'
                   f'{right} {self.engine}\n{self.engine} {older}\n')
        with mock.patch.object(subprocess, 'check_output', return_value=history), \
                mock.patch.object(editor_only, 'only_editor_changes', return_value=True):
            self.assertEqual([left, right, self.engine], list(editor_only.compatible_ancestors(self.head)))

    # An expired launcher, Bob JAR or SDK must invalidate the archive before editor jobs start.
    def test_archive_check(self):
        for missing in ('', 'bob/bob.jar', 'engine/defoldsdk.zip', 'engine/x86_64-win32/launcher.exe'):
            def open_url(request, timeout):
                self.assertEqual('HEAD', request.get_method())
                if request.full_url.endswith('/' + missing):
                    raise editor_only.HTTPError(request.full_url, 404, 'Not found', {}, None)
                response = mock.MagicMock()
                response.status = 200
                response.geturl.return_value = request.full_url
                response.headers = {'Content-Length': '4096'}
                return contextlib.nullcontext(response)

            with self.subTest(missing=missing), mock.patch.object(editor_only, 'urlopen', open_url):
                self.assertEqual(not missing, editor_only.archive_available(self.engine))

    # Bob from a stable archive would switch the feature editor to the production build server.
    def test_stable_redirect(self):
        response = mock.Mock(status=200, headers={'Content-Length': '4096'})
        response.geturl.return_value = f'https://example.invalid/archive/stable/{self.engine}/bob/bob.jar'
        with mock.patch.object(editor_only, 'urlopen', return_value=contextlib.nullcontext(response)) as open_url:
            self.assertFalse(editor_only.archive_available(self.engine))
            self.assertEqual(1, open_url.call_count)

    # API and network errors must leave the engine SHA unset so a full build runs.
    def test_lookup_failure(self):
        with tempfile.TemporaryDirectory() as directory, contextlib.redirect_stdout(io.StringIO()):
            output = Path(directory) / 'outputs'
            with mock.patch.dict(os.environ, {'GITHUB_OUTPUT': str(output)}), \
                    mock.patch.object(editor_only, 'select_engine', side_effect=TimeoutError()):
                editor_only.main()
            self.assertFalse(output.exists())
