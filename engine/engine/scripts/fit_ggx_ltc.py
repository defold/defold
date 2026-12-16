"""Regenerate the built-in GGX LTC atlas offline with Python, NumPy and SciPy.

Run python3 engine/engine/scripts/fit_ggx_ltc.py from the repository root.
No external tables are used. See Heitz et al., Real-Time Polygonal-Light
Shading with Linearly Transformed Cosines (SIGGRAPH 2016), and Heitz,
Sampling the GGX Distribution of Visible Normals (JCGT 2018).
"""

from pathlib import Path

import numpy as np
from scipy.optimize import least_squares
from scipy.stats import qmc


SIZE = 64
OUTPUT = Path(__file__).resolve().parents[1] / 'content/builtins/materials/ggx_ltc.bin'


def fit(alpha, nv, disk, guess):
    # Isotropic GGX with view in the XZ plane. Project the stretched
    # hemisphere onto the disk, sample visible microfacets and unstretch.
    vx = np.sqrt(1 - nv * nv)
    length = np.hypot(alpha * vx, nv)
    sx, sz = alpha * vx / length, nv / length
    u, v = disk
    v = 0.5 * ((1 - sz) * np.sqrt(1 - u*u) + (1 + sz) * v)
    w = np.sqrt(np.maximum(0, 1 - u*u - v*v))
    hx, hy, hz = alpha * (sx*w - sz*v), alpha*u, sz*w + sx*v
    inv_length = 1 / np.sqrt(hx*hx + hy*hy + hz*hz)
    hx, hy, hz = hx*inv_length, hy*inv_length, hz*inv_length
    vh = vx*hx + nv*hz
    x, y, z = 2*vh*hx - vx, 2*vh*hy, 2*vh*hz - nv

    # Height-correlated Smith visibility, matching gltf_brdf.glsl. Under
    # visible-normal sampling the throughput is G2(V,L) / G1(V).
    nl = np.maximum(0, z)
    weight = nl * (nv + length) / (nl * length + nv * np.hypot(alpha, nl * np.sqrt(1 - alpha*alpha)))
    energy = weight.mean()
    fresnel = np.mean(weight * (1 - vh)**5)
    pdf_pi = 0.5 * alpha**2 / ((nv + length) * (1 + (alpha**2 - 1)*hz*hz)**2)

    # Least squares over solid angle. The inverse LTC matrix maps L to
    # (a*x + b*z, y, c*x + d*z). Its scale cancels after normalization.
    target = weight * pdf_pi / energy
    def residual(params):
        a, b, c, d = params
        tx, tz = a*x + b*z, c*x + d*z
        density = (a*d - b*c) * np.maximum(0, tz) / (tx*tx + y*y + tz*tz)**2
        return (density - target) / np.sqrt(pdf_pi)

    result = least_squares(residual, guess, method='lm')
    if not result.success:
        raise RuntimeError((alpha, nv, result.message))
    a, b, c, d = result.x
    if nv == 1:
        a, b, c = 1, 0, 0
    return (a, b, c, d), (energy, fresnel, 0, 0)


def main():
    radius, angle = qmc.Sobol(2, seed=42).random_base2(11).T
    disk = np.sqrt(radius) * np.array([np.cos(2*np.pi*angle), np.sin(2*np.pi*angle)])
    atlas = np.zeros((2, SIZE, SIZE, 4), dtype='<f2')
    for row, t in enumerate(np.linspace(0, 1, SIZE)):
        nv = max(1 - t*t, 1.e-4)
        # Start with the broadest lobe and progressively tighten the fit.
        guess = (1, 0, 0, 1)
        for col in reversed(range(SIZE)):
            alpha = max(0.04, col / (SIZE - 1))**2
            guess, scale = fit(alpha, nv, disk, guess)
            atlas[:, row, col] = guess, scale

    a, b, c, d = atlas[0].astype(float).T
    assert np.isfinite(atlas).all() and (a*d > b*c).all()
    atlas.tofile(OUTPUT)


if __name__ == '__main__':
    main()
