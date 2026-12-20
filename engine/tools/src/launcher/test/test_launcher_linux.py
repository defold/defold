"""Exercise the Linux launcher's JVM environment and relaunch behavior."""

import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import unittest


def find_utf8_locale(category, env):
    probe = ("import locale, sys\n"
             "locale.setlocale(getattr(locale, sys.argv[1]), sys.argv[2])\n"
             "print(locale.nl_langinfo(locale.CODESET))")
    for candidate in ("C.UTF-8", "en_US.UTF-8"):
        result = subprocess.run([sys.executable, "-c", probe, category, candidate], env=env,
                                capture_output=True, text=True, timeout=15)
        if result.returncode == 0 and result.stdout.strip() == "UTF-8":
            return candidate
    return None


class LauncherTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="defold-launcher-linux-")
        self.addCleanup(directory.cleanup)
        self.directory = Path(directory.name).resolve()
        self.install = self.directory / "Defold Install"
        self.install.mkdir()
        self.working = self.directory / "working"
        self.working.mkdir()
        self.launcher = self.install / "Defold"
        shutil.copy2(LAUNCHER, self.launcher)
        java = self.install / "Java Stub"
        java.write_text('''#!/bin/sh
if [ -n "$LAUNCHER_TEST_PID_FILE" ]; then printf '%s' "$$" > "$LAUNCHER_TEST_PID_FILE"; fi
printf 'arg=%s\n' "$@"
exit 0
''')
        java.chmod(0o755)
        (self.install / "config").write_text(
            "[launcher]\n"
            "java = ${bootstrap.resourcespath}/Java Stub\n"
            "jar = ${bootstrap.resourcespath}/editor.jar\n"
            "vmargs = -Ddefold.launcherpath=${bootstrap.launcherpath}\n"
            "main = EditorMain\n")

    def check_relaunch(self, command, search_path=None):
        env = dict(os.environ)
        if search_path is not None:
            env["PATH"] = search_path
        result = subprocess.run([command], cwd=self.working, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, timeout=15)
        self.assertEqual(0, result.returncode, result.stdout)
        prefix = "arg=-Ddefold.launcherpath="
        paths = [line[len(prefix):] for line in result.stdout.splitlines()
                 if line.startswith(prefix)]
        self.assertEqual(1, len(paths), result.stdout)
        self.assertTrue(Path(paths[0]).is_absolute(), result.stdout)
        self.assertEqual(self.launcher, Path(paths[0]).resolve())
        env["PATH"] = ""
        child = subprocess.run([paths[0], "--project=path with spaces/game.project"],
                               cwd=self.directory, env=env, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, timeout=15)
        self.assertEqual(0, child.returncode, child.stdout)
        self.assertIn("arg=EditorMain\n", child.stdout)
        self.assertIn("arg=--project=path with spaces/game.project\n", child.stdout)

    # Simulate the old editor closing the new launcher's output pipe on restart.
    # Logging must not kill the launcher with SIGPIPE; the PID file verifies
    # that the Java stub starts in the original process despite the closed pipe.
    def test_restart_survives_closed_output_pipe(self):
        pid_file = self.directory / "java.pid"
        env = dict(os.environ, LAUNCHER_TEST_PID_FILE=str(pid_file))
        read_end, write_end = os.pipe()
        os.close(read_end)
        try:
            process = subprocess.Popen([str(self.launcher)], env=env,
                                       stdout=write_end, stderr=subprocess.STDOUT,
                                       start_new_session=True)
        finally:
            os.close(write_end)
        with process:
            try:
                code = process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                process.wait()
                self.fail("Launcher did not exit within 15 seconds")
        self.assertEqual(0, code)
        self.assertEqual(str(process.pid), pid_file.read_text())

    # Absolute launches must preserve their executable path across a relaunch.
    def test_absolute_launch(self):
        self.check_relaunch(str(self.launcher))

    # A relative invocation outside the install directory must survive a new cwd.
    def test_relative_launch(self):
        self.check_relaunch(os.path.relpath(self.launcher, self.working))

    # PATH lookup must locate both the config and the executable for a relaunch.
    def test_absolute_path_entry(self):
        self.check_relaunch("Defold", str(self.install))

    # A relative PATH entry must be resolved before a subsequent cwd change.
    def test_relative_path_entry(self):
        self.check_relaunch("Defold", os.path.relpath(self.install, self.working))

    # A UTF-8 fallback must work for the category being set, even on a partial locale installation.
    def test_filename_locale(self):
        (self.install / "Java Stub").write_text(
            "#!/bin/sh\n"
            "locale charmap\n"
            'echo "LC_ALL=$LC_ALL LC_CTYPE=$LC_CTYPE"\n')
        env = {key: value for key, value in os.environ.items()
               if key != "LANG" and not key.startswith("LC_")}
        ctype_fallback = find_utf8_locale("LC_CTYPE", env)
        all_fallback = find_utf8_locale("LC_ALL", env)
        valid_lang = all_fallback or "C"
        cases = [
            ({}, "", ctype_fallback),
            ({"LANG": valid_lang, "LC_ALL": "C"}, all_fallback, ""),
            ({"LANG": "missing_Defold_locale"}, all_fallback, ""),
            ({"LANG": valid_lang, "LC_MESSAGES": "missing_Defold_locale"}, all_fallback, ""),
            ({"LANG": valid_lang, "LC_CTYPE": "POSIX"}, "", ctype_fallback),
            ({"LANG": valid_lang, "LC_CTYPE": "missing_Defold_locale"}, "", ctype_fallback),
        ]
        if all_fallback is not None:
            cases.append(({"LANG": all_fallback}, "", ""))

        for variables, lc_all, lc_ctype in cases:
            with self.subTest(variables=variables):
                output = subprocess.check_output([self.launcher], cwd=self.working, env={**env, **variables},
                                                 stderr=subprocess.STDOUT, text=True, timeout=15)
                lines = output.splitlines()
                if lc_all is None or lc_ctype is None:
                    self.assertIn("Failed to configure a UTF-8 locale for editor filenames", output)
                    lc_all = variables.get("LC_ALL", "")
                    lc_ctype = variables.get("LC_CTYPE", "")
                else:
                    self.assertIn("UTF-8", lines)
                self.assertIn(f"LC_ALL={lc_all} LC_CTYPE={lc_ctype}", lines)


if __name__ == "__main__":
    LAUNCHER = Path(sys.argv.pop(1)).resolve()
    unittest.main()
