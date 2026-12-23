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

import com.defold.extension.pipeline.texture.TestTextureCompressor;
import com.defold.extension.pipeline.texture.TextureCompression;
import com.defold.extension.pipeline.texture.TextureCompressorASTC;
import com.defold.extension.pipeline.texture.TextureCompressorBasisU;
import com.defold.extension.pipeline.texture.TextureCompressorParams;
import com.defold.extension.pipeline.texture.TextureCompressorPreset;
import com.dynamo.bob.pipeline.Texc.FlipAxis;
import com.dynamo.bob.util.TextureUtil;
import com.dynamo.graphics.proto.Graphics;
import com.dynamo.graphics.proto.Graphics.PlatformProfile;
import com.dynamo.graphics.proto.Graphics.PlatformProfile.MipmapFilter;
import com.dynamo.graphics.proto.Graphics.TextureFormatAlternative;
import com.dynamo.graphics.proto.Graphics.TextureFormatAlternative.CompressionLevel;
import com.dynamo.graphics.proto.Graphics.TextureImage.Image;
import com.dynamo.graphics.proto.Graphics.TextureImage.TextureFormat;
import com.dynamo.graphics.proto.Graphics.TextureProfile;
import org.junit.Before;
import org.junit.Test;

import java.awt.image.BufferedImage;
import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.EnumSet;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.fail;

public class TextureGeneratorTest extends AbstractProtoBuilderTest {

    //                                AABBGGRR
    private static int pixelWhite = 0xFF332211;
    private static int pixelRed = 0xFF000011;
    private static int pixelGreen = 0xFF002200;
    private static int pixelBlue = 0xFF330000;

    @Before
    public void setUp() throws Exception {
        addTestFiles();
        TextureCompression.registerCompressor(new TextureCompressorBasisU());
        TextureCompression.registerCompressor(new TextureCompressorASTC());
    }

    // Create a 2x2 image that will be easy to verify after different flip operations.
    // +---+
    // |W|R|  W= White
    // +---+  R= Red
    // |G|B|  G= Green
    // +---+  B= Blue
    //
    static BufferedImage createFlipTestImage() {
        BufferedImage srcImage = new BufferedImage(2, 2, BufferedImage.TYPE_4BYTE_ABGR);
        srcImage.setRGB(0, 0, pixelWhite);
        srcImage.setRGB(1, 0, pixelRed);
        srcImage.setRGB(0, 1, pixelGreen);
        srcImage.setRGB(1, 1, pixelBlue);
        return srcImage;
    }

    private static PlatformProfile.Builder mipmapSettings(MipmapFilter filter) {
        return PlatformProfile.newBuilder().setOs(PlatformProfile.OS.OS_ID_GENERIC)
                .setMipmaps(true).setMipmapFilter(filter).setPremultiplyAlpha(false)
                .addFormats(TextureFormatAlternative.newBuilder().setFormat(TextureFormat.TEXTURE_FORMAT_RGBA));
    }

    private static TextureGenerator.GenerateResult generateRow(PlatformProfile.Builder settings, boolean compress, int... pixels)
            throws TextureGeneratorException {
        BufferedImage row = new BufferedImage(pixels.length, 1, BufferedImage.TYPE_4BYTE_ABGR);
        row.setRGB(0, 0, pixels.length, 1, pixels, 0, pixels.length);
        TextureProfile profile = TextureProfile.newBuilder().setName("Mipmaps").addPlatforms(settings).build();
        return TextureGenerator.generate(row, profile, compress, EnumSet.noneOf(FlipAxis.class));
    }

    // Both build modes filter sRGB in linear light and ignore invisible color.
    @Test
    public void srgbMipmapColors() throws Exception {
        for (boolean compress : new boolean[] {false, true}) {
            PlatformProfile.Builder settings = mipmapSettings(MipmapFilter.MIPMAP_FILTER_SRGB);
            byte[] gray = generateRow(settings, compress, 0xff000000, 0xffffffff).imageDatas.get(1);
            assertEquals(188, gray[0] & 255);
            TextureGenerator.GenerateResult leaf = generateRow(settings, compress, 0xff00ff00, 0x00ff0000);
            assertEquals(255, leaf.imageDatas.get(0)[4] & 255);
            assertArrayEquals(new byte[] {0, -1, 0, -128}, leaf.imageDatas.get(1));
            settings.setPremultiplyAlpha(true);
            assertArrayEquals(new byte[] {0, -128, 0, -128},
                    generateRow(settings, compress, 0xff00ff00, 0x00ff0000).imageDatas.get(1));
        }
    }

    public static class MipmapTestCompressor extends TestTextureCompressor {
        @Override
        public String getName() {
            return "MipmapTest";
        }

        @Override
        public boolean supportsTextureCompressorPreset(TextureCompressorPreset preset) {
            return true;
        }

        @Override
        public byte[] compress(TextureCompressorPreset preset, TextureCompressorParams params, byte[] input) {
            return new byte[] {input[0]};
        }
    }

    // An extension encoder should receive the filtered bytes without needing access to previous mips.
    @Test
    public void filterBeforeCustomCompression() throws Exception {
        TestTextureCompressor encoder = new MipmapTestCompressor();
        TextureCompression.registerCompressor(encoder);
        TextureCompression.registerPreset(new TextureCompressorPreset("MipmapPreset", "Mipmaps", encoder.getName()));
        PlatformProfile.Builder settings = mipmapSettings(MipmapFilter.MIPMAP_FILTER_SRGB);
        settings.getFormatsBuilder(0).setCompressor(encoder.getName()).setCompressorPreset("MipmapPreset");
        assertArrayEquals(new byte[] {(byte) 188}, generateRow(settings, true, 0xff000000, 0xffffffff).imageDatas.get(1));
        assertEquals(4, generateRow(settings, false, 0xff000000, 0xffffffff).imageDatas.get(1).length);
    }

    // Ordinary averaging would reject both pairs at this cutoff. Equal samples must still stay equal.
    @Test
    public void preserveCutoutCoverage() throws Exception {
        PlatformProfile.Builder settings = mipmapSettings(MipmapFilter.MIPMAP_FILTER_DEFAULT)
                .setPreserveAlphaCoverage(true).setAlphaCutoff(0.75f);
        byte[] mip = generateRow(settings, false, 0xff000000, 0x50000000, 0xff000000, 0).imageDatas.get(1);
        assertTrue((mip[3] & 255) >= 192);
        assertTrue((mip[7] & 255) < 192);
        settings.setAlphaCutoff(0.5f);
        byte[] tied = generateRow(settings, false, 0xff000000, 0, 0, 0xff000000).imageDatas.get(1);
        assertEquals(tied[3], tied[7]);
        for (int color : new int[] {0, 0xffffffff}) {
            assertEquals((byte) color, generateRow(settings, false, color, color).imageDatas.get(1)[3]);
        }
    }

    // A flat fallback for cancelling normals must not bias the next mip. Alpha is independent data.
    @Test
    public void normalMapMipmaps() throws Exception {
        PlatformProfile.Builder settings = mipmapSettings(MipmapFilter.MIPMAP_FILTER_NORMAL_MAP).setPremultiplyAlpha(true);
        TextureGenerator.GenerateResult result = generateRow(settings, false, 0xff008080, 0x00ff7f7f, 0xffff8080, 0xffff8080);
        assertEquals(255, result.imageDatas.get(0)[4] & 255);
        assertArrayEquals(new byte[] {-128, -128, -1, -128, -1, -128, -128, -1}, result.imageDatas.get(1));
        assertArrayEquals(new byte[] {-1, -128, -128, -65}, result.imageDatas.get(2));
        byte[] diagonal = generateRow(settings, true, 0xffff8080, 0xff80ff80).imageDatas.get(1);
        assertEquals(218, diagonal[0] & 255);
        assertEquals(diagonal[0], diagonal[1]);
    }

    // Validate cutoffs only when the profile requests coverage-preserving mips.
    @Test
    public void mipmapCutoffValidation() throws Exception {
        PlatformProfile.Builder settings = mipmapSettings(MipmapFilter.MIPMAP_FILTER_DEFAULT).setPreserveAlphaCoverage(true);
        for (float invalid : new float[] {0, -1, 1.1f, Float.NaN}) {
            try {
                generateRow(settings.setAlphaCutoff(invalid), false, 0, 0);
                fail("Expected invalid alpha cutoff");
            } catch (TextureGeneratorException e) {
                assertTrue(e.getMessage().contains("cutoff"));
            }
        }
        assertEquals(1, generateRow(settings.setMipmaps(false), false, 0, 0).imageDatas.size());
    }

    static TextureProfile createASTCTextureProfile(TextureFormat textureFormat, boolean mipmaps, int maxTextureSize) {
        TextureFormatAlternative.Builder textureFormatAlt = TextureFormatAlternative.newBuilder();
        textureFormatAlt.setFormat(textureFormat);
        textureFormatAlt.setCompressionType(Graphics.TextureImage.CompressionType.COMPRESSION_TYPE_ASTC);
        textureFormatAlt.setCompressionLevel(CompressionLevel.FAST);

        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt.build());
        platformProfile.setMipmaps(mipmaps);
        platformProfile.setMaxTextureSize(maxTextureSize);
        platformProfile.setPremultiplyAlpha(false);

        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        textureProfile.setName("ASTC Test Profile");
        textureProfile.addPlatforms(platformProfile.build());
        return textureProfile.build();
    }

    static TextureProfile createHDRTextureProfile(TextureFormat textureFormat, boolean mipmaps, int maxTextureSize) {
        TextureFormatAlternative.Builder textureFormatAlt = TextureFormatAlternative.newBuilder();
        textureFormatAlt.setFormat(textureFormat);
        textureFormatAlt.setCompressionType(Graphics.TextureImage.CompressionType.COMPRESSION_TYPE_DEFAULT);
        textureFormatAlt.setCompressionLevel(CompressionLevel.NORMAL);

        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt.build());
        platformProfile.setMipmaps(mipmaps);
        platformProfile.setMaxTextureSize(maxTextureSize);
        platformProfile.setPremultiplyAlpha(false);

        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        textureProfile.setName("HDR Test Profile");
        textureProfile.addPlatforms(platformProfile.build());
        return textureProfile.build();
    }

    static float getFloat(byte[] data, int index) {
        return ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN).asFloatBuffer().get(index);
    }

    static void assertASTCMip(Image image, TextureGenerator.GenerateResult result, TextureFormat textureFormat, int mipIndex, int offset, int width, int height) {
        int expectedSize = TextureCompressorASTC.getCompressedDataSize(textureFormat, width, height);

        assertEquals(offset, image.getMipMapOffset(mipIndex));
        assertEquals(expectedSize, image.getMipMapSize(mipIndex));
        assertEquals(expectedSize, image.getMipMapSizeCompressed(mipIndex));
        assertEquals(width, image.getMipMapDimensions(mipIndex * 2));
        assertEquals(height, image.getMipMapDimensions(mipIndex * 2 + 1));
        assertEquals(expectedSize, result.imageDatas.get(mipIndex).length);
    }

    // Asserts that the pixel at x and y is of a certain color.
    static void assertPixel(Image image, byte[] data, int x, int y, int color) {
        int width = image.getWidth();
        int offset = (width * y + x) * 4;
        assertEquals((byte) (color >> 16), data[offset + 0]); // B
        assertEquals((byte) (color >> 8), data[offset + 1]);  // G
        assertEquals((byte) (color >> 0), data[offset + 2]);  // R
        assertEquals((byte) (color >> 24), data[offset + 3]); // A
    }

    // Unreadable streams report a texture format error instead of dereferencing a null image.
    @Test
    public void testUnknownTextureFormatFromStream() throws IOException {
        try {
            TextureGenerator.generate(new ByteArrayInputStream(new byte[12]), null, false, EnumSet.noneOf(FlipAxis.class));
            fail("Expected an unknown texture format error");
        } catch (TextureGeneratorException e) {
            assertEquals("Unknown texture format.", e.getMessage());
        }
    }

    // Bytes with an unrecognized signature use the same diagnostic through the ImageIO fallback.
    @Test
    public void testUnknownTextureFormatFromBytes() throws IOException {
        try {
            TextureGenerator.generate(new byte[12], null, false);
            fail("Expected an unknown texture format error");
        } catch (TextureGeneratorException e) {
            assertEquals("Unknown texture format.", e.getMessage());
        }
    }

    // Missing compression settings must report errors instead of silently falling back or dereferencing null.
    @Test
    public void testMissingTextureCompressionSettings() throws IOException {
        for (String[] settings : new String[][] {
            {"MISSING_COMPRESSOR", "BASISU_LOW", "Texture compressor 'MISSING_COMPRESSOR' not found."},
            {"BasisU", "MISSING_PRESET", "Texture compressor preset 'MISSING_PRESET' not found."}}) {
            TextureFormatAlternative.Builder format = TextureFormatAlternative.newBuilder()
                        .setFormat(TextureFormat.TEXTURE_FORMAT_RGBA)
                        .setCompressor(settings[0])
                        .setCompressorPreset(settings[1]);
            TextureProfile profile = TextureProfile.newBuilder()
                    .setName("Missing compression settings")
                    .addPlatforms(PlatformProfile.newBuilder()
                            .setOs(PlatformProfile.OS.OS_ID_GENERIC)
                            .setMipmaps(false)
                            .addFormats(format))
                    .build();
            try {
                TextureGenerator.generate(createFlipTestImage(), profile, true);
                fail("Expected a missing texture compression setting error");
            } catch (TextureGeneratorException e) {
                assertEquals(settings[2], e.getMessage());
            }
        }
    }

    @Test
    public void testRGBA() throws TextureGeneratorException, IOException {
        int[][] mipMaps = new int[][] {
            { 128, 64 },
            { 64, 32 },
            { 32, 16 },
            { 16, 8 },
            { 8, 4 },
            { 4, 2 },
            { 2, 1 },
            { 1, 1 } };

        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgba.png"));

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGBA, image.getFormat());
        assertEquals(mipMaps.length, image.getMipMapOffsetCount());

        int offset = 0;
        int i = 0;
        for (int[] dim : mipMaps) {
            int size = dim[0] * dim[1] * 4;
            assertEquals(offset, image.getMipMapOffset(i));
            assertEquals(size, image.getMipMapSize(i));
            offset += size;
            ++i;
        }
    }

    // Verifies HDR dimensions are returned through JNI, guarding against regressions in ImageInfo construction.
    @Test
    public void testHDRImageInfo() throws IOException {
        TexcLibraryJni.ImageInfo info = TexcLibraryJni.GetImageInfo(getFile("/hdr_2x2.hdr"));

        assertNotNull(info);
        assertEquals(2, info.width);
        assertEquals(2, info.height);
    }

    @Test
    public void testHDRDefaultRGBA32F() throws TextureGeneratorException, IOException {
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getFile("/hdr_2x2.hdr"), null, false, EnumSet.noneOf(FlipAxis.class));

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGBA32F, image.getFormat());
        assertEquals(2, image.getWidth());
        assertEquals(2, image.getHeight());
        assertEquals(2, image.getMipMapOffsetCount());
        assertEquals(64, image.getMipMapSize(0));
        assertEquals(16, image.getMipMapSize(1));
        assertEquals(80, image.getDataSize());

        byte[] firstMip = result.imageDatas.get(0);
        assertEquals(1.0f, getFloat(firstMip, 0), 0.0001f);
        assertEquals(0.0f, getFloat(firstMip, 1), 0.0001f);
        assertEquals(0.0f, getFloat(firstMip, 2), 0.0001f);
        assertEquals(1.0f, getFloat(firstMip, 3), 0.0001f);
    }

    @Test
    public void testHDRProfileRGBA16F() throws TextureGeneratorException, IOException {
        TextureProfile textureProfile = createHDRTextureProfile(TextureFormat.TEXTURE_FORMAT_RGBA16F, false, 0);
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getFile("/hdr_2x2.hdr"), textureProfile, false, EnumSet.noneOf(FlipAxis.class));

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGBA16F, image.getFormat());
        assertEquals(1, image.getMipMapOffsetCount());
        assertEquals(32, image.getMipMapSize(0));
        assertEquals(32, image.getDataSize());

        byte[] firstMip = result.imageDatas.get(0);
        assertEquals(0x00, firstMip[0] & 0xff);
        assertEquals(0x3c, firstMip[1] & 0xff);
    }

    @Test
    public void testHDRProfileASTC() throws TextureGeneratorException, IOException {
        TextureFormat textureFormat = TextureFormat.TEXTURE_FORMAT_RGBA_ASTC_4X4;
        TextureProfile textureProfile = createASTCTextureProfile(textureFormat, true, 0);
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getFile("/hdr_2x2.hdr"), textureProfile, true, EnumSet.noneOf(FlipAxis.class));

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(textureFormat, image.getFormat());
        assertEquals(Graphics.TextureImage.CompressionType.COMPRESSION_TYPE_ASTC, image.getCompressionType());
        assertEquals(2, image.getMipMapOffsetCount());

        assertASTCMip(image, result, textureFormat, 0, 0, 2, 2);
        assertASTCMip(image, result, textureFormat, 1, 16, 1, 1);
        assertEquals(32, image.getDataSize());
    }

    @Test
    public void testRGB() throws TextureGeneratorException, IOException {
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgb.png"));

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGB, image.getFormat());
    }

    @Test
    public void testLuminance() throws TextureGeneratorException, IOException {
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_lum.png"));

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(TextureFormat.TEXTURE_FORMAT_LUMINANCE, image.getFormat());
    }

    @Test
    public void testLuminanceAlpha() throws TextureGeneratorException, IOException {
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_luma.png"));

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(TextureFormat.TEXTURE_FORMAT_LUMINANCE_ALPHA, image.getFormat());
    }

    @Test
    public void testIndexed() throws TextureGeneratorException, IOException {
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_idx.png"));

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGBA, image.getFormat());
    }

    @Test
    public void testMipMaps() throws TextureGeneratorException, IOException {
        int[][] mipMaps = new int[][] {
            { 256, 256 },
            { 128, 128 },
            { 64, 64 },
            { 32, 32 },
            { 16, 16 },
            { 8, 8 },
            { 4, 4 },
            { 2, 2 },
            { 1, 1 } };

        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("btn_next_level.png"));

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGBA, image.getFormat());
        assertEquals(mipMaps.length, image.getMipMapOffsetCount());

        int offset = 0;
        int i = 0;
        for (int[] dim : mipMaps) {
            int size = dim[0] * dim[1] * 4;
            assertEquals(offset, image.getMipMapOffset(i));
            assertEquals(size, image.getMipMapSize(i));
            offset += size;
            ++i;
        }

        int resultLength = 0;
        for (byte[] bytes : result.imageDatas) {
            resultLength += bytes.length;
        }

        assertEquals(offset, resultLength);
    }

    @Test
    public void testClosestPowerTwoScale() throws TextureGeneratorException, IOException {
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("127_65_rgba.png"));

        Image image = result.textureImage.getAlternatives(0);
        assertEquals(128, image.getWidth());
        assertEquals(64, image.getHeight());
        assertEquals(127, image.getOriginalWidth());
        assertEquals(65, image.getOriginalHeight());
    }

    @Test
    public void testCompile16BitPerChannelTexture() throws TextureGeneratorException, IOException {
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("16_bit_texture.png"));

        Image image = result.textureImage.getAlternatives(0);
        assertEquals(8, image.getWidth());
        assertEquals(8, image.getHeight());
        assertEquals(6, image.getOriginalWidth());
        assertEquals(8, image.getOriginalHeight());
    }

    @Test
    public void testClosestPowerTwo() throws TextureGeneratorException, IOException {
        assertEquals(128, TextureUtil.closestPOT(127));
        assertEquals(128, TextureUtil.closestPOT(129));

        assertEquals(1, TextureUtil.closestPOT(1));
        assertEquals(2, TextureUtil.closestPOT(2));
        assertEquals(4, TextureUtil.closestPOT(3));
        assertEquals(4, TextureUtil.closestPOT(5));
        assertEquals(8, TextureUtil.closestPOT(6));
        assertEquals(8, TextureUtil.closestPOT(7));
        assertEquals(8, TextureUtil.closestPOT(8));
        assertEquals(8, TextureUtil.closestPOT(9));
        assertEquals(8, TextureUtil.closestPOT(10));
    }

    @Test
    public void testPreMultipliedAlpha() throws TextureGeneratorException, IOException {
        BufferedImage srcImage = new BufferedImage(1, 1, BufferedImage.TYPE_4BYTE_ABGR);
        // full transparent white pixel
        int pixel = (0 << 24) | (255 << 16) | (255 << 8) | (255 << 0);
        srcImage.setRGB(0, 0, pixel);
        TextureGenerator.GenerateResult result = TextureGenerator.generate(srcImage, null, true);

        Image image = result.textureImage.getAlternatives(0);
        assertEquals((byte) 0, result.imageDatas.get(0)[0]);
        assertEquals((byte) 0, result.imageDatas.get(0)[1]);
        assertEquals((byte) 0, result.imageDatas.get(0)[2]);
        assertEquals((byte) 0, result.imageDatas.get(0)[3]);
    }

    @Test
    public void testTextureProfileCompressors() throws TextureGeneratorException, IOException {
        BufferedImage srcImage = new BufferedImage(1, 1, BufferedImage.TYPE_4BYTE_ABGR);
        // full transparent white pixel
        int pixel = (0 << 24) | (255 << 16) | (255 << 8) | (255 << 0);
        srcImage.setRGB(0, 0, pixel);

        // Create the texture compressor + preset
        TextureCompressorPreset presetOne = new TextureCompressorPreset("TestCompressorPresetOne", "Test Compressor One", "TestCompressor");
        assertNotNull(presetOne);

        presetOne.setOptionInt("test_int", 1337);
        presetOne.setOptionFloat("test_float", 99.0f);
        presetOne.setOptionString("test_string", "test_string");

        TestTextureCompressor testCompressor = new TestTextureCompressor();
        testCompressor.expectedOptionOne = 1337;
        testCompressor.expectedOptionTwo = 99.0f;
        testCompressor.expectedOptionThree = "test_string";
        testCompressor.expectedBytes[0] = (byte) 32;
        testCompressor.expectedBytes[1] = (byte) 64;
        testCompressor.expectedBytes[2] = (byte) 128;
        testCompressor.expectedBytes[3] = (byte) 255;

        TextureCompression.registerCompressor(testCompressor);
        TextureCompression.registerPreset(presetOne);

        // Create a texture profile with texture compression
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_RGBA);
        textureFormatAlt1.setCompressor("TestCompressor");
        textureFormatAlt1.setCompressorPreset("TestCompressorPresetOne");

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);
        platformProfile.setPremultiplyAlpha(false);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        TextureGenerator.GenerateResult result = TextureGenerator.generate(srcImage, textureProfile.build(), true);

        assertEquals((byte) 32, result.imageDatas.get(0)[0]);
        assertEquals((byte) 64, result.imageDatas.get(0)[1]);
        assertEquals((byte) 128, result.imageDatas.get(0)[2]);
        assertEquals((byte) 255, result.imageDatas.get(0)[3]);
    }

    @Test
    public void testNoPreMultipliedAlpha() throws TextureGeneratorException, IOException {
        BufferedImage srcImage = new BufferedImage(1, 1, BufferedImage.TYPE_4BYTE_ABGR);
        // full transparent white pixel
        int pixel = (0 << 24) | (255 << 16) | (255 << 8) | (255 << 0);
        srcImage.setRGB(0, 0, pixel);

        // Create a texture profile with texture compression
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_RGBA);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.FAST);

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);
        platformProfile.setPremultiplyAlpha(false);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        TextureGenerator.GenerateResult result = TextureGenerator.generate(srcImage, textureProfile.build(), true);

        assertEquals((byte) 255, result.imageDatas.get(0)[0]);
        assertEquals((byte) 255, result.imageDatas.get(0)[1]);
        assertEquals((byte) 255, result.imageDatas.get(0)[2]);
        assertEquals((byte) 0, result.imageDatas.get(0)[3]);
    }

    @Test
    public void testTextureProfilesNoCompressionETC1() throws TextureGeneratorException, IOException {
        // Create a texture profile with texture compression
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_RGB_ETC1);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.NORMAL);

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        // Generate texture without compression applied
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgba.png"), textureProfile.build(), false);

        assertEquals(1, result.textureImage.getAlternativesCount());
        assertEquals(128, result.textureImage.getAlternatives(0).getWidth());
        assertEquals(64, result.textureImage.getAlternatives(0).getHeight());
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGB, result.textureImage.getAlternatives(0).getFormat());
    }

    @Test
    public void testTextureProfilesNoCompressionPVRTC() throws TextureGeneratorException, IOException {
        // Create a texture profile with texture compression
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.NORMAL);

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        // Generate texture without compression applied
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgba.png"), textureProfile.build(), false);

        assertEquals(1, result.textureImage.getAlternativesCount());
        assertEquals(128, result.textureImage.getAlternatives(0).getWidth());
        assertEquals(64, result.textureImage.getAlternatives(0).getHeight());
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGBA, result.textureImage.getAlternatives(0).getFormat());
    }

    @Test
    public void testNoFlip() throws TextureGeneratorException, IOException {
        TextureGenerator.GenerateResult result = TextureGenerator.generate(createFlipTestImage(), null, false, EnumSet.noneOf(FlipAxis.class));

        Image image = result.textureImage.getAlternatives(0);
        assertPixel(image, result.imageDatas.get(0), 0, 0, pixelWhite);
        assertPixel(image, result.imageDatas.get(0), 1, 0, pixelRed);
        assertPixel(image, result.imageDatas.get(0), 0, 1, pixelGreen);
        assertPixel(image, result.imageDatas.get(0), 1, 1, pixelBlue);
    }

    @Test
    public void testFlipX() throws TextureGeneratorException, IOException {
        TextureGenerator.GenerateResult result = TextureGenerator.generate(createFlipTestImage(), null, false, EnumSet.of(FlipAxis.FLIP_AXIS_X));

        Image image = result.textureImage.getAlternatives(0);
        assertPixel(image, result.imageDatas.get(0), 0, 0, pixelRed);
        assertPixel(image, result.imageDatas.get(0), 1, 0, pixelWhite);
        assertPixel(image, result.imageDatas.get(0), 0, 1, pixelBlue);
        assertPixel(image, result.imageDatas.get(0), 1, 1, pixelGreen);
    }

    @Test
    public void testFlipY() throws TextureGeneratorException, IOException {
        TextureGenerator.GenerateResult result = TextureGenerator.generate(createFlipTestImage(), null, false, EnumSet.of(FlipAxis.FLIP_AXIS_Y));

        Image image = result.textureImage.getAlternatives(0);
        assertPixel(image, result.imageDatas.get(0), 0, 0, pixelGreen);
        assertPixel(image, result.imageDatas.get(0), 1, 0, pixelBlue);
        assertPixel(image, result.imageDatas.get(0), 0, 1, pixelWhite);
        assertPixel(image, result.imageDatas.get(0), 1, 1, pixelRed);
    }

    @Test
    public void testFlipXY() throws TextureGeneratorException, IOException {
        TextureGenerator.GenerateResult result = TextureGenerator.generate(createFlipTestImage(), null, false, EnumSet.of(FlipAxis.FLIP_AXIS_X, FlipAxis.FLIP_AXIS_Y));

        Image image = result.textureImage.getAlternatives(0);
        assertPixel(image, result.imageDatas.get(0), 0, 0, pixelBlue);
        assertPixel(image, result.imageDatas.get(0), 1, 0, pixelGreen);
        assertPixel(image, result.imageDatas.get(0), 0, 1, pixelRed);
        assertPixel(image, result.imageDatas.get(0), 1, 1, pixelWhite);
    }

    @Test
    public void testTextureProfilesFormat() throws TextureGeneratorException, IOException {

        // Create a texture profile with texture compression
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_RGB_ETC1);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.NORMAL);

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgba.png"), textureProfile.build(), true);

        assertEquals(1, result.textureImage.getAlternativesCount());
        assertEquals(128, result.textureImage.getAlternatives(0).getWidth());
        assertEquals(64, result.textureImage.getAlternatives(0).getHeight());

        // NOTE: We've currently disabled the PVRTC/ETC compression, and use UASTC as default instead
        //assertEquals(TextureFormat.TEXTURE_FORMAT_RGB_ETC1, texture.getAlternatives(0).getFormat());
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGB, result.textureImage.getAlternatives(0).getFormat());
    }

    @Test
    public void testTextureProfilesMaxSize() throws TextureGeneratorException, IOException {

        // Create a texture profile with a max texture size
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_RGB);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.NORMAL);

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(16);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgba.png"), textureProfile.build(), true);

        assertEquals(16, result.textureImage.getAlternatives(0).getWidth());
        assertEquals(8, result.textureImage.getAlternatives(0).getHeight());
    }

    // ASTC texture metadata should keep the logical image size even though the
    // compressed payload covers ceil-divided texel blocks.
    @Test
    public void testTextureProfilesASTCKeepsLogicalDimensions() throws TextureGeneratorException, IOException {
        TextureFormat textureFormat = TextureFormat.TEXTURE_FORMAT_RGBA_ASTC_6X6;
        TextureProfile textureProfile = createASTCTextureProfile(textureFormat, false, 0);

        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgba.png"), textureProfile, true);

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(textureFormat, image.getFormat());
        assertEquals(Graphics.TextureImage.CompressionType.COMPRESSION_TYPE_ASTC, image.getCompressionType());
        assertEquals(128, image.getWidth());
        assertEquals(64, image.getHeight());
        assertEquals(128, image.getOriginalWidth());
        assertEquals(64, image.getOriginalHeight());
        assertEquals(1, image.getMipMapOffsetCount());
        assertEquals(2, image.getMipMapDimensionsCount());

        assertASTCMip(image, result, textureFormat, 0, 0, 128, 64);
        assertEquals(TextureCompressorASTC.getCompressedDataSize(textureFormat, 128, 64), image.getDataSize());
    }

    // Max-size handling and mip metadata must be based on logical dimensions,
    // not the larger ASTC block coverage used for byte-size calculations.
    @Test
    public void testTextureProfilesASTCMaxSizeDoesNotUseBlockCoverageAsDimensions() throws TextureGeneratorException, IOException {
        TextureFormat textureFormat = TextureFormat.TEXTURE_FORMAT_RGBA_ASTC_6X6;
        TextureProfile textureProfile = createASTCTextureProfile(textureFormat, true, 16);
        BufferedImage srcImage = new BufferedImage(16, 16, BufferedImage.TYPE_4BYTE_ABGR);

        TextureGenerator.GenerateResult result = TextureGenerator.generate(srcImage, textureProfile, true);

        int[][] mipMaps = new int[][] {
            { 16, 16 },
            { 8, 8 },
            { 4, 4 },
            { 2, 2 },
            { 1, 1 } };

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(textureFormat, image.getFormat());
        assertEquals(16, image.getWidth());
        assertEquals(16, image.getHeight());
        assertEquals(mipMaps.length, image.getMipMapOffsetCount());
        assertEquals(mipMaps.length * 2, image.getMipMapDimensionsCount());

        int offset = 0;
        for (int i = 0; i < mipMaps.length; ++i) {
            int width = mipMaps[i][0];
            int height = mipMaps[i][1];
            assertASTCMip(image, result, textureFormat, i, offset, width, height);
            offset += TextureCompressorASTC.getCompressedDataSize(textureFormat, width, height);
        }
        assertEquals(offset, image.getDataSize());
    }

    // Non-square ASTC blocks must use independent block widths and heights
    // when calculating compressed mip sizes.
    @Test
    public void testTextureProfilesASTCAsymmetricBlockSize() throws TextureGeneratorException, IOException {
        TextureFormat textureFormat = TextureFormat.TEXTURE_FORMAT_RGBA_ASTC_6X5;
        TextureProfile textureProfile = createASTCTextureProfile(textureFormat, false, 16);
        BufferedImage srcImage = new BufferedImage(16, 16, BufferedImage.TYPE_4BYTE_ABGR);

        TextureGenerator.GenerateResult result = TextureGenerator.generate(srcImage, textureProfile, true);

        assertEquals(1, result.textureImage.getAlternativesCount());
        Image image = result.textureImage.getAlternatives(0);
        assertEquals(textureFormat, image.getFormat());
        assertEquals(16, image.getWidth());
        assertEquals(16, image.getHeight());
        assertEquals(1, image.getMipMapOffsetCount());
        assertEquals(2, image.getMipMapDimensionsCount());

        assertASTCMip(image, result, textureFormat, 0, 0, 16, 16);
        assertEquals(TextureCompressorASTC.getCompressedDataSize(textureFormat, 16, 16), image.getDataSize());
    }


    @Test
    public void testTextureProfilesMultiplePlatforms() throws TextureGeneratorException, IOException {

        // Create a texture profile with multiple platforms and formats
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile1 = PlatformProfile.newBuilder();
        PlatformProfile.Builder platformProfile2 = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt2 = TextureFormatAlternative.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt3 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_RGB_PVRTC_4BPPV1);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.FAST);
        textureFormatAlt2.setFormat(TextureFormat.TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1);
        textureFormatAlt2.setCompressionLevel(CompressionLevel.FAST);
        textureFormatAlt3.setFormat(TextureFormat.TEXTURE_FORMAT_RGB);
        textureFormatAlt3.setCompressionLevel(CompressionLevel.NORMAL);

        platformProfile1.setOs(PlatformProfile.OS.OS_ID_IOS);
        platformProfile1.addFormats(textureFormatAlt1.build());
        platformProfile1.addFormats(textureFormatAlt2.build());
        platformProfile1.setMipmaps(false);
        platformProfile1.setMaxTextureSize(16);

        platformProfile2.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile2.addFormats(textureFormatAlt3.build());
        platformProfile2.setMipmaps(false);
        platformProfile2.setMaxTextureSize(0);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile1.build());
        textureProfile.addPlatforms(platformProfile2.build());

        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgba.png"), textureProfile.build(), true);

        assertEquals(3, result.textureImage.getAlternativesCount());

        // PVR will result in square textures

        // NOTE: We've currently disabled the PVRTC/ETC compression, and use UASTC as default instead

        //assertEquals(TextureFormat.TEXTURE_FORMAT_RGB_PVRTC_4BPPV1, texture.getAlternatives(0).getFormat());
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGB, result.textureImage.getAlternatives(0).getFormat());
        assertEquals(16, result.textureImage.getAlternatives(0).getWidth());
        assertEquals(8, result.textureImage.getAlternatives(0).getHeight());

        //assertEquals(TextureFormat.TEXTURE_FORMAT_RGBA_PVRTC_2BPPV1, texture.getAlternatives(1).getFormat());
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGBA, result.textureImage.getAlternatives(1).getFormat());
        assertEquals(16, result.textureImage.getAlternatives(1).getWidth());
        assertEquals(8, result.textureImage.getAlternatives(1).getHeight());


        //assertEquals(TextureFormat.TEXTURE_FORMAT_RGB, texture.getAlternatives(2).getFormat());
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGB, result.textureImage.getAlternatives(2).getFormat());
        assertEquals(128, result.textureImage.getAlternatives(2).getWidth());
        assertEquals(64, result.textureImage.getAlternatives(2).getHeight());
    }


    @Test
    public void testTextureProfilesPVRSquare() throws TextureGeneratorException, IOException {

        // Create a texture profile with texture compression
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_RGB_PVRTC_4BPPV1);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.FAST);

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgba.png"), textureProfile.build(), true);

        // PVR will result in square textures
        assertEquals(128, result.textureImage.getAlternatives(0).getWidth());
        assertEquals(64, result.textureImage.getAlternatives(0).getHeight());

        // NOTE: We've currently disabled the PVRTC/ETC compression, and use UASTC as default instead
        //assertEquals(TextureFormat.TEXTURE_FORMAT_RGB_PVRTC_4BPPV1, texture.getAlternatives(0).getFormat());
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGB, result.textureImage.getAlternatives(0).getFormat());
    }


    @Test
    public void testOptimalFormat() throws TextureGeneratorException, IOException {

        // Create a texture profile with texture compression
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_RGBA_PVRTC_4BPPV1);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.FAST);

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgb.png"), textureProfile.build(), true);

        // NOTE: We've currently disabled the PVRTC/ETC compression, and use UASTC as default instead
        // If input has less channels than target format, it should use a format in the same family with fewer channels (if available).
        //assertEquals(TextureFormat.TEXTURE_FORMAT_RGB_PVRTC_4BPPV1, texture.getAlternatives(0).getFormat());
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGB, result.textureImage.getAlternatives(0).getFormat());
    }


    @Test
    public void testOptimalFormatLUM2LUM() throws TextureGeneratorException, IOException {

        // Create a texture profile with texture compression
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_RGBA);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.FAST);

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_lum.png"), textureProfile.build(), true);

        // If input has less channels than target format (and is uncompressed) pick the format with equal components to not waste memory.
        assertEquals(TextureFormat.TEXTURE_FORMAT_LUMINANCE, result.textureImage.getAlternatives(0).getFormat());
        assertEquals(128 * 64 * 1, result.imageDatas.get(0).length);
    }

    @Test
    public void testOptimalFormatRGB2LUM() throws TextureGeneratorException, IOException {

        // Create a texture profile with texture compression
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_LUMINANCE);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.FAST);

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgb.png"), textureProfile.build(), true);

        // If input has more channels than target format (and is uncompressed) discard channels.
        assertEquals(TextureFormat.TEXTURE_FORMAT_LUMINANCE, result.textureImage.getAlternatives(0).getFormat());
        assertEquals(128 * 64 * 1, result.imageDatas.get(0).length);
    }

    @Test
    public void test16BPP() throws TextureGeneratorException, IOException {
        // Create a texture profile with texture compression
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt2 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_RGB_16BPP);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.FAST);
        textureFormatAlt2.setFormat(TextureFormat.TEXTURE_FORMAT_RGBA_16BPP);
        textureFormatAlt2.setCompressionLevel(CompressionLevel.FAST);

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.addFormats(textureFormatAlt2.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgba.png"), textureProfile.build(), true);

        // If input has more channels than target format (and is uncompressed) discard channels.
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGB_16BPP, result.textureImage.getAlternatives(0).getFormat());
        assertEquals(128 * 64 * 2, result.imageDatas.get(0).length);

        assertEquals(TextureFormat.TEXTURE_FORMAT_RGBA_16BPP, result.textureImage.getAlternatives(1).getFormat());
        assertEquals(128 * 64 * 2, result.imageDatas.get(1).length);
    }

    @Test
    public void testHavingProfileWithNoCompression() throws TextureGeneratorException, IOException {
        // Create a texture profile with texture compression
        TextureProfile.Builder textureProfile = TextureProfile.newBuilder();
        PlatformProfile.Builder platformProfile = PlatformProfile.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt1 = TextureFormatAlternative.newBuilder();
        TextureFormatAlternative.Builder textureFormatAlt2 = TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(TextureFormat.TEXTURE_FORMAT_LUMINANCE);
        textureFormatAlt1.setCompressionLevel(CompressionLevel.FAST);
        textureFormatAlt1.setCompressionType(Graphics.TextureImage.CompressionType.COMPRESSION_TYPE_BASIS_UASTC);

        textureFormatAlt2.setFormat(TextureFormat.TEXTURE_FORMAT_RGB);
        textureFormatAlt2.setCompressionLevel(CompressionLevel.FAST);
        textureFormatAlt2.setCompressionType(Graphics.TextureImage.CompressionType.COMPRESSION_TYPE_BASIS_UASTC);

        platformProfile.setOs(PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.addFormats(textureFormatAlt2.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        // Run the generator WITHOUT compression so we force a default profile
        TextureGenerator.GenerateResult result = TextureGenerator.generate(getClass().getResourceAsStream("128_64_rgba.png"), textureProfile.build(), false);

        assertEquals(TextureFormat.TEXTURE_FORMAT_LUMINANCE, result.textureImage.getAlternatives(0).getFormat());
        assertEquals(128 * 64, result.textureImage.getAlternatives(0).getDataSize());
        assertEquals(TextureFormat.TEXTURE_FORMAT_RGB, result.textureImage.getAlternatives(1).getFormat());
        assertEquals(128 * 64 * 3, result.textureImage.getAlternatives(1).getDataSize());
    }
}
