"""Full bake/export/PBR composition and roughness checks using generated HDR fixtures."""
from collections import Counter
import json
import math
import os
from pathlib import Path
import sys
import tempfile
from test_iblc_cli import read_hdr, run, write_hdr
from test_iblc_preview import display, read_png, reflection


def bilinear(pixels, width, height, u, v):
    x, y = u * width - .5, v * height - .5
    ix, iy = math.floor(x), math.floor(y)
    fx, fy = x - ix, y - iy
    def at(dx, dy, channel):
        return pixels[max(0, min(height - 1, iy + dy)) * width + max(0, min(width - 1, ix + dx))][channel]
    return [(at(0, 0, c) * (1 - fx) + at(1, 0, c) * fx) * (1 - fy) +
            (at(0, 1, c) * (1 - fx) + at(1, 1, c) * fx) * fy for c in range(2)]


def ndotv(x, y):
    dx = (2 * (x + .5) / 800 - 1) * (800 / 600) / 2.41421356
    dy = (1 - 2 * (y + .5) / 600) / 2.41421356
    return math.sqrt(3.5 ** 2 / (dx * dx + dy * dy + 1) - (3.5 ** 2 - 1))


# Validate every exported output and ensure the actual PBR draw uses all three IBL textures.
def test_constant(tool, root, backend):
    hdr, output = root / 'constant.hdr', root / 'bake'
    write_hdr(hdr, 8, 4, lambda x, y: (4.0, 1.0, 0.25))
    args = ['--input', hdr, '--backend', backend, '--size', 16, '--min-specular-size', 1, '--irradiance-size', 5, '--brdf-size', 32, '--samples', 512]
    captures = []
    for metallic in (0, 1):
        capture = root / f'constant-{metallic}.png'
        run(tool, [*args, '--preview', '--metallic', metallic, '--roughness', .5, '--capture', capture,
                   *(['--output', output] if metallic == 0 else [])])
        w, h, pixels = read_png(capture)
        assert (w, h) == (800, 600)
        captures.append(pixels)
    manifest = json.loads((output / 'manifest.json').read_text())
    assert manifest['version'] == 3 and manifest['backend'] == backend
    assert manifest['irradiance_normalization'] == 'E_over_pi'
    assert manifest['brdf']['visibility'] == 'height_correlated_Smith_GGX'
    assert manifest['prefilter_sampling'] == 'filtered_importance'
    assert manifest['source_mips'] == 'solid_angle_weighted_cubemap'
    assert manifest['source_lod_bias'] == {'diffuse': 0, 'specular': 1}
    assert manifest['settings'] == {'cube_size': 16, 'min_specular_size': 1, 'irradiance_size': 5, 'brdf_size': 32, 'sample_count': 512}
    assert manifest['specular_mip_count'] == 5
    assert manifest['diffuse_sh_basis'] == ['1', 'y', 'z', 'x', 'x*y', 'y*z', '3*z*z-1', 'x*z', 'x*x-y*y']
    assert manifest['diffuse_sh'][0] == [4, 1, .25] and len(manifest['diffuse_sh']) == 9
    assert all(abs(n) < 1e-6 for coeff in manifest['diffuse_sh'][1:] for n in coeff)
    images = manifest['images']
    assert Counter(image['type'] for image in images) == {'environment': 6, 'irradiance': 6, 'specular': 30, 'brdf_lut': 1}
    assert len(list(output.iterdir())) == len(images) + 1
    for image in images:
        w, h, pixels = read_hdr(output / image['file'])
        assert (w, h) == (image['width'], image['height'])
        if image['type'] == 'brdf_lut':
            assert 'face' not in image and w == h == 32
            lut = pixels
            assert all(a >= 0 and b >= 0 and a + b < 1.2 and c == 0 for a, b, c in pixels)
        else:
            for pixel in pixels:
                for actual, expected in zip(pixel, (4, 1, .25)):
                    assert abs(actual - expected) <= .032
        if image['type'] == 'specular':
            assert w == h == 16 >> image['mip']
            r = image['roughness']
            assert abs(4 * r * (2 - r) - image['mip']) < 1e-6
    for metallic, pixels in enumerate(captures):
        for x, y in [(400, 300), (530, 220), (290, 410)]:
            nv = ndotv(x, y)
            a, b = bilinear(lut, 32, 32, nv, .5)
            f0 = .04 * (1 - metallic) + .8 * metallic
            diffuse = .8 * (1 - metallic) * (1 - (.04 + (.5 - .04) * (1 - nv) ** 5))
            specular = f0 * a + b
            for channel, incident in enumerate((4, 1, .25)):
                expected = display(incident * (diffuse + specular))
                actual = pixels[(y * 800 + x) * 4 + channel]
                assert abs(actual - expected) < 3, (backend, metallic, channel, actual, expected)
    assert captures[0] != captures[1]
    # Exercise non-preview full export and power-of-two/settings rejection.
    run(tool, [*args, '--ibl', '--output', root / 'offline'])
    for option, value in [('--size', 9), ('--min-specular-size', 3), ('--samples', 0), ('--samples', 4097), ('--brdf-size', 0)]:
        run(tool, ['--ibl', '--input', hdr, '--output', root / 'rejected', option, value], success=False, diagnostic='Invalid')
    for option, value in [('--metallic', -1), ('--diffuse', 'invalid'), ('--roughness', 'nan'), ('--roughness', 1.1)]:
        run(tool, ['--preview', '--input', hdr, option, value], success=False, diagnostic='Invalid')


# Verify standalone integration and the default truncated mip chain without a bundled LUT.
def test_shared_lut(tool, root, backend):
    lut, bake = root / 'lut', root / 'shared-bake'
    run(tool, ['--brdf-lut', '--backend', backend, '--output', lut, '--brdf-size', 32, '--samples', 512])
    manifest = json.loads((lut / 'manifest.json').read_text())
    assert 'source' not in manifest and 'diffuse_sh' not in manifest
    assert manifest['settings'] == {'sample_count': 512, 'brdf_size': 32}
    assert [i['type'] for i in manifest['images']] == ['brdf_lut']
    assert (lut / 'brdf_lut_m0.hdr').read_bytes() == (root / 'offline' / 'brdf_lut_m0.hdr').read_bytes()
    run(tool, ['--ibl', '--no-brdf-lut', '--backend', backend, '--input', root / 'constant.hdr',
               '--output', bake, '--samples', 8])
    manifest = json.loads((bake / 'manifest.json').read_text())
    assert 'brdf' not in manifest and 'brdf_size' not in manifest['settings']
    assert not (bake / 'brdf_lut_m0.hdr').exists()
    assert manifest['specular_mip_count'] == 5
    assert len(manifest['images']) == 42
    levels = manifest['images'][12::6]
    assert [i['width'] for i in levels] == [256, 128, 64, 32, 16]
    assert [i['roughness'] for i in levels[3:]] == [.5, 1]
    run(tool, ['--brdf-lut', '--input', root / 'constant.hdr', '--output', root / 'invalid'], success=False)
    run(tool, ['--no-brdf-lut', '--preview', '--input', root / 'constant.hdr'], success=False)


# Check both diffuse representations and the roughest GGX mip against analytic directional irradiance.
def test_directional(tool, root, backend):
    hdr, output = root / 'directional.hdr', root / 'directional-bake'
    def radiance(x, y):
        theta, phi = (y + .5) * math.pi / 128, ((x + .5) / 256 - .5) * 2 * math.pi
        return 1.2 + math.sin(theta) * math.cos(phi), 1.2 + math.cos(theta), 1.2 + math.sin(theta) * math.sin(phi)
    write_hdr(hdr, 256, 128, radiance)
    captures = {}
    for mode in ('sh', 'cubemap'):
        capture = root / f'directional-{mode}.png'
        run(tool, ['--preview', '--diffuse', mode, '--input', hdr, '--backend', backend, '--size', 32,
                   '--irradiance-size', 1 if mode == 'sh' else 16, '--brdf-size', 32, '--samples', 1024, '--metallic', 0,
                   '--roughness', 1, '--capture', capture, *(['--output', output] if mode == 'sh' else [])])
        captures[mode] = read_png(capture)[2]
    manifest = json.loads((output / 'manifest.json').read_text())
    assert manifest['specular_mip_count'] == 2
    for image in manifest['images'][18:24]:
        w, h, texels = read_hdr(output / image['file'])
        assert w == h == 16 and image['roughness'] == 1
        for index, rgb in enumerate(texels):
            u, v = 2 * (index % w + .5) / w - 1, 2 * (index // w + .5) / h - 1
            for c in range(3):
                n = (image['forward'][c] + u * image['right'][c] + v * image['down'][c]) / math.sqrt(1 + u*u + v*v)
                assert abs(rgb[c] - (1.2 + 2 * n / 3)) < .04, (index, c, n, rgb)
    _, _, lut = read_hdr(output / 'brdf_lut_m0.hdr')
    for x, y in [(400, 300), (215, 300), (585, 300), (400, 115), (400, 485), (270, 170), (530, 430)]:
        d = [(2 * (x + .5) / 800 - 1) * (800 / 600) / 2.41421356,
             (1 - 2 * (y + .5) / 600) / 2.41421356, -1]
        length = math.sqrt(sum(v * v for v in d))
        d = [v / length for v in d]
        nv = ndotv(x, y)
        distance = -3.5 * d[2] - nv
        normal = [distance * d[0], distance * d[1], 3.5 + distance * d[2]]
        reflected = reflection(x, y)
        a, b = bilinear(lut, 32, 32, nv, 1)
        for channel in range(3):
            diffuse = (1.2 + (2 / 3) * normal[channel]) * .8 * .96
            specular = (1.2 + (2 / 3) * reflected[channel]) * (.04 * a + b)
            expected = display(diffuse + specular)
            for mode, pixels in captures.items():
                actual = pixels[(y * 800 + x) * 4 + channel]
                assert abs(actual - expected) < 3, (backend, mode, x, y, channel, actual, expected)


# A localized environment light must become broader and dimmer as the specular lobe roughens.
def test_roughness(tool, root, backend):
    hdr = root / 'studio.hdr'
    def studio(x, y):
        theta, phi = (y + .5) * math.pi / 128, ((x + .5) / 256 - .5) * 2 * math.pi
        direction = math.sin(theta) * math.cos(phi), math.cos(theta), math.sin(theta) * math.sin(phi)
        cosine = sum(a * b for a, b in zip(direction, (.3, .4, math.sqrt(.75))))
        value = .03 + 12 * math.exp(70 * (cosine - 1))
        return value, value, value
    write_hdr(hdr, 256, 128, studio)
    # At perceptual roughness 0.5 a five-level chain must sample mip 3.
    # Trace the mirror direction into +Z and reconstruct the metallic response
    # from that exported level to catch a linear LOD in the preview shader.
    bake, mid = root / 'mid-bake', root / 'mid.png'
    run(tool, ['--preview', '--input', hdr, '--backend', backend, '--size', 64, '--min-specular-size', 4,
               '--brdf-size', 32, '--metallic', 1, '--roughness', .5, '--capture', mid, '--output', bake])
    _, _, pixels = read_png(mid)
    _, _, lut = read_hdr(bake / 'brdf_lut_m0.hdr')
    w, h, light = read_hdr(bake / 'specular_pz_m3.hdr')
    for x, y in [(400, 300), (435, 256), (382, 279)]:
        dx, dy, dz = reflection(x, y)
        radiance = bilinear(light, w, h, (1 + dx / dz) / 2, (1 - dy / dz) / 2)[0]
        a, b = bilinear(lut, 32, 32, ndotv(x, y), .5)
        expected = display(radiance * (.8 * a + b))
        actual = pixels[(y * 800 + x) * 4]
        assert abs(actual - expected) < 3, (x, y, actual, expected)

    measures = []
    for roughness in (.08, .8):
        capture = root / f'roughness-{roughness}.png'
        run(tool, ['--preview', '--input', hdr, '--backend', backend, '--size', 64, '--irradiance-size', 8,
                   '--brdf-size', 32, '--samples', 1024, '--metallic', 1, '--roughness', roughness, '--capture', capture])
        w, h, pixels = read_png(capture)
        values = pixels[::4]
        peak = max(values)
        area = sum(v > 40 + .5 * (peak - 40) for v in values)
        measures.append((peak, area))
    assert measures[0][0] > measures[1][0] + 30, measures
    assert measures[1][1] > measures[0][1] * 2, measures
    print('Roughness peak/half-height area:', measures)


if __name__ == '__main__':
    backend = os.environ.get('IBLC_TEST_BACKEND', 'metal' if sys.platform == 'darwin' else 'vulkan')
    with tempfile.TemporaryDirectory(prefix='iblc-pbr-') as directory:
        test_constant(sys.argv[1], Path(directory), backend)
        test_shared_lut(sys.argv[1], Path(directory), backend)
        test_directional(sys.argv[1], Path(directory), backend)
        test_roughness(sys.argv[1], Path(directory), backend)
    print('Full IBL export, PBR composition and roughness checks passed.')
