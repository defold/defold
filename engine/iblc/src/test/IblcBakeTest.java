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

import com.dynamo.bob.pipeline.IblcJni;
import com.dynamo.bob.pipeline.IblcJni.*;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.ReadOnlyBufferException;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;

public final class IblcBakeTest {
    private static final BakeSettings SETTINGS = new BakeSettings(16, 4, 8, 64, 1, true);

    private static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }

    static byte[] panorama(int red) {
        byte[] header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 2 +X 4\n".getBytes(StandardCharsets.US_ASCII);
        byte[] data = Arrays.copyOf(header, header.length + 8 * 4);
        for (int pixel = 0; pixel < 8; ++pixel) {
            int offset = header.length + pixel * 4;
            data[offset] = (byte)red;
            data[offset + 1] = 32;
            data[offset + 2] = 8;
            data[offset + 3] = (byte)132;
        }
        return data;
    }

    // Check every output, metadata field and float channel independently of the file exporter.
    private static void verify(BakeResult result, Backend backend, float red) {
        check(result.backend == backend, "Selected backend");
        check(result.sourceWidth == 4 && result.sourceHeight == 2, "Source dimensions");
        check(result.settings.cubeSize == 16 && result.settings.irradianceSize == 4 &&
              result.settings.brdfSize == 8 && result.settings.sampleCount == 64, "Settings transfer");
        check(result.settings.minSpecularSize == 1 && result.settings.includeBrdfLut && result.specularMipCount == 5,
              "Specular mip settings");
        float[] sh = result.diffuseSH();
        check(sh.length == 27 && sh[0] == red && sh[1] == 2 && sh[2] == 0.5f, "Constant SH9");
        for (int i = 3; i < sh.length; ++i) check(Math.abs(sh[i]) < 1e-6f, "Unexpected directional SH");
        sh[0] = 0;
        check(result.diffuseSH()[0] == red, "Independent SH coefficients");
        BakeImage[] images = result.images();
        check(images.length == 43, "Full bake image count");
        for (int index = 0; index < images.length; ++index) {
            BakeImage image = images[index];
            OutputType type = index < 6 ? OutputType.ENVIRONMENT : index < 12 ? OutputType.IRRADIANCE :
                              index == 42 ? OutputType.BRDF_LUT : OutputType.SPECULAR;
            int mip = type == OutputType.SPECULAR ? (index - 12) / 6 : 0;
            int size = type == OutputType.IRRADIANCE ? 4 : type == OutputType.BRDF_LUT ? 8 : 16 >> mip;
            check(image.type == type && image.mipLevel == mip, "Output type/mip " + index);
            check(image.face == CubeFace.values()[type == OutputType.BRDF_LUT ? 6 : index % 6], "Face order " + index);
            check(image.width == size && image.height == size, "Output size " + index);
            check(Math.abs(image.roughness - (1 - Math.sqrt(1 - mip / 4.0))) < 1e-6, "Roughness " + index);
            FloatBuffer pixels = image.pixels();
            check(pixels.isDirect() && pixels.isReadOnly() && pixels.order() == ByteOrder.nativeOrder(), "Float buffer contract");
            check(pixels.remaining() == size * size * 4, "Pixel buffer length");
            ByteBuffer bytes = image.bytes();
            check(bytes.isDirect() && bytes.isReadOnly() && bytes.order() == ByteOrder.nativeOrder(), "Byte buffer contract");
            check(bytes.remaining() == size * size * 16 && bytes.getFloat(0) == pixels.get(0), "Byte representation");
            for (int i = 0; i < pixels.limit(); i += 4) {
                float r = pixels.get(i), g = pixels.get(i + 1), b = pixels.get(i + 2);
                if (type == OutputType.BRDF_LUT) {
                    check(Float.isFinite(r) && Float.isFinite(g) && r >= 0 && g >= 0 && r + g < 1.2 && b == 0, "BRDF coefficients");
                } else {
                    check(Math.abs(r - red) < 0.0001f && Math.abs(g - 2) < 0.0001f && Math.abs(b - 0.5f) < 0.0001f, "Linear HDR radiance");
                }
                check(pixels.get(i + 3) == 1, "Alpha");
            }
            pixels.position(4);
            check(image.pixels().position() == 0, "Independent buffer positions");
            try {
                pixels.put(0, 0);
                throw new AssertionError("Writable result");
            } catch (ReadOnlyBufferException expected) {}
        }
        images[0] = null;
        check(result.images()[0] != null, "Independent image array");
    }

    // Failures before and after context creation must leave the next bake usable.
    private static void expectFailure(byte[] hdr, BakeSettings settings, Backend backend, int code) {
        try {
            IblcJni.Bake(hdr, settings, backend);
            throw new AssertionError("Expected native failure " + code);
        } catch (BakeException error) {
            check(error.result == code, "Native failure code: " + error);
            check(error.getMessage().contains("RESULT_"), "Native failure diagnostic");
        }
    }

    // Retained Java buffers must survive native teardown, input mutation and subsequent context lifetimes.
    static void testLifetimeAndFailures(Backend backend) {
        byte[] input = panorama(128);
        byte[] original = input.clone();
        BakeResult first = IblcJni.Bake(input, SETTINGS, backend);
        verify(first, backend, 8);
        BakeSettings shared = new BakeSettings(32, 4, 8, 64, 16, false);
        BakeResult withoutLut = IblcJni.Bake(input, shared, backend);
        check(!withoutLut.settings.includeBrdfLut && withoutLut.images().length == 24 &&
              withoutLut.specularMipCount == 2 && withoutLut.images()[23].width == 16, "Shared LUT bake");
        BakeImage lut = IblcJni.BakeBrdfLut(shared, backend);
        check(lut.type == OutputType.BRDF_LUT && lut.face == CubeFace.NONE &&
              lut.bytes().equals(first.images()[42].bytes()), "Independent BRDF integration");
        check(Arrays.equals(input, original), "Input is borrowed without modification");
        FloatBuffer retained = first.images()[0].pixels();
        Arrays.fill(input, (byte)0);
        expectFailure(new byte[0], SETTINGS, backend, -1);
        expectFailure(new byte[] {1, 2, 3}, SETTINGS, backend, -9);
        expectFailure(original, SETTINGS, Backend.OPENGL, -5);
        expectFailure(original, new BakeSettings(1 << 20, 4, 8, 64), backend, -1);
        for (int iteration = 0; iteration < 3; ++iteration) {
            verify(IblcJni.Bake(panorama(64), SETTINGS, backend), backend, 4);
            verify(first, backend, 8);
            check(retained.get(0) == 8, "Retained pixel view remains valid");
        }
        verify(IblcJni.Bake(original, SETTINGS, Backend.AUTO),
               System.getProperty("os.name").startsWith("Mac") ? Backend.METAL : Backend.VULKAN, 8);
        try {
            new BakeSettings(3, 4, 8, 64);
            throw new AssertionError("Invalid settings accepted");
        } catch (IllegalArgumentException expected) {}
        try {
            IblcJni.Bake(null, SETTINGS, backend);
            throw new AssertionError("Null input accepted");
        } catch (NullPointerException expected) {}
    }

    // Ordinary JVM worker calls dispatch safely; simultaneous calls succeed or explicitly report busy.
    private static void testWorkers(Backend backend) throws Exception {
        ExecutorService executor = Executors.newFixedThreadPool(4);
        try {
            Future<BakeResult> worker = executor.submit(() -> IblcJni.Bake(panorama(128), SETTINGS, backend));
            verify(worker.get(30, TimeUnit.SECONDS), backend, 8);
            CountDownLatch ready = new CountDownLatch(4);
            CountDownLatch start = new CountDownLatch(1);
            java.util.List<Future<BakeResult>> futures = new java.util.ArrayList<>();
            for (int i = 0; i < 4; ++i) {
                futures.add(executor.submit(() -> {
                    ready.countDown();
                    start.await();
                    try {
                        return IblcJni.Bake(panorama(128), SETTINGS, backend);
                    } catch (BakeException error) {
                        check(error.result == -2, "Concurrent failure must be busy: " + error);
                        return null;
                    }
                }));
            }
            check(ready.await(30, TimeUnit.SECONDS), "Workers ready");
            start.countDown();
            int successes = 0;
            for (Future<BakeResult> future : futures) {
                BakeResult result = future.get(30, TimeUnit.SECONDS);
                if (result != null) { verify(result, backend, 8); ++successes; }
            }
            check(successes > 0, "At least one concurrent request completes");
        } finally {
            executor.shutdownNow();
        }
        verify(IblcJni.Bake(panorama(64), SETTINGS, backend), backend, 4);
    }

    // Java allocation failure during result copying must release native results and permit another bake.
    private static void testAllocationFailure(Backend backend) {
        try {
            IblcJni.Bake(panorama(128), new BakeSettings(128, 4, 8, 1), backend);
            throw new AssertionError("Expected direct-buffer allocation failure");
        } catch (OutOfMemoryError expected) {}
        verify(IblcJni.Bake(panorama(128), SETTINGS, backend), backend, 8);
        System.out.println("IBL JNI direct-buffer allocation failure recovery passed.");
    }

    public static void main(String[] args) throws Exception {
        Backend backend = Backend.valueOf(args[0].toUpperCase(java.util.Locale.ROOT));
        if (args.length > 1 && args[1].equals("low-memory")) {
            testAllocationFailure(backend);
            return;
        }
        testLifetimeAndFailures(backend);
        if (args.length == 1) testWorkers(backend);
        System.out.println("IBL JNI bake, float transfer, lifecycle, failure recovery and thread checks passed.");
    }
}
