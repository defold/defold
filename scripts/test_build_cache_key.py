from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'ci'))

import cache_key


class EditorLibraryDownloadTests(unittest.TestCase):
    # Match the archive name written by Bob's Library.fetch, never a partial download or test output.
    def test_selects_pinned_archives_only(self):
        project = '''
        ["-Ddefold.extension.rive.url=https://github.com/defold/extension-rive/archive/refs/tags/13.2.2.zip"
         "-Ddefold.extension.local.url=http://localhost:9000/example.zip"
         "-Ddefold.extension.latest.url=https://github.com/defold/extension-test/archive/refs/heads/main.zip"
         ;; "-Ddefold.extension.old.url=https://github.com/defold/extension-old/archive/refs/tags/1.zip"
         "-Ddefold.extension.other.url=https://github.com/other/extension-test/archive/refs/tags/1.zip"]
        '''
        paths = cache_key.editor_library_paths(project)
        self.assertEqual(['editor/tmp/lib/f7323b8fa432227eaa958e3e6a676b2f003dd512-*.zip'], paths)
        self.assertNotEqual(paths, cache_key.editor_library_paths(project.replace('13.2.2', '13.2.3')))

    # The dependency set should remain stable when project options change order or repeat.
    def test_extension_archive_paths_are_deterministic(self):
        a = '"-Ddefold.extension.teal.url=https://github.com/defold/extension-teal/archive/refs/tags/v1.6.zip"'
        b = '"-Ddefold.extension.lua-preprocessor.url=https://github.com/defold/extension-lua-preprocessor/archive/refs/tags/1.2.0.zip"'
        paths = cache_key.editor_library_paths(a + ' ' + b)
        self.assertEqual(2, len(paths))
        self.assertEqual(paths, cache_key.editor_library_paths(' '.join([b, a, b])))
        self.assertEqual([], cache_key.editor_library_paths(''))


if __name__ == '__main__':
    unittest.main()
