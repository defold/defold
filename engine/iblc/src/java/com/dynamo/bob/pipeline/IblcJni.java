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

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.util.Objects;

/** Native entry points for the IBL compiler. Requires a desktop graphics session. */
public final class IblcJni {
    static {
        String libraryPath = System.getProperty("iblc.library");
        if (libraryPath != null) {
            System.load(libraryPath);
        } else {
            System.loadLibrary("iblc_shared");
        }
    }

    private IblcJni() {}

    public enum Backend {
        AUTO(0), OPENGL(1), OPENGLES(2), VULKAN(3), METAL(4), DIRECTX(5), WEBGPU(6);
        private final int value;
        Backend(int value) { this.value = value; }
        private static Backend fromNative(int value) {
            for (Backend backend : values()) {
                if (backend.value == value) return backend;
            }
            throw new IllegalArgumentException("Unknown IBL backend: " + value);
        }
    }

    public enum OutputType { ENVIRONMENT, IRRADIANCE, SPECULAR, BRDF_LUT }
    public enum CubeFace { POSITIVE_X, NEGATIVE_X, POSITIVE_Y, NEGATIVE_Y, POSITIVE_Z, NEGATIVE_Z, NONE }

    public static final class BakeSettings {
        public final int cubeSize;
        public final int irradianceSize;
        public final int brdfSize;
        public final int sampleCount;
        public final int minSpecularSize;
        public final boolean includeBrdfLut;

        public BakeSettings() { this(256, 32, 128, 1024); }
        public BakeSettings(int cubeSize, int irradianceSize, int brdfSize, int sampleCount) {
            this(cubeSize, irradianceSize, brdfSize, sampleCount, 16, true);
        }
        public BakeSettings(int cubeSize, int irradianceSize, int brdfSize, int sampleCount,
                            int minSpecularSize, boolean includeBrdfLut) {
            if (minSpecularSize < 1 || (minSpecularSize & (minSpecularSize - 1)) != 0) {
                throw new IllegalArgumentException("Expected a positive power-of-two minimum specular size.");
            }
            if (cubeSize < 2 || (cubeSize & (cubeSize - 1)) != 0 || irradianceSize < 1 || brdfSize < 1 ||
                    sampleCount < 1 || sampleCount > 4096) {
                throw new IllegalArgumentException("Expected a power-of-two cube size >= 2, positive output sizes and 1..4096 samples.");
            }
            this.cubeSize = cubeSize;
            this.irradianceSize = irradianceSize;
            this.brdfSize = brdfSize;
            this.sampleCount = sampleCount;
            this.minSpecularSize = minSpecularSize;
            this.includeBrdfLut = includeBrdfLut;
        }
    }

    public static final class BakeImage {
        public final OutputType type;
        public final CubeFace face;
        public final int mipLevel;
        public final int width;
        public final int height;
        public final float roughness;
        private final ByteBuffer data;

        private BakeImage(int type, int face, int mipLevel, int width, int height, float roughness, ByteBuffer data) {
            this.type = OutputType.values()[type];
            this.face = CubeFace.values()[face];
            this.mipLevel = mipLevel;
            this.width = width;
            this.height = height;
            this.roughness = roughness;
            this.data = data.asReadOnlyBuffer().order(ByteOrder.nativeOrder());
        }

        /** A fresh read-only view of Java-owned, direct RGBA32F storage, with top-to-bottom rows. */
        public FloatBuffer pixels() { return data.asFloatBuffer(); }
        /** A fresh native-order byte view for texture consumers. Alpha is one; no display conversion is applied. */
        public ByteBuffer bytes() { return data.asReadOnlyBuffer().order(ByteOrder.nativeOrder()); }
    }

    public static final class BakeResult {
        public final Backend backend;
        public final int sourceWidth;
        public final int sourceHeight;
        public final BakeSettings settings;
        public final int specularMipCount;
        private final float[] diffuseSH;
        private final BakeImage[] images;

        private BakeResult(int backend, int sourceWidth, int sourceHeight, int cubeSize, int irradianceSize,
                           int brdfSize, int sampleCount, int minSpecularSize, boolean includeBrdfLut,
                           int specularMipCount, float[] diffuseSH, BakeImage[] images) {
            this.backend = Backend.fromNative(backend);
            this.sourceWidth = sourceWidth;
            this.sourceHeight = sourceHeight;
            this.settings = new BakeSettings(cubeSize, irradianceSize, brdfSize, sampleCount, minSpecularSize, includeBrdfLut);
            this.specularMipCount = specularMipCount;
            this.diffuseSH = diffuseSH;
            this.images = images;
        }

        /** E/pi as nine RGB triples for 1, y, z, x, xy, yz, 3zz-1, xz, xx-yy. Clamp after evaluation. */
        public float[] diffuseSH() { return diffuseSH.clone(); }
        /** Environment faces, irradiance faces, specular mips (six faces each), then the optional RG BRDF LUT. */
        public BakeImage[] images() { return images.clone(); }
    }

    /** Native failure with the dmIblc::Result code and operation in its message. */
    public static final class BakeException extends RuntimeException {
        public final int result;
        private BakeException(int result, String message) {
            super(message);
            this.result = result;
        }
    }

    /**
     * Synchronously bakes a 2:1 Radiance HDR panorama. Results own Java direct buffers;
     * all native images and graphics resources are released before this method returns.
     * Call from a worker in GUI applications. On macOS the native graphics operation
     * is dispatched to the application's main run loop, which must remain available.
     * Concurrent/reentrant bakes fail with RESULT_CONTEXT_IN_USE (-2), without waiting.
     * Metal and Vulkan are supported; AUTO selects Metal on macOS and Vulkan elsewhere.
     * This does not provide a headless backend or support sharing dmGraphics with an engine host.
     */
    public static BakeResult Bake(byte[] hdr, BakeSettings settings, Backend backend) {
        Objects.requireNonNull(hdr, "hdr");
        Objects.requireNonNull(settings, "settings");
        Objects.requireNonNull(backend, "backend");
        return BakeInternal(hdr, backend.value, settings.cubeSize, settings.irradianceSize, settings.brdfSize,
                            settings.sampleCount, settings.minSpecularSize, settings.includeBrdfLut);
    }

    /** Generate a shared RG BRDF lookup table without a panorama. Same host requirements as Bake. */
    public static BakeImage BakeBrdfLut(BakeSettings settings, Backend backend) {
        Objects.requireNonNull(settings, "settings");
        Objects.requireNonNull(backend, "backend");
        return BakeInternal(null, backend.value, settings.cubeSize, settings.irradianceSize, settings.brdfSize,
                            settings.sampleCount, settings.minSpecularSize, true).images[0];
    }

    private static native BakeResult BakeInternal(byte[] hdr, int backend, int cubeSize, int irradianceSize, int brdfSize,
                                                  int sampleCount, int minSpecularSize, boolean includeBrdfLut);

    /** Returns the Defold version used to build the native library. */
    public static native String GetVersion();
}
