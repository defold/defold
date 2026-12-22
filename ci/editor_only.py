"""Find the nearest compatible engine build in an editor-only push's history."""

from collections import deque
from concurrent.futures import ThreadPoolExecutor
from http.client import HTTPException
import json
import os
import re
import subprocess
from urllib.error import HTTPError
from urllib.parse import urlencode
from urllib.request import Request, urlopen

from ci import release_settings_for_branch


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


def compatible_ancestors(head):
    # Walk both parents of merges, nearest first. A branch's first push can
    # start on dev or another feature branch, even if its tip has moved on.
    history = subprocess.check_output(
        ['git', 'rev-list', '--parents', '--max-count=50', head], text=True)
    parents = {sha: rest for sha, *rest in map(str.split, history.splitlines())}
    pending = deque(parents.pop(head))
    while pending:
        sha = pending.popleft()
        # A missing entry is outside the checkout or already visited.
        older = parents.pop(sha, None)
        if older is None:
            continue
        # A revert can make an older tree compatible again.
        pending.extend(older)
        if only_editor_changes(sha, head):
            yield sha


def github(path, **params):
    url = f'repos/{os.environ["GITHUB_REPOSITORY"]}/{path}?{urlencode(params)}'
    return json.loads(subprocess.check_output(['gh', 'api', url], timeout=15))


def full_build_channel(sha, producer):
    # Bob and the combined SDK both depend on the whole engine matrix.
    runs = github('actions/workflows/main-ci.yml/runs', head_sha=sha, event='push',
                  status='success', per_page=20)['workflow_runs']
    for run in runs:
        branch = run['head_branch']
        if (run['head_sha'] != sha or run['id'] >= int(os.environ['GITHUB_RUN_ID'])
                or f'{run["id"]}/{run["run_attempt"]}' != producer
                or run['head_repository']['full_name'] != os.environ['GITHUB_REPOSITORY']
                or not branch or branch == 'master' or branch.startswith('contrib/')):
            continue
        jobs = github(f'actions/runs/{run["id"]}/jobs', per_page=100)['jobs']
        passed = {job['name'] for job in jobs if job['conclusion'] == 'success'}
        if {'build-bob', 'test-bob', 'build-sdk'} <= passed:
            return release_settings_for_branch(branch)[0]


def has_verified_archive(sha):
    domain = os.environ['DM_ARCHIVE_DOMAIN']

    def source(path):
        url = f'https://{domain}/archive/{sha}/{path}'
        try:
            with urlopen(Request(url, method='HEAD'), timeout=10) as response:
                producer = response.headers.get('x-amz-meta-github-run')
                if producer and response.status == 200 and int(response.headers['Content-Length']) > 1:
                    return producer, response.geturl()
        except HTTPError as error:
            error.close()
            if error.code != 404:
                raise

    # Most intervening commits have no archived Bob. Check it before querying
    # GitHub or requesting the other files.
    bob = source('bob/bob.jar')
    if not bob:
        return False
    producer, bob_url = bob
    channel = full_build_channel(sha, producer)
    if not channel:
        return False
    archive_root = f'https://{domain}/archive/{channel}/{sha}/'
    if bob_url != archive_root + 'bob/bob.jar':
        return False

    # A previous CI success can outlive its archive. Check the files used by
    # local-jars, ref-doc, pack, the launchers and the native extension tests.
    paths = ['engine/share/java/dmengine.jar', 'engine/share/ref-doc.zip', 'engine/defoldsdk.zip']
    for platform, extension in [('x86_64-linux', 'so'), ('x86_64-win32', 'dll'),
                                ('x86_64-macos', 'dylib'), ('arm64-macos', 'dylib')]:
        windows = extension == 'dll'
        root = f'engine/{platform}/'
        paths.append(root + ('launcher.exe' if windows else 'launcher'))
        if windows:
            paths.append(root + 'launcher_console.exe')
        paths.append(root + ('dmengine.pdb' if windows else 'dmengine'))
        for library in ('dmengine', 'particle', 'mouse_capture'):
            paths.append(root + ('' if windows else 'lib') + f'{library}_shared.{extension}')

    # A partial rebuild can replace individual files, even on the same channel.
    def matches_build(path):
        return source(path) == (producer, archive_root + path)

    with ThreadPoolExecutor(max_workers=6) as pool:
        return all(pool.map(matches_build, paths))


def select_engine():
    for sha in compatible_ancestors(os.environ['GITHUB_SHA']):
        if has_verified_archive(sha):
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
