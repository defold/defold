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

const { inflateSync } = require("node:zlib");

// Decodes the 8-bit RGB or RGBA, non-interlaced PNG that Chromium writes for screenshots.
function decodePng(buffer) {
    let offset = 8;
    let width = 0, height = 0, channels = 0;
    const data = [];
    while (offset < buffer.length) {
        const length = buffer.readUInt32BE(offset);
        const type = buffer.toString("ascii", offset + 4, offset + 8);
        const chunk = buffer.subarray(offset + 8, offset + 8 + length);
        if (type === "IHDR") {
            width = chunk.readUInt32BE(0);
            height = chunk.readUInt32BE(4);
            const depth = chunk[8], colorType = chunk[9], interlace = chunk[12];
            channels = { 2: 3, 6: 4 }[colorType];
            if (depth !== 8 || !channels || interlace !== 0)
                throw new Error(`unsupported PNG: depth ${depth}, color type ${colorType}, interlace ${interlace}`);
        } else if (type === "IDAT") {
            data.push(chunk);
        } else if (type === "IEND") {
            break;
        }
        offset += 12 + length;
    }
    const raw = inflateSync(Buffer.concat(data));
    const stride = width * channels;
    const pixels = Buffer.alloc(stride * height);
    for (let y = 0; y < height; y++) {
        const filter = raw[y * (stride + 1)];
        const line = raw.subarray(y * (stride + 1) + 1, (y + 1) * (stride + 1));
        const out = y * stride;
        for (let x = 0; x < stride; x++) {
            const a = x >= channels ? pixels[out + x - channels] : 0;
            const b = y > 0 ? pixels[out - stride + x] : 0;
            const c = x >= channels && y > 0 ? pixels[out - stride + x - channels] : 0;
            let p;
            switch (filter) {
                case 0: p = 0; break;
                case 1: p = a; break;
                case 2: p = b; break;
                case 3: p = (a + b) >> 1; break;
                case 4: {
                    const pa = Math.abs(b - c), pb = Math.abs(a - c), pc = Math.abs(a + b - 2 * c);
                    p = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
                    break;
                }
                default: throw new Error(`unknown PNG filter ${filter}`);
            }
            pixels[out + x] = (line[x] + p) & 0xff;
        }
    }
    return { width, height, channels, pixels };
}

// Fraction of pixels in the rect whose largest channel difference is above the tolerance.
function differingFraction(a, b, rect, tolerance) {
    if (a.width !== b.width || a.height !== b.height)
        throw new Error(`image sizes differ: ${a.width}x${a.height} and ${b.width}x${b.height}`);
    let bad = 0, total = 0;
    for (let y = rect.y; y < Math.min(a.height, rect.y + rect.h); y++) {
        for (let x = rect.x; x < Math.min(a.width, rect.x + rect.w); x++) {
            const i = (y * a.width + x) * a.channels;
            const j = (y * b.width + x) * b.channels;
            let d = 0;
            for (let k = 0; k < 3; k++) d = Math.max(d, Math.abs(a.pixels[i + k] - b.pixels[j + k]));
            if (d > tolerance) bad++;
            total++;
        }
    }
    return total ? bad / total : 0;
}

module.exports = { decodePng, differingFraction };
