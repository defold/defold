"""Exercise the executable with generated HDR data and an independent RGBE reader."""

import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def write_hdr(path, width, height, radiance):
    with path.open("wb") as stream:
        stream.write(f"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y {height} +X {width}\n".encode())
        for y in range(height):
            for x in range(width):
                rgb = radiance(x, y)
                _, exponent = math.frexp(max(rgb))
                scale = math.ldexp(1.0, 8 - exponent)
                stream.write(bytes([int(channel * scale) for channel in rgb] + [exponent + 128]))


def read_hdr(path):
    with path.open("rb") as stream:
        assert stream.readline().strip() == b"#?RADIANCE"
        header = []
        while True:
            line = stream.readline()
            assert line, "Missing HDR resolution"
            if not line.strip():
                break
            header.append(line.strip())
        assert b"FORMAT=32-bit_rle_rgbe" in header
        axis_y, height, axis_x, width = stream.readline().split()
        assert (axis_y, axis_x) == (b"-Y", b"+X")
        width, height = int(width), int(height)
        pixels = []
        for _ in range(height):
            marker = stream.read(4)
            if width >= 8:
                assert marker == bytes([2, 2, width >> 8, width & 255])
                channels = []
                for _ in range(4):
                    channel = bytearray()
                    while len(channel) < width:
                        count = stream.read(1)[0]
                        assert count > 0
                        if count > 128:
                            channel.extend(stream.read(1) * (count - 128))
                        else:
                            channel.extend(stream.read(count))
                    assert len(channel) == width
                    channels.append(channel)
                row = zip(*channels)
            else:
                data = marker + stream.read(width * 4 - 4)
                row = zip(*[iter(data)] * 4)
            for r, g, b, exponent in row:
                scale = math.ldexp(1.0, exponent - 136) if exponent else 0.0
                pixels.append((r * scale, g * scale, b * scale))
        assert not stream.read(), "Unexpected HDR trailing bytes"
        return width, height, pixels


def run(tool, arguments, success=True, diagnostic=None):
    result = subprocess.run([tool, *map(str, arguments)], capture_output=True, text=True, timeout=60)
    output = result.stdout + result.stderr
    assert (result.returncode == 0) == success, output
    if diagnostic:
        assert diagnostic in output, output


# Check file encoding, manifest interpretation and CLI failures without checked-in binary fixtures.
def test_cli(tool, root):
    backend = os.environ.get("IBLC_TEST_BACKEND", "metal" if sys.platform == "darwin" else "vulkan")
    panorama = root / "directional panorama.hdr"
    width, height = 128, 64

    def directional(x, y):
        theta = (y + 0.5) * math.pi / height
        phi = ((x + 0.5) / width - 0.5) * 2 * math.pi
        return 4 + math.sin(theta) * math.cos(phi), 2 + math.cos(theta), 1 + math.sin(theta) * math.sin(phi)

    write_hdr(panorama, width, height, directional)
    destination = root / "environment output"
    arguments = ["--input", panorama, "--output", destination, "--size", "9", "--backend", backend]
    run(tool, arguments)
    manifest = json.loads((destination / "manifest.json").read_text())
    assert manifest["version"] == 1
    assert manifest["backend"] == backend
    assert manifest["source"] == {"projection": "equirectangular", "width": width, "height": height}
    assert manifest["settings"] == {"cube_size": 9}
    assert manifest["color_space"] == "linear"
    assert manifest["color_primaries"] == "unchanged_from_input"
    assert manifest["row_order"] == "top_to_bottom"
    assert manifest["file_format"] == "radiance_rgbe"
    assert manifest["native_format"] == "RGBA32F"
    assert manifest["channels"] == "RGB"
    assert [image["face"] for image in manifest["images"]] == ["px", "nx", "py", "ny", "pz", "nz"]
    assert len(list(destination.iterdir())) == 7
    for face, image in enumerate(manifest["images"]):
        assert image["face_index"] == face and image["mip"] == 0 and image["type"] == "environment"
        w, h, pixels = read_hdr(destination / image["file"])
        assert w == h == image["width"] == image["height"] == 9
        for y in range(h):
            for x in range(w):
                s, t = 2 * (x + 0.5) / w - 1, 2 * (y + 0.5) / h - 1
                expected = [(1, -t, -s), (-1, -t, s), (s, 1, t), (s, -1, -t), (s, -t, 1), (-s, -t, -1)][face]
                direction = [image["forward"][i] + s * image["right"][i] + t * image["down"][i] for i in range(3)]
                assert tuple(direction) == expected
                length = math.sqrt(sum(v * v for v in expected))
                for i, offset in enumerate((4, 2, 1)):
                    # Allow two RGBE quantizations plus panorama interpolation error at the poles.
                    assert abs(pixels[y * w + x][i] - (offset + expected[i] / length)) < 0.09

    # Existing output must survive a rejected second invocation byte-for-byte.
    before = {path.name: path.read_bytes() for path in destination.iterdir()}
    run(tool, arguments, success=False, diagnostic="already exists")
    assert before == {path.name: path.read_bytes() for path in destination.iterdir()}

    constant = root / "constant.hdr"
    write_hdr(constant, 8, 4, lambda x, y: (32.0, 8.0, 2.0))
    constant_out = root / "constant"
    run(tool, ["--input", constant, "--output", constant_out, "--size", 1, "--backend", backend])
    for path in constant_out.glob("*.hdr"):
        w, h, pixels = read_hdr(path)
        assert (w, h, pixels) == (1, 1, [(32.0, 8.0, 2.0)])

    rejected_out = root / "rejected"
    base = ["--input", panorama, "--output", rejected_out]
    for size in ("0", "-1", "2.5", "65536", "999999999999999999999999"):
        run(tool, [*base, "--size", size], success=False, diagnostic="Invalid cube size")
    run(tool, [*base, "--backend", "invalid"], success=False, diagnostic="Invalid backend")
    run(tool, [*base, "--input", panorama], success=False, diagnostic="repeated option")
    run(tool, [*base, "--size"], success=False, diagnostic="Missing value")
    run(tool, ["--input", root / "missing.hdr", "--output", rejected_out], success=False, diagnostic="RESULT_IO_ERROR")
    invalid = root / "invalid.hdr"
    invalid.write_bytes(b"not an HDR file")
    run(tool, ["--input", invalid, "--output", rejected_out], success=False, diagnostic="RESULT_IMAGE_ERROR")
    write_hdr(invalid, 4, 4, lambda x, y: (1.0, 1.0, 1.0))
    run(tool, ["--input", invalid, "--output", rejected_out], success=False, diagnostic="RESULT_IMAGE_ERROR")
    assert not rejected_out.exists()
    run(tool, ["--input", constant, "--output", root / "missing-parent" / "output", "--size", 1, "--backend", backend],
        success=False, diagnostic="RESULT_IO_ERROR")
    assert not (root / "missing-parent").exists()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="iblc-cli-") as directory:
        test_cli(sys.argv[1], Path(directory))
    print("IBL CLI conversion, HDR exports, manifest and failure checks passed.")
