"""Exercise the registered Lua and HTTP APIs against a controlled rendered frame."""

import argparse
from contextlib import contextmanager
from hashlib import sha256
from http.client import HTTPConnection
from io import BytesIO
import json
from pathlib import Path
import socket
import subprocess
import tempfile
from time import monotonic

from PIL import Image


class Host:
    def __init__(self, port):
        self.port = port
        self.instance = self.request("GET", "/screenshot/capabilities")["instance_id"]

    def request(self, method, path, expected=200, body=None, instance=None, content_type=None,
                *, request_content_type="application/json"):
        headers = {}
        if instance is not None:
            headers["X-Screenshot-Instance"] = instance
        if body is not None and request_content_type is not None:
            headers["Content-Type"] = request_content_type
        connection = HTTPConnection("127.0.0.1", self.port, timeout=5)
        try:
            connection.request(method, path, body, headers)
            response = connection.getresponse()
            data = response.read()
            allowed = expected if isinstance(expected, tuple) else (expected,)
            assert response.status in allowed, (method, path, response.status, data)
            if content_type is not None:
                assert response.getheader("Content-Type") == content_type
            if response.getheader("Content-Type") == "application/json":
                return json.loads(data)
            return data
        finally:
            connection.close()

    def capture(self, delay=None, expected=202, **options):
        if delay is not None:
            options["after_frames"] = delay
        return self.request("POST", "/screenshot/capture", expected, json.dumps(options), self.instance)

    def frame(self):
        self.request("GET", "/test/frame")

    def wait(self, path, pending):
        deadline = monotonic() + 5
        while monotonic() < deadline:
            result = self.request("GET", path, instance=self.instance)
            value = result["state"] if isinstance(result, dict) else result
            if value != pending:
                return result
        raise AssertionError(f"Timed out waiting for {path}")


@contextmanager
def running(executable, fixture, directory):
    with subprocess.Popen([executable, fixture], cwd=directory, stdout=subprocess.PIPE, text=True) as process:
        try:
            for line in process.stdout:
                if line.startswith("SCREENSHOT_PORT="):
                    host = Host(int(line.split("=")[1]))
                    break
            else:
                raise AssertionError(f"Test host exited before registration ({process.wait()})")
            yield host
            host.request("GET", "/test/quit")
            assert process.wait(timeout=5) == 0
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()


# Verifies frame scheduling, callback ownership, file lifetime and color conversion through both public APIs.
def test_capture(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        paths = json.loads(host.request("GET", "/test/paths"))
        assert set(paths) == {"/screenshot/capabilities", "/screenshot/capture", "/screenshot/status/{id}", "/screenshot/files/{id}"}
        assert set(paths["/screenshot/files/{id}"]["get"]["responses"]["200"]["content"]) == {"image/png", "application/octet-stream"}
        assert host.request("GET", "/screenshot/capabilities")["formats"] == ["png", "rgba8"]
        host.request("POST", "/screenshot/capture", 400)
        host.request("POST", "/screenshot/capture", 410, instance="old")
        for body in ['{"path":"host.png"}', '{"after_frames":601}', '{"after_frames":-1}',
                     '{"after_frames":0,"after_frames":0}', '{"after_frames":"1"}', '[]', '{']:
            host.request("POST", "/screenshot/capture", 400, body, host.instance)

        for options in ({"format": "raw"}, {"format": 1}, {"render_target": ""}, {"render_target": 7}):
            host.capture(expected=400, **options)
        host.capture(expected=404, render_target="/missing.render_targetc")

        receipt = host.capture(1)
        status_url = receipt["status_url"]
        assert receipt["state"] == "pending" and receipt["instance_id"] == host.instance
        assert host.capture(expected=409)["error"]["code"] == "screenshot_pending"
        assert b"pending" in host.request("GET", "/test/lua-start")
        host.frame()
        assert host.request("GET", status_url)["state"] == "pending"
        host.frame()
        done = host.wait(status_url, "pending")
        assert done["state"] == "complete" and (done["width"], done["height"]) == (5, 3)
        url = done["file"]["url"]
        data = host.request("GET", url)
        assert done["file"]["size"] == len(data) and done["file"]["sha256"] == sha256(data).hexdigest()
        with Image.open(BytesIO(data)) as image:
            assert image.format == "PNG" and image.mode == "RGBA" and image.size == (5, 3)
            for y in range(3):
                for x in range(5):
                    assert image.getpixel((x, y)) == (10 + x, 20 + y, 44, 183)
        host.request("DELETE", url, 410, instance="old")
        host.request("DELETE", url, 204, instance=host.instance)
        host.request("GET", url, 410)
        host.request("GET", status_url, 410)

        assert host.request("GET", "/test/lua-start") == b"accepted"
        host.capture(expected=409)
        host.frame()
        assert host.request("GET", "/test/lua-state") == b"pending"
        host.frame()
        assert host.wait("/test/lua-state", b"pending") == b"complete"
        assert host.request("GET", "/test/lua-frame") == b"44"
        assert (directory / "lua.png").read_bytes() == data

        assert host.request("GET", "/test/lua-bad-path") == b"accepted"
        host.frame()
        host.frame()
        assert host.wait("/test/lua-state", b"pending") == b"failed"
        host.request("GET", "/test/unsupported")
        host.capture(expected=501)
        assert not host.request("GET", "/screenshot/capabilities")["supported"]
        host.request("GET", "/test/ready")

        # A file capture still has a destination after its requesting script is gone.
        (directory / "lua.png").unlink()
        assert host.request("GET", "/test/lua-start") == b"accepted"
        host.request("GET", "/test/lua-invalid")
        host.frame()
        host.frame()
        # A newly accepted request proves the previous capture completed and its callback was dispatched or suppressed.
        deadline = monotonic() + 5
        while True:
            receipt = host.capture(expected=(202, 409))
            if "capture_id" in receipt:
                break
            assert monotonic() < deadline
        assert host.request("GET", "/test/lua-state") == b"pending"
        assert (directory / "lua.png").read_bytes() == data
        host.request("GET", "/test/ready")
        host.request("GET", "/test/read-failure")
        host.frame()
        failed = host.wait(receipt["status_url"], "pending")
        assert failed["state"] == "failed" and failed["error"]
        host.request("GET", f'/screenshot/files/{receipt["capture_id"]}', 409)
        host.request("GET", "/test/ready")
        retained = host.capture()
        host.frame()
        assert host.wait(retained["status_url"], "pending")["state"] == "complete"
        host.capture(600)
        old_instance = host.instance
    assert sorted(p.name for p in directory.iterdir()) == ["lua.png"]
    with running(executable, fixture, directory) as host:
        assert old_instance != host.instance
        host.request("POST", "/screenshot/capture", 410, instance=old_instance)
        (directory / "lua.png").unlink()
        assert host.request("GET", "/test/lua-start") == b"accepted"
        host.frame()
        host.request("GET", "/test/hold-encoder")
    assert (directory / "lua.png").read_bytes() == data


# JSON media types are case-insensitive and allow whitespace before parameters, but must match in full.
def test_capture_content_type(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        for value in ("Application/JSON", "application/json; charset=UTF-8",
                      "application/json ; charset=utf-8", "APPLICATION/JSON\t; charset=utf-8"):
            receipt = host.request("POST", "/screenshot/capture", 202, "{}", host.instance, request_content_type=value)
            host.request("DELETE", f'/screenshot/files/{receipt["capture_id"]}', 204, instance=host.instance)

        for value in (None, "text/plain", "application/jsonx", "application/json other"):
            error = host.request("POST", "/screenshot/capture", 415, "{}", host.instance, request_content_type=value)
            assert error["error"]["code"] == "unsupported_media_type"


# A failed PNG allocation releases the slot and leaves existing files intact.
def test_png_allocation_failure(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        host.request("GET", "/test/fail-png-allocation")
        pending = host.capture()
        host.frame()
        failed = host.wait(pending["status_url"], "pending")
        assert failed["state"] == "failed" and "Insufficient resources" in failed["error"]
        assert "file" not in failed and not list(directory.iterdir())

        path = directory / "lua.png"
        path.write_bytes(b"previous")
        host.request("GET", "/test/fail-png-allocation")
        assert host.request("GET", "/test/lua-start") == b"accepted"
        host.frame()
        host.frame()
        assert host.wait("/test/lua-state", b"pending") == b"failed"
        assert path.read_bytes() == b"previous"
        retry = host.capture()
        host.frame()
        assert host.wait(retry["status_url"], "pending")["state"] == "complete"


# Both the compressed encoder and the multi-block fallback must preserve every RGBA byte.
def test_png_scanlines(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        target = "/scene.render_targetc"
        for setup in ("/test/large-target", "/test/noisy-target"):
            host.request("GET", setup)
            pending = host.capture(render_target=target)
            host.frame()
            done = host.wait(pending["status_url"], "pending")
            png = host.request("GET", done["file"]["url"], content_type="image/png")
            assert sha256(png).hexdigest() == done["file"]["sha256"]
            pending = host.capture(render_target=target, format="rgba8")
            host.frame()
            raw = host.wait(pending["status_url"], "pending")
            pixels = host.request("GET", raw["file"]["url"])
            if setup == "/test/noisy-target":
                assert len(png) > len(pixels)
            else:
                assert len(png) < len(pixels)
            with Image.open(BytesIO(png)) as image:
                assert image.size == (done["width"], done["height"])
                assert image.mode == "RGBA" and image.tobytes() == pixels


# Throttling can stop extension updates after readback. HTTP must finish its own jobs without dispatching Lua.
def test_paused_updates(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        host.request("GET", "/test/pause-updates")

        # A failed readback is ready immediately. POST and DELETE must work without a status poll.
        host.request("GET", "/test/read-failure")
        first = host.capture()
        host.frame()
        second = host.capture()
        host.frame()
        host.request("DELETE", f"/screenshot/files/{second['capture_id']}", 204, instance=host.instance)
        assert host.request("GET", first["status_url"])["state"] == "failed"

        host.request("GET", "/test/ready")
        for output in ("png", "rgba8"):
            receipt = host.capture(format=output)
            host.frame()
            done = host.wait(receipt["status_url"], "pending")
            assert done["state"] == "complete"
            url = done["file"]["url"]
            data = host.request("GET", url)
            assert sha256(data).hexdigest() == done["file"]["sha256"]
            host.request("DELETE", url, 204, instance=host.instance)

        # The same readback failure in Lua must wait for an extension update to deliver its callback.
        host.request("GET", "/test/read-failure")
        assert host.request("GET", "/test/lua-raw") == b"accepted"
        host.frame()
        assert host.capture(expected=409)["error"]["code"] == "screenshot_pending"
        assert host.request("GET", "/test/lua-state") == b"pending"
        host.request("GET", "/test/resume-updates")
        assert host.wait("/test/lua-state", b"pending") == b"failed"
    assert not list(directory.iterdir())


# A skipped exact frame must fail on the first HTTP poll even if no extension update follows.
def test_paused_missed_frame(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        receipt = host.capture(frame=1040)
        host.request("GET", "/test/pause-updates")
        assert host.request("GET", receipt["status_url"])["state"] == "pending"
        host.request("GET", "/test/skip-frames")
        failed = host.request("GET", receipt["status_url"])
        assert failed["state"] == "failed" and failed["engine_frame"] == 1040, failed
        assert failed["error"] and "file" not in failed
        assert host.request("GET", "/test/lua-raw") == b"accepted"


# A deleted target must free the slot for the next POST without a status poll or an extension update.
def test_paused_deleted_target(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        receipt = host.capture(1, render_target="/scene.render_targetc", format="rgba8")
        host.request("GET", "/test/pause-updates")
        host.request("GET", "/test/delete-target")
        retry = host.capture()
        failed = host.request("GET", receipt["status_url"])
        assert failed["state"] == "failed" and failed["engine_frame"] == receipt["accepted_frame"]
        assert "deleted" in failed["error"] and "file" not in failed
        host.request("DELETE", f"/screenshot/files/{retry['capture_id']}", 204, instance=host.instance)


# A far-future HTTP request must release the shared slot on DELETE, but an active encoder must keep it.
def test_cancel_capture(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        for output in ("png", "rgba8"):
            receipt = host.capture(frame=4294967295, format=output)
            url = f"/screenshot/files/{receipt['capture_id']}"
            host.request("GET", url, 409)
            host.request("DELETE", url, 410, instance="old")
            host.capture(expected=409)

            host.request("DELETE", url, 204, instance=host.instance)
            host.request("GET", receipt["status_url"], 410)
            assert host.request("GET", "/test/lua-raw") == b"accepted"
            host.request("DELETE", url, 410, instance=host.instance)
            host.frame()
            assert host.wait("/test/lua-state", b"pending") == b"complete"

        receipt = host.capture()
        host.request("GET", "/test/hold-encoder")
        host.frame()
        url = f"/screenshot/files/{receipt['capture_id']}"
        error = host.request("DELETE", url, 409, instance=host.instance)
        assert error["error"]["code"] == "file_pending"
        assert host.request("GET", receipt["status_url"])["state"] == "pending"
    assert not list(directory.iterdir())


# Verifies absolute frame scheduling for both APIs and guards against reading a later frame after a missed render.
def test_exact_frame(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        paths = json.loads(host.request("GET", "/test/paths"))
        schema = paths["/screenshot/capture"]["post"]["requestBody"]["content"]["application/json"]["schema"]
        frame = schema["properties"]["frame"]
        assert frame["type"] == "integer" and (frame["minimum"], frame["maximum"]) == (1, 4294967295)
        assert set(schema["not"]["required"]) == {"frame", "after_frames"}
        for value in (0, -1, 42.5, 4294967296, "41", True, None):
            host.capture(expected=400, frame=value)
        for delay in (0, 2):
            host.capture(delay, expected=400, frame=43)
        host.request("POST", "/screenshot/capture", 400, '{"frame":41,"frame":42}', host.instance)

        # The host starts with 40 completed frames. Only the next frame and later are available.
        for past in (1, 40):
            assert host.capture(frame=past, expected=409)["error"]["code"] == "frame_passed"

        # A deleted Lua buffer recipient frees the slot for HTTP before the next render.
        assert host.request("GET", "/test/lua-exact") == b"accepted"
        host.capture(frame=41, expected=409)
        host.request("GET", "/test/lua-invalid")
        receipt = host.capture(frame=41)
        assert receipt["accepted_frame"] == 40
        assert host.request("GET", "/test/lua-state") == b"pending"
        host.request("GET", "/test/ready")
        host.frame()
        done = host.wait(receipt["status_url"], "pending")
        assert done["state"] == "complete" and done["engine_frame"] == 41

        assert host.request("GET", "/test/lua-exact") == b"accepted"
        host.frame()
        assert host.request("GET", "/test/lua-state") == b"pending"
        host.frame()
        assert host.wait("/test/lua-state", b"pending") == b"complete"
        assert host.request("GET", "/test/lua-frame") == b"43"
        assert b"already passed" in host.request("GET", "/test/lua-exact")

        # Absolute targets use the engine counter, including frames skipped before the requested frame.
        receipt = host.capture(frame=1044, format="rgba8", render_target="/scene.render_targetc", resolution_multiplier=0.5)
        assert receipt["accepted_frame"] == 43
        host.request("GET", "/test/skip-frames")
        assert host.request("GET", receipt["status_url"])["state"] == "pending"
        host.frame()
        done = host.wait(receipt["status_url"], "pending")
        assert done["state"] == "complete" and done["engine_frame"] == 1044
        assert (done["width"], done["height"]) == (2, 1)

        missed = host.capture(frame=2044)
        host.request("GET", "/test/skip-frames")
        failed = host.wait(missed["status_url"], "pending")
        assert failed["state"] == "failed" and failed["engine_frame"] == 2044
        assert failed["error"] and "file" not in failed
        retry = host.capture(frame=2045)
        host.frame()
        done = host.wait(retry["status_url"], "pending")
        assert done["state"] == "complete" and done["engine_frame"] == 2045

        # A deleted source cannot recover. Fail without another render and release the shared slot.
        pending = host.capture(frame=4294967295, render_target="/scene.render_targetc")
        host.request("GET", "/test/delete-target")
        failed = host.wait(pending["status_url"], "pending")
        assert failed["state"] == "failed" and failed["engine_frame"] == 4294967295
        assert "deleted" in failed["error"] and "file" not in failed
        host.request("DELETE", f"/screenshot/files/{pending['capture_id']}", 204, instance=host.instance)
        assert host.request("GET", "/test/lua-raw") == b"accepted"
        host.frame()
        assert host.wait("/test/lua-state", b"pending") == b"complete"


# Verifies capture-time scaling, including minimum dimensions, and ties receipts to readback frames.
def test_scaled_capture(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        paths = json.loads(host.request("GET", "/test/paths"))
        schema = paths["/screenshot/capture"]["post"]["requestBody"]["content"]["application/json"]["schema"]
        multiplier = schema["properties"]["resolution_multiplier"]
        status = paths["/screenshot/status/{id}"]["get"]["responses"]["200"]["content"]["application/json"]["schema"]
        assert {"accepted_frame", "engine_frame"} <= status["properties"].keys()
        capabilities = host.request("GET", "/screenshot/capabilities")
        assert multiplier["minimum"] == capabilities["min_resolution_multiplier"] == 0.01
        assert multiplier["maximum"] == capabilities["max_resolution_multiplier"] == multiplier["default"] == 1.0
        for value in (0, 0.009, 1.01, "0.5", True, None):
            host.capture(expected=400, resolution_multiplier=value)

        target = "/scene.render_targetc"
        receipt = host.capture(1, render_target=target, format="png", resolution_multiplier=0.5)
        assert receipt["accepted_frame"] == 40 and "engine_frame" not in receipt
        host.frame()
        pending = host.request("GET", receipt["status_url"])
        assert pending["accepted_frame"] == 40 and "engine_frame" not in pending
        host.request("GET", "/test/resize")
        host.frame()
        host.frame()
        done = host.wait(receipt["status_url"], "pending")
        assert (done["accepted_frame"], done["engine_frame"]) == (40, 42)
        assert (done["width"], done["height"]) == (4, 1)
        png = host.request("GET", done["file"]["url"])
        assert sha256(png).hexdigest() == done["file"]["sha256"]
        with Image.open(BytesIO(png)) as image:
            assert image.size == (4, 1)
            pixels = image.tobytes()

        raw = host.capture(render_target=target, format="rgba8", resolution_multiplier=0.5)
        host.frame()
        done = host.wait(raw["status_url"], "pending")
        assert (done["accepted_frame"], done["engine_frame"]) == (43, 44)
        assert (done["width"], done["height"], done["file"]["size"]) == (4, 1, 16)
        assert host.request("GET", done["file"]["url"]) == pixels
        assert sha256(pixels).hexdigest() == done["file"]["sha256"]

        assert host.request("GET", "/test/lua-scaled") == b"accepted"
        host.frame()
        assert host.wait("/test/lua-state", b"pending") == b"complete"
        assert host.request("GET", "/test/lua-frame") == b"45"
        assert host.request("GET", "/test/lua-bytes") == bytes((12, 21, 44, 183))

        host.request("GET", "/test/read-failure")
        failed = host.capture(resolution_multiplier=0.5)
        host.frame()
        done = host.wait(failed["status_url"], "pending")
        assert done["state"] == "failed" and done["engine_frame"] == 46

        # A 5x3 window at half resolution rounds both half-pixel ties to even.
        host.request("GET", "/test/ready")
        window = host.capture(format="rgba8", resolution_multiplier=0.5)
        host.frame()
        done = host.wait(window["status_url"], "pending")
        assert (done["width"], done["height"]) == (2, 2)
        expected = bytes(c for y in (20, 22) for x in (11, 13) for c in (x, y, 44, 183))
        assert host.request("GET", done["file"]["url"]) == expected


# Verifies stb's Mitchell filter at the resize limit and keeps full-size captures exempt.
def test_resize_limit(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        target = "/scene.render_targetc"
        host.request("GET", "/test/resize-limit")
        scaled = host.capture(render_target=target, format="rgba8", resolution_multiplier=0.5)
        host.frame()
        done = host.wait(scaled["status_url"], "pending")
        assert (done["width"], done["height"]) == (8192, 1)
        pixels = host.request("GET", done["file"]["url"])
        # The red ramp wraps from 255 to 0 at source column 246. Check both sides of the filtered edge.
        assert pixels[122 * 4:124 * 4] == bytes((227, 20, 91, 183, 28, 20, 91, 183))

        host.request("GET", "/test/above-resize-limit")
        scaled = host.capture(render_target=target, format="rgba8", resolution_multiplier=0.5)
        host.frame()
        done = host.wait(scaled["status_url"], "pending")
        assert done["state"] == "failed" and "16384" in done["error"]

        full = host.capture(render_target=target, format="rgba8")
        host.frame()
        done = host.wait(full["status_url"], "pending")
        assert (done["width"], done["height"], done["file"]["size"]) == (1, 16385, 16385 * 4)


# Verifies raw pixels, Lua buffer lifetime, resource lookup, resize and deletion during a delayed capture.
def test_render_target(executable, fixture, directory):
    with running(executable, fixture, directory) as host:
        target = "/scene.render_targetc"
        for invalid in ("/test/no-color", "/test/float-color", "/test/memoryless-color"):
            host.request("GET", invalid)
            host.capture(600, expected=501, render_target=target)
            assert b"does not support" in host.request("GET", "/test/lua-target")

            # Recheck the attachment on the capture frame even if it was valid when queued.
            host.request("GET", "/test/ready")
            delayed = host.capture(1, render_target=target)
            host.frame()
            host.request("GET", invalid)
            host.frame()
            failed = host.wait(delayed["status_url"], "pending")
            assert failed["state"] == "failed" and "does not support" in failed["error"]

        host.request("GET", "/test/ready")
        host.request("GET", "/test/unsupported")
        host.capture(expected=501)
        host.capture(format="rgba8", expected=501)

        png = host.capture(render_target=target)
        host.frame()
        done = host.wait(png["status_url"], "pending")
        assert done["format"] == "png" and (done["width"], done["height"]) == (3, 2)
        data = host.request("GET", done["file"]["url"], content_type="image/png")
        expected = bytes(c for y in range(2) for x in range(3) for c in (10 + x, 20 + y, 91, 183))
        with Image.open(BytesIO(data)) as image:
            assert image.tobytes() == expected
        host.request("DELETE", done["file"]["url"], 204, instance=host.instance)

        raw = host.capture(render_target=target, format="rgba8", resolution_multiplier=1.0)
        host.frame()
        done = host.wait(raw["status_url"], "pending")
        assert done["format"] == "rgba8" and (done["width"], done["height"]) == (3, 2)
        url = done["file"]["url"]
        assert host.request("GET", url, content_type="application/octet-stream") == expected
        assert done["file"]["size"] == len(expected) and done["file"]["sha256"] == sha256(expected).hexdigest()
        assert list(directory.iterdir()) == []

        assert host.request("GET", "/test/lua-target") == b"accepted"
        host.frame()
        assert host.wait("/test/lua-state", b"pending") == b"complete"
        assert host.request("GET", "/test/lua-bytes") == expected

        # A new BGRA texture replaces the queued target's RGBA attachment. Output must still be top-down RGBA.
        changed = host.capture(1, render_target=target, format="rgba8")
        host.frame()
        host.request("GET", "/test/bgra-color")
        host.frame()
        changed = host.wait(changed["status_url"], "pending")
        assert changed["state"] == "complete"
        assert host.request("GET", changed["file"]["url"]) == expected
        host.request("DELETE", changed["file"]["url"], 204, instance=host.instance)

        resized = host.capture(1, render_target=target, format="rgba8")
        host.frame()
        host.request("GET", "/test/resize")
        host.frame()
        resized = host.wait(resized["status_url"], "pending")
        assert (resized["width"], resized["height"], resized["file"]["size"]) == (7, 2, 56)
        assert host.request("GET", url) == expected
        host.request("DELETE", url, 204, instance=host.instance)
        host.request("GET", url, 410)

        # A slow download keeps its bytes after DELETE drops the receipt.
        host.request("GET", "/test/large-target")
        large = host.capture(render_target=target, format="rgba8")
        host.frame()
        file = host.wait(large["status_url"], "pending")["file"]
        connection = HTTPConnection("127.0.0.1", host.port, timeout=15)
        try:
            connection.connect()
            connection.sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
            connection.request("GET", file["url"])
            response = connection.getresponse()
            assert response.status == 200
            first = response.read(4)
            host.request("DELETE", file["url"], 204, instance=host.instance)
            host.request("GET", file["url"], 410)
            data = first + response.read()
            assert len(data) == file["size"] == 2048 * 1024 * 4
            assert sha256(data).hexdigest() == file["sha256"]
        finally:
            connection.close()

        assert host.request("GET", "/test/lua-target") == b"accepted"
        host.request("GET", "/test/delete-target")
        assert host.wait("/test/lua-state", b"pending") == b"failed"
        host.capture(expected=404, render_target=target)
        assert host.request("GET", "/test/lua-bytes") == expected

        host.request("GET", "/test/ready")
        assert host.request("GET", "/test/lua-raw") == b"accepted"
        host.frame()
        assert host.wait("/test/lua-state", b"pending") == b"complete"
        window = bytes(c for y in range(3) for x in range(5) for c in (10+x, 20+y, 44, 183))
        assert host.request("GET", "/test/lua-bytes") == window
    assert list(directory.iterdir()) == []


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("host", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        test_capture(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_capture_content_type(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_png_allocation_failure(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_png_scanlines(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_paused_updates(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_paused_missed_frame(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_paused_deleted_target(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_cancel_capture(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_exact_frame(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_scaled_capture(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_resize_limit(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    with tempfile.TemporaryDirectory() as directory:
        test_render_target(args.host.resolve(), Path(__file__).resolve().with_name("screenshot.lua"), Path(directory))
    print("Screenshot Lua and HTTP tests passed.")
