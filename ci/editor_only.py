"""Find a complete engine from this feature branch for an editor-only push."""

from concurrent.futures import ThreadPoolExecutor
from http.client import HTTPException
import json
import os
import re
import subprocess
from urllib.parse import urlencode
from urllib.request import Request, urlopen


# Keep the allowlist narrow. In particular, the ARM Linux engine build generates
# ref-doc.zip from editor/src/docs and the editor extension documentation.
EDITOR_DIRS = ('editor/src/clj/editor/', 'editor/src/java/', 'editor/test/',
               'editor/resources/', 'editor/styling/', 'editor/bundle-resources/')


def only_editor_changes(base, head):
    # Use the actual trees, not a possibly truncated list from the push event.
    # Reporting renames as delete/add checks both sides of a move.
    diff = subprocess.check_output(['git', 'diff', '--name-only', '--no-renames',
                                    '-z', base, head, '--'])
    files = os.fsdecode(diff).split('\0')[:-1]
    return bool(files) and all(
        (path.startswith(EDITOR_DIRS) or re.fullmatch(r'editor/README\w*\.md', path))
        and not path.startswith('editor/src/clj/editor/editor_extensions/')
        and path != 'editor/src/clj/editor/util.clj' for path in files)


def github(path, **params):
    url = f'repos/{os.environ["GITHUB_REPOSITORY"]}/{path}?{urlencode(params)}'
    return json.loads(subprocess.check_output(['gh', 'api', url], timeout=15))


def last_full_build(branch):
    # Editor-only runs also succeed. Walk back to the run that actually built
    # Bob and the combined SDK, both of which depend on the whole engine matrix.
    runs = github('actions/workflows/main-ci.yml/runs', branch=branch, event='push',
                  status='success', per_page=20)['workflow_runs']
    for run in runs:
        if run['head_branch'] != branch or run['id'] >= int(os.environ['GITHUB_RUN_ID']):
            continue
        jobs = github(f'actions/runs/{run["id"]}/jobs', per_page=100)['jobs']
        passed = {job['name'] for job in jobs if job['conclusion'] == 'success'}
        if {'build-bob', 'test-bob', 'build-sdk'} <= passed:
            return run['head_sha']


def archive_available(sha):
    # A previous CI success can outlive its archive. Check the files used by
    # local-jars, ref-doc, pack, the launchers and the native extension tests.
    paths = ['bob/bob.jar', 'engine/share/java/dmengine.jar', 'engine/share/ref-doc.zip',
             'engine/defoldsdk.zip']
    for platform, extension in [('x86_64-linux', 'so'), ('x86_64-win32', 'dll'),
                                ('x86_64-macos', 'dylib'), ('arm64-macos', 'dylib')]:
        windows = extension == 'dll'
        root = f'engine/{platform}/'
        paths.append(root + ('launcher.exe' if windows else 'launcher'))
        paths.append(root + ('dmengine.pdb' if windows else 'dmengine'))
        for library in ('dmengine', 'particle', 'mouse_capture'):
            paths.append(root + ('' if windows else 'lib') + f'{library}_shared.{extension}')

    def available(path):
        url = f'https://{os.environ["DM_ARCHIVE_DOMAIN"]}/archive/{sha}/{path}'
        with urlopen(Request(url, method='HEAD'), timeout=10) as response:
            return response.status == 200 and int(response.headers['Content-Length']) > 1

    with ThreadPoolExecutor(max_workers=6) as pool:
        return all(pool.map(available, paths))


def select_engine():
    head = os.environ['GITHUB_SHA']
    if not only_editor_changes(head + '^', head):
        return
    sha = last_full_build(os.environ['GITHUB_REF_NAME'])
    if not sha or not re.fullmatch('[0-9a-f]{40}', sha):
        return
    # A rebase, a different branch history or a shallow boundary means a full build.
    if subprocess.run(['git', 'merge-base', '--is-ancestor', sha, head]).returncode:
        return
    if only_editor_changes(sha, head) and archive_available(sha):
        return sha


def main():
    try:
        engine = select_engine()
    except (OSError, ValueError, KeyError, TypeError, HTTPException, subprocess.SubprocessError) as error:
        print(f'Could not verify an earlier build ({error}).')
        engine = None
    if engine:
        print(f'Editor-only push. Using engine, SDK and Bob from {engine}.')
        with open(os.environ['GITHUB_OUTPUT'], 'a', encoding='utf-8') as output:
            print(f'engine-sha={engine}', file=output)
        with open(os.environ['GITHUB_STEP_SUMMARY'], 'a', encoding='utf-8') as summary:
            print(f'Editor-only build using engine, SDK and Bob from `{engine}`.', file=summary)
    else:
        print('Building the full engine, SDK and Bob for this commit.')


if __name__ == '__main__':
    main()
