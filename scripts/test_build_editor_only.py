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
            'GITHUB_RUN_ID': '100', 'DM_ARCHIVE_DOMAIN': 'example.invalid'}))

    # Skipping the selector job used to skip Bob, SDK and editor jobs on manual and release builds.
    def test_full_build_keeps_selector_job(self):
        import yaml

        workflow = Path(__file__).resolve().parents[1] / '.github/workflows/main-ci.yml'
        selector = yaml.safe_load(workflow.read_text())['jobs']['select-engine']
        self.assertEqual("github.event_name != 'pull_request'", selector['if'])
        steps = {step['id']: step for step in selector['steps'] if 'id' in step}
        self.assertIn("github.event_name == 'push'", steps['history']['if'])
        for branch in ('dev', 'beta', 'master'):
            self.assertIn(f"github.ref_name != '{branch}'", steps['history']['if'])
        self.assertTrue(steps['history']['continue-on-error'])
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

    # Follow a series of editor pushes back to the same branch's most recent complete build.
    def test_previous_runs(self):
        runs = [{'id': number, 'head_branch': branch, 'head_sha': sha} for number, branch, sha in (
            (101, 'editor/feature', 'future'), (100, 'editor/feature', 'current'),
            (99, 'other', 'unrelated'), (98, 'editor/feature', 'editor-only'),
            (97, 'editor/feature', 'missing-sdk'), (96, 'editor/feature', self.engine))]
        passed = [{'name': name, 'conclusion': 'success'} for name in ('build-bob', 'test-bob', 'build-sdk')]
        responses = [{'workflow_runs': runs}, {'jobs': [{'name': 'build-bob', 'conclusion': 'skipped'}]},
                     {'jobs': passed[:-1]}, {'jobs': passed}]
        with mock.patch.object(editor_only, 'github', side_effect=responses) as github:
            self.assertEqual(self.engine, editor_only.last_full_build('editor/feature'))
            github.assert_has_calls([
                mock.call('actions/workflows/main-ci.yml/runs', branch='editor/feature', event='push',
                          status='success', per_page=20),
                mock.call('actions/runs/98/jobs', per_page=100),
                mock.call('actions/runs/97/jobs', per_page=100),
                mock.call('actions/runs/96/jobs', per_page=100)])

    # A previous change outside the editor must force a full build even if the latest commit is editor-only.
    def test_whole_diff_and_ancestry(self):
        for base, ancestor, editor_diff, archived, expected in (
            (self.engine, True, True, True, self.engine),
            (self.engine, True, False, True, None),
            (self.engine, False, True, True, None),
            (self.engine, True, True, False, None),
            (None, True, True, True, None),
            ('invalid', True, True, True, None),
        ):
            with self.subTest(base=base, ancestor=ancestor, editor_diff=editor_diff, archived=archived), \
                    mock.patch.object(editor_only, 'last_full_build', return_value=base), \
                    mock.patch.object(editor_only, 'only_editor_changes', side_effect=[True, editor_diff]) as diff, \
                    mock.patch.object(subprocess, 'run', return_value=mock.Mock(returncode=int(not ancestor))), \
                    mock.patch.object(editor_only, 'archive_available', return_value=archived) as archive:
                self.assertEqual(expected, editor_only.select_engine())
                if expected:
                    diff.assert_called_with(self.engine, self.head)
                    archive.assert_called_once_with(self.engine)
                elif not ancestor or not editor_diff:
                    archive.assert_not_called()

    # An expired launcher, Bob JAR or SDK must invalidate the archive before editor jobs start.
    def test_archive_check(self):
        for missing in ('', 'bob/bob.jar', 'engine/defoldsdk.zip', 'engine/x86_64-win32/launcher.exe'):
            def open_url(request, timeout):
                self.assertEqual('HEAD', request.get_method())
                response = mock.MagicMock()
                response.status = 404 if request.full_url.endswith('/' + missing) else 200
                response.headers = {'Content-Length': '4096'}
                return contextlib.nullcontext(response)

            with self.subTest(missing=missing), mock.patch.object(editor_only, 'urlopen', open_url):
                self.assertEqual(not missing, editor_only.archive_available(self.engine))

    # API and network errors must leave the engine SHA unset so a full build runs.
    def test_lookup_failure(self):
        with tempfile.TemporaryDirectory() as directory, contextlib.redirect_stdout(io.StringIO()):
            output = Path(directory) / 'outputs'
            with mock.patch.dict(os.environ, {'GITHUB_OUTPUT': str(output)}), \
                    mock.patch.object(editor_only, 'select_engine', side_effect=TimeoutError()):
                editor_only.main()
            self.assertFalse(output.exists())
