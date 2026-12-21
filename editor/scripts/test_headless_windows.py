"""Run with python editor/scripts/test_headless_windows.py PATH/Defold-console.exe."""

import ctypes
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time
import urllib.request


# Exercise the packaged console launcher and JVM together. A stdin "stop"
# command misses the intermittent abnormal exit after a real Ctrl+C.
def check_ctrl_c(launcher, directory):
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    processes = (ctypes.c_ulong * 1)()
    if kernel.GetConsoleProcessList(processes, 1) != 1 or processes[0] != os.getpid():
        raise RuntimeError("The test requires its own console")
    kernel.SetConsoleCtrlHandler(None, False)
    signal.signal(signal.SIGINT, lambda *_: None)

    project_dir = directory / "project"
    project_dir.mkdir()
    project = project_dir / "game.project"
    project.write_text("[project]\ntitle = Ctrl C\n[bootstrap]\nmain_collection = /main.collectionc\n"
                       "[input]\ngame_binding = /game.input_bindingc\n")
    (project_dir / "main.collection").write_text('name: "main"\n')
    (project_dir / "game.input_binding").touch()
    port = project_dir / ".internal/editor.port"
    token = project_dir / ".internal/editor.token"
    log = directory / "console.log"
    home = directory.as_posix()
    env = dict(os.environ, APPDATA=home, LOCALAPPDATA=home, DEFOLD_UNPACK_PATH=str(directory / "unpack"),
               JDK_JAVA_OPTIONS=f'"-Duser.home={home}" "-Ddefold.log.dir={home}"')
    args = [launcher, "--headless", "--port", "0", "--preferences",
            directory / "prefs.editor_settings", project]
    with log.open("wb") as output, subprocess.Popen(
            args, cwd=directory, env=env, stdin=subprocess.PIPE,
            stdout=output, stderr=subprocess.STDOUT) as editor:
        try:
            deadline = time.monotonic() + 120
            while not (port.is_file() and token.is_file() and b"project loaded" in log.read_bytes()):
                if time.monotonic() >= deadline:
                    raise TimeoutError("Editor did not finish loading the project")
                try:
                    code = editor.wait(timeout=0.1)
                except subprocess.TimeoutExpired:
                    continue
                raise RuntimeError(f"Editor exited before startup finished (0x{code:08X})")

            url = f"http://127.0.0.1:{int(port.read_text())}/openapi.json"
            with urllib.request.urlopen(url, timeout=5) as response:
                if response.status != 200:
                    raise RuntimeError(f"Unexpected HTTP status {response.status}")

            # Group zero broadcasts only within this worker's private console.
            if not kernel.GenerateConsoleCtrlEvent(signal.CTRL_C_EVENT, 0):
                raise ctypes.WinError(ctypes.get_last_error())
            code = editor.wait(timeout=30)
            if code != 130:
                raise AssertionError(f"Expected exit 130 after Ctrl+C, got 0x{code:08X}")
            if port.exists() or token.exists():
                raise AssertionError("Editor left its port or token file behind")
        finally:
            if editor.poll() is None:
                subprocess.run(["taskkill", "/PID", str(editor.pid), "/T", "/F"], check=True)


if __name__ == "__main__":
    if sys.platform != "win32" or len(sys.argv) < 2 or sys.argv[2:] not in ([], ["--private-console"]):
        sys.exit(__doc__)
    executable = Path(sys.argv[1]).resolve(strict=True)
    if sys.argv[2:] == ["--private-console"]:
        with tempfile.TemporaryDirectory(prefix="defold-ctrl-c-", ignore_cleanup_errors=True) as temp:
            check_ctrl_c(executable, Path(temp))
    else:
        child = subprocess.run([sys.executable, __file__, executable, "--private-console"],
                               creationflags=subprocess.CREATE_NEW_CONSOLE,
                               stdin=subprocess.DEVNULL, capture_output=True)
        sys.stderr.buffer.write(child.stderr)
        sys.exit(child.returncode)
