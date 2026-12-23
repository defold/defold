// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

package com.dynamo.bob.pipeline;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

import com.dynamo.graphics.proto.Graphics.PlatformProfile;
import com.dynamo.graphics.proto.Graphics.PlatformProfile.MipmapFilter;

/** Filtering for generated RGBA8 levels. No state is shared between textures or compressors. */
final class MipmapGenerator {
    private static final float[] LINEAR = new float[256];

    static {
        for (int i = 0; i < LINEAR.length; i++) {
            double c = i / 255.0;
            LINEAR[i] = (float) (c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4));
        }
    }

    private static int unorm(double value) {
        return (int) Math.round(255 * Math.max(0, Math.min(1, value)));
    }

    private static double srgb(double c) {
        return c <= 0.0031308 ? 12.92 * c : 1.055 * Math.pow(c, 1.0 / 2.4) - 0.055;
    }

    private static double inverseLength(double x, double y, double z) {
        double length = Math.sqrt(x * x + y * y + z * z);
        // A neutral RGB8 triplet and opposing vectors have no reliable direction.
        return length <= 2.0 / 255 ? 0 : 1 / length;
    }

    private final boolean normals;
    private final boolean srgb;
    private final boolean premultiplied;
    private final double cutoff;
    private final int threshold;

    MipmapGenerator(PlatformProfile profile, boolean srgb, boolean premultiplied) throws TextureGeneratorException {
        this.normals = profile.getMipmapFilter() == MipmapFilter.MIPMAP_FILTER_NORMAL_MAP;
        this.srgb = srgb;
        this.premultiplied = premultiplied;
        float cutoff = profile.getAlphaCutoff();
        if (profile.getPreserveAlphaCoverage() && !(cutoff > 0 && cutoff <= 1)) {
            throw new TextureGeneratorException("Alpha cutoff must be greater than zero and at most one.");
        }
        this.cutoff = cutoff;
        this.threshold = profile.getPreserveAlphaCoverage() ? (int) Math.ceil(cutoff * 255) : 0;
    }

    private void accumulate(float[] dst, int p, byte[] base, int i, float weight) {
        int a = base[i + 3] & 255;
        dst[p + 3] += a / 255f * weight;
        if (normals) {
            double x = (base[i] & 255) / 127.5 - 1;
            double y = (base[i + 1] & 255) / 127.5 - 1;
            double z = (base[i + 2] & 255) / 127.5 - 1;
            double inv = inverseLength(x, y, z);
            dst[p] += x * inv * weight;
            dst[p + 1] += y * inv * weight;
            dst[p + 2] += inv == 0 ? weight : z * inv * weight;
        } else if (a != 0) {
            // Average alpha-weighted color in linear light, even for straight-alpha output.
            for (int c = 0; c < 3; c++) {
                int value = base[i + c] & 255;
                if (premultiplied) {
                    value = Math.min(255, (value * 255 + a / 2) / a);
                }
                dst[p + c] += (srgb ? LINEAR[value] : value / 255f) * (a / 255f) * weight;
            }
        }
    }

    // Work in the first reduced level's storage. Only the encoded output is
    // normalized or coverage-adjusted, so neither operation biases descendants.
    private void reduce(float[] values, byte[] base, int width, int height, int w, int h) {
        for (int y = 0; y < h; y++) {
            double top = (double) y * height / h;
            double bottom = (double) (y + 1) * height / h;
            for (int x = 0; x < w; x++) {
                double left = (double) x * width / w;
                double right = (double) (x + 1) * width / w;
                int p = 4 * (y * w + x);
                float r = 0, g = 0, b = 0, a = 0;
                // Fractional edge weights include the last row/column for odd KTX2 sizes.
                for (int sy = (int) top; sy < bottom; sy++) {
                    double dy = Math.min(bottom, sy + 1) - Math.max(top, sy);
                    for (int sx = (int) left; sx < right; sx++) {
                        double dx = Math.min(right, sx + 1) - Math.max(left, sx);
                        float weight = (float) (dx * dy / ((right - left) * (bottom - top)));
                        int i = 4 * (sy * width + sx);
                        if (base != null) {
                            accumulate(values, p, base, i, weight);
                        } else {
                            r += values[i] * weight;
                            g += values[i + 1] * weight;
                            b += values[i + 2] * weight;
                            a += values[i + 3] * weight;
                        }
                    }
                }
                if (base == null) {
                    values[p] = r;
                    values[p + 1] = g;
                    values[p + 2] = b;
                    values[p + 3] = a;
                }
            }
        }
    }

    List<byte[]> generate(byte[] base, int width, int height) {
        List<byte[]> levels = new ArrayList<>();
        levels.add(base);
        int passing = 0;
        if (threshold > 0) {
            for (int p = 3; p < base.length; p += 4) {
                if ((base[p] & 255) >= threshold) passing++;
            }
        }
        double coverage = (double) passing / (width * height);
        float[] values = new float[4 * Math.max(1, width / 2) * Math.max(1, height / 2)];
        while (width > 1 || height > 1) {
            int w = Math.max(1, width / 2), h = Math.max(1, height / 2);
            reduce(values, base, width, height, w, h);
            base = null;
            width = w;
            height = h;
            byte[] level = new byte[4 * w * h];
            double scale = threshold > 0 ? coverageScale(values, w * h, coverage, threshold) : 1;
            for (int p = 3; p < level.length; p += 4) {
                level[p] = (byte) unorm(values[p] * scale);
            }
            int bias = threshold > 0 && w * h <= 256 * 256 ? refineBias(level, w, h, coverage) : 0;
            for (int p = 0; p < level.length; p += 4) {
                int alpha = adjust(level[p + 3] & 255, bias, threshold);
                level[p + 3] = (byte) alpha;
                if (normals) {
                    double inv = inverseLength(values[p], values[p + 1], values[p + 2]);
                    level[p] = (byte) unorm(0.5 + 0.5 * values[p] * inv);
                    level[p + 1] = (byte) unorm(0.5 + 0.5 * values[p + 1] * inv);
                    level[p + 2] = (byte) unorm(inv == 0 ? 1 : 0.5 + 0.5 * values[p + 2] * inv);
                } else if (values[p + 3] > 0) {
                    for (int c = 0; c < 3; c++) {
                        double color = Math.min(1, values[p + c] / values[p + 3]);
                        if (srgb) color = srgb(color);
                        level[p + c] = (byte) unorm(premultiplied ? color * alpha / 255 : color);
                    }
                }
            }
            levels.add(level);
        }
        return levels;
    }

    // One monotonic scale per mip. Pick the rank nearest the original coverage,
    // keeping equal alphas together. Account for rounding to 8 bits on output.
    private static double coverageScale(float[] values, int count, double coverage, int threshold) {
        int target = (int) Math.round(coverage * count);
        float[] alpha = new float[count];
        int passing = 0;
        for (int i = 0; i < count; i++) {
            alpha[i] = values[4 * i + 3];
            if (unorm(alpha[i]) >= threshold) passing++;
        }
        if (passing == target) return 1;
        Arrays.sort(alpha);
        int cut = count - target;
        if (cut > 0 && cut < count && alpha[cut - 1] == alpha[cut]) {
            int low = cut, high = cut;
            while (low > 0 && alpha[low - 1] == alpha[cut]) low--;
            while (high < count && alpha[high] == alpha[cut]) high++;
            cut = cut - low < high - cut || (cut - low == high - cut && passing > target) ? low : high;
        }
        if (count - cut == passing) return 1;
        double edge = (threshold - 0.5) / 255;
        if (cut == count) return (edge - 1e-10) / alpha[count - 1];
        if (cut == 0) return alpha[0] == 0 ? 1 : (edge + 1e-10) / alpha[0];
        return edge / (0.5 * ((double) alpha[cut - 1] + alpha[cut]));
    }

    // On coarse levels equal texel counts can give very different silhouettes
    // between texels. Allow up to 24 codes of bias without changing any pass/fail
    // decisions or the fully transparent/opaque endpoints.
    private int refineBias(byte[] rgba, int w, int h, double coverage) {
        int[] remap = new int[256];
        int lo = -24, hi = 24, best = 0;
        double error = Double.POSITIVE_INFINITY;
        while (lo <= hi) {
            int bias = (lo + hi) >> 1;
            for (int a = 0; a < 256; a++) remap[a] = adjust(a, bias, threshold);
            double delta = bilinearCoverage(rgba, w, h, remap, cutoff) - coverage;
            if (Math.abs(delta) < error || (Math.abs(delta) == error && Math.abs(bias) < Math.abs(best))) {
                best = bias;
                error = Math.abs(delta);
            }
            if (delta < 0) lo = bias + 1;
            else hi = bias - 1;
        }
        return best;
    }

    private static int adjust(int a, int bias, int threshold) {
        if (a == 0 || a == 255) return a;
        return a < threshold ? Math.max(0, Math.min(threshold - 1, a + bias))
            : Math.min(255, Math.max(threshold, a + bias));
    }

    // Sample a 4x4 grid per texel, wrapping across the image edges.
    private static double bilinearCoverage(byte[] rgba, int w, int h, int[] remap, double cutoff) {
        int passes = 0;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int nextX = (x + 1) % w, nextY = (y + 1) % h;
                int a = remap[rgba[4 * (y * w + x) + 3] & 255];
                int b = remap[rgba[4 * (y * w + nextX) + 3] & 255];
                int c = remap[rgba[4 * (nextY * w + x) + 3] & 255];
                int d = remap[rgba[4 * (nextY * w + nextX) + 3] & 255];
                for (int u = 1; u < 8; u += 2) {
                    int top = (8 - u) * a + u * b, bottom = (8 - u) * c + u * d;
                    for (int v = 1; v < 8; v += 2) {
                        if ((8 - v) * top + v * bottom >= 64 * 255 * cutoff) passes++;
                    }
                }
            }
        }
        return passes / (16.0 * w * h);
    }
}
