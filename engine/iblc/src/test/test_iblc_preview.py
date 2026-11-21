"""Check the real sphere renderer against analytic ray/sphere reflections."""
import math
import os
from pathlib import Path
import struct
import sys
import tempfile
import zlib
from test_iblc_cli import run, write_hdr


def read_png(path):
    data = path.read_bytes()
    assert data[:8] == b'\x89PNG\r\n\x1a\n'
    offset, compressed = 8, bytearray()
    while offset < len(data):
        length = struct.unpack_from('>I', data, offset)[0]
        kind = data[offset + 4:offset + 8]
        chunk = data[offset + 8:offset + 8 + length]
        if kind == b'IHDR':
            width, height, depth, color, _, _, interlace = struct.unpack('>IIBBBBB', chunk)
            assert (depth, color, interlace) == (8, 6, 0)
        if kind == b'IDAT':
            compressed.extend(chunk)
        offset += 12 + length
    raw = zlib.decompress(compressed)
    stride = width * 4
    previous = bytearray(stride)
    pixels = bytearray()
    for y in range(height):
        filter_type = raw[y * (stride + 1)]
        row = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a, b, c = row[i - 4] if i >= 4 else 0, previous[i], previous[i - 4] if i >= 4 else 0
            if filter_type == 1: prediction = a
            elif filter_type == 2: prediction = b
            elif filter_type == 3: prediction = (a + b) // 2
            elif filter_type == 4:
                p = a + b - c
                distances = (abs(p - a), abs(p - b), abs(p - c))
                prediction = (a, b, c)[distances.index(min(distances))]
            else:
                assert filter_type == 0
                prediction = 0
            row[i] = (row[i] + prediction) & 255
        pixels.extend(row)
        previous = row
    return width, height, pixels


def display(value):
    value = value / (1 + value)
    return 255 * (12.92 * value if value < 0.0031308 else 1.055 * value ** (1 / 2.4) - 0.055)


def reflection(x, y, width=800, height=600):
    d = [(2 * (x + 0.5) / width - 1) * (width / height) / 2.41421356,
         (1 - 2 * (y + 0.5) / height) / 2.41421356, -1]
    length = math.sqrt(sum(v * v for v in d))
    d = [v / length for v in d]
    b = 3.5 * d[2]
    distance = -b - math.sqrt(b * b - (3.5 ** 2 - 1))
    normal = [distance * d[0], distance * d[1], 3.5 + distance * d[2]]
    dot = sum(d[i] * normal[i] for i in range(3))
    return [d[i] - 2 * dot * normal[i] for i in range(3)]


# Verify orientation, display conversion, finite-frame exit and CLI validation through real GPU draws.
def test_preview(tool, root):
    backend = os.environ.get('IBLC_TEST_BACKEND', 'metal' if sys.platform == 'darwin' else 'vulkan')
    hdr, capture = root / 'directional.hdr', root / 'sphere.png'
    def radiance(x, y):
        theta, phi = (y + .5) * math.pi / 128, ((x + .5) / 256 - .5) * 2 * math.pi
        return 1.2 + math.sin(theta) * math.cos(phi), 1.2 + math.cos(theta), 1.2 + math.sin(theta) * math.sin(phi)
    write_hdr(hdr, 256, 128, radiance)
    arguments = ['--preview', '--reflection', '--input', hdr, '--backend', backend, '--size', 64]
    run(tool, [*arguments, '--frames', 2, '--capture', capture])
    width, height, pixels = read_png(capture)
    assert (width, height) == (800, 600)
    assert pixels[:4] == bytes([40, 40, 40, 255])
    for x, y in [(400, 300), (300, 300), (500, 300), (400, 200), (400, 400), (280, 220), (520, 380)]:
        r = reflection(x, y)
        offset = (y * width + x) * 4
        for i in range(3):
            expected = display(1.2 + r[i])
            assert abs(pixels[offset + i] - expected) < 5, (backend, x, y, i, pixels[offset + i], expected)
    saved = capture.read_bytes()
    run(tool, [*arguments, '--capture', capture], success=False, diagnostic='already exists')
    assert capture.read_bytes() == saved
    for option, value in [('--exposure', 'nan'), ('--exposure', '21'), ('--frames', '0'), ('--frames', '-1')]:
        run(tool, [*arguments, option, value], success=False, diagnostic='Invalid')
    run(tool, ['--input', hdr, '--output', root / 'unused', '--frames', 1], success=False, diagnostic='require --preview')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='iblc-preview-') as directory:
        test_preview(sys.argv[1], Path(directory))
    print('IBL sphere preview, reflection orientation and display checks passed.')
