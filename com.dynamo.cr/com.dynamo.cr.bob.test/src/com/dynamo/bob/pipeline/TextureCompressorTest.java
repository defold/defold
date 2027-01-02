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

import com.defold.extension.pipeline.texture.ITextureCompressor;
import com.defold.extension.pipeline.texture.TestTextureCompressor;
import com.defold.extension.pipeline.texture.TextureCompression;
import com.defold.extension.pipeline.texture.TextureCompressorPreset;
import com.defold.extension.pipeline.texture.TextureCompressorUncompressed;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.fs.IResource;
import com.dynamo.graphics.proto.Graphics;
import org.junit.Before;
import org.junit.Test;

import java.lang.reflect.Field;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class TextureCompressorTest extends AbstractProtoBuilderTest {

    @Before
    public void setUp() {
        addTestFiles();
        ParseUtil.addParser("texture_profilesc", Graphics.TextureProfiles::parseFrom);
    }

    private void ensureBuildProject() throws Exception {
        // We need to build some dummy data
        addImage("/test.png", 16, 16);
        String src = "images: {"
                + "  image: \"/test.png\""
                + "}";
        build("/test.atlas", src);
    }

    @Test
    public void testDefaultCompressorExists() {
        ITextureCompressor defaultCompressor = TextureCompression.getCompressor(TextureCompressorUncompressed.TextureCompressorName);
        assertNotNull(defaultCompressor);
        assertEquals(defaultCompressor.getName(), TextureCompressorUncompressed.TextureCompressorName);
    }

    @Test
    public void testDefaultCompressorConcurrentFirstUse() throws Exception {
        // Simulate first use in a fresh Bob process. The registry is static and may have
        // already been populated by another test.
        Field compressorsField = TextureCompression.class.getDeclaredField("compressors");
        compressorsField.setAccessible(true);
        Map<?, ?> compressors = (Map<?, ?>) compressorsField.get(null);
        compressors.remove(TextureCompressorUncompressed.TextureCompressorName);

        Field presetsField = TextureCompression.class.getDeclaredField("presets");
        presetsField.setAccessible(true);
        Map<?, ?> presets = (Map<?, ?>) presetsField.get(null);
        presets.remove(TextureCompressorUncompressed.TextureCompressorUncompressedPresetName);

        int threadCount = 32;
        ExecutorService executor = Executors.newFixedThreadPool(threadCount);
        CountDownLatch ready = new CountDownLatch(threadCount);
        CountDownLatch start = new CountDownLatch(1);
        List<Future<ITextureCompressor>> futures = new ArrayList<>();
        try {
            for (int i = 0; i < threadCount; ++i) {
                futures.add(executor.submit(() -> {
                    ready.countDown();
                    start.await();
                    return TextureCompression.getCompressor(TextureCompressorUncompressed.TextureCompressorName);
                }));
            }

            assertTrue(ready.await(10, TimeUnit.SECONDS));
            start.countDown();

            ITextureCompressor defaultCompressor = futures.get(0).get(10, TimeUnit.SECONDS);
            for (Future<ITextureCompressor> future : futures) {
                assertSame(defaultCompressor, future.get(10, TimeUnit.SECONDS));
            }
            assertNotNull(TextureCompression.getPreset(TextureCompressorUncompressed.TextureCompressorUncompressedPresetName));
        } finally {
            executor.shutdownNow();
        }
    }

    @Test
    public void testCompressorNotExists() {
        ITextureCompressor notFound = TextureCompression.getCompressor("not_installed");
        assertNull(notFound);
    }

    // Enabling compression must reject a missing compressor even if the profile output is cached.
    @Test
    public void testMissingCompressorIsBuildErrorBeforeCache() throws Exception {
        String path = "/test.texture_profiles";
        String source = "profiles { name: \"Default\" platforms { os: OS_ID_GENERIC mipmaps: false "
                + "formats { format: TEXTURE_FORMAT_RGBA compressor: \"MISSING_COMPRESSOR\" "
                + "compressor_preset: \"UNCOMPRESSED\" } } }";
        getProject().setOption("texture-compression", "false");
        assertNotNull(getMessage(build(path, source), Graphics.TextureProfiles.class));

        getProject().setOption("texture-compression", "true");
        try {
            build(path, source);
            fail("Expected a missing compressor build error");
        } catch (CompileExceptionError e) {
            assertEquals(getProject().getResource(path).getPath(), e.getResource().getPath());
            assertEquals("Texture compressor 'MISSING_COMPRESSOR' not found in texture profile 'Default'.", e.getMessage());
        }
    }

    // Changing only the app manifest must revalidate cached and legacy profiles.
    @Test
    public void testExclusiveBasisTranscodersMacOS() throws Exception {
        checkBasisTranscoders("arm64-macos", "arm64-osx");
    }

    @Test
    public void testExclusiveBasisTranscodersWeb() throws Exception {
        checkBasisTranscoders("wasm-web", "wasm-web");
    }

    private void checkBasisTranscoders(String platform, String extenderPair) throws Exception {
        getProject().setOption("texture-compression", "true");
        getProject().setOption("platform", platform);
        getProject().setOption("architectures", platform);
        String path = "/test.texture_profiles";
        String profile = "profiles { name: \"Default\" platforms { os: OS_ID_GENERIC mipmaps: false formats { %s } } }";
        String uastc = profile.formatted("format: TEXTURE_FORMAT_RGBA compressor: \"BasisU\" compressor_preset: \"BASISU_LOW\"");
        String xuastc = profile.formatted("format: TEXTURE_FORMAT_RGBA_ASTC_8X8 compressor: \"XUASTC\" compressor_preset: \"XUASTC_EFFORT_0\"");
        build(path, uastc);
        assertIncompatibleProfile(path, xuastc, "XUASTC");

        addFile("/xu.appmanifest", "platforms:\n  " + extenderPair + ":\n    context:\n      excludeLibs: [basis_transcoder]\n      libs: [basis_transcoder_xuastc]\n");
        getProject().getProjectProperties().putStringValue("native_extension", "app_manifest", "xu.appmanifest");
        createProfileTask(path, xuastc);
        assertIncompatibleProfile(path, uastc, "UASTC");
        assertIncompatibleProfile(path, profile.formatted("format: TEXTURE_FORMAT_RGBA compression_type: COMPRESSION_TYPE_BASIS_UASTC"), "UASTC");

        addFile("/none.appmanifest", "platforms:\n  " + extenderPair + ":\n    context:\n      excludeLibs: [graphics_transcoder_basisu, basis_transcoder]\n      libs: [graphics_transcoder_null]\n");
        getProject().getProjectProperties().putStringValue("native_extension", "app_manifest", "none.appmanifest");
        assertIncompatibleProfile(path, xuastc, "XUASTC");
        assertIncompatibleProfile(path, uastc, "UASTC");
        createProfileTask(path, profile.formatted("format: TEXTURE_FORMAT_RGBA compressor: \"Uncompressed\" compressor_preset: \"UNCOMPRESSED\""));
        createProfileTask(path, profile.formatted("format: TEXTURE_FORMAT_RGBA_ASTC_8X8 compressor: \"ASTC\" compressor_preset: \"ASTC_QUALITY_100\""));
        getProject().setOption("texture-compression", "false");
        createProfileTask(path, uastc);
        createProfileTask(path, xuastc);
    }

    // The same texture files are shared by all architectures of a bundle.
    @Test
    public void testBasisTranscoderMustMatchAllArchitectures() throws Exception {
        getProject().setOption("platform", "arm64-macos");
        getProject().setOption("architectures", "arm64-macos,x86_64-macos");
        addFile("/mixed.appmanifest", "platforms:\n  arm64-osx:\n    context:\n      excludeLibs: [basis_transcoder]\n      libs: [basis_transcoder_xuastc]\n");
        getProject().getProjectProperties().putStringValue("native_extension", "app_manifest", "mixed.appmanifest");
        getProject().configurePreBuildProjectOptions();
        assertEquals("None", getProject().option("basis-transcoder", null));
    }

    // Validate the real manifest and profile without starting a remote engine build.
    private void createProfileTask(String path, String profile) throws Exception {
        addFile(path, profile);
        getProject().configurePreBuildProjectOptions();
        TextureProfilesBuilder builder = new TextureProfilesBuilder();
        builder.setProject(getProject());
        builder.create(getProject().getResource(path));
    }

    private void assertIncompatibleProfile(String path, String profile, String decoder) throws Exception {
        try {
            createProfileTask(path, profile);
            fail("Expected an incompatible " + decoder + " profile");
        } catch (CompileExceptionError e) {
            assertTrue(e.getMessage(), e.getMessage().contains("profile 'Default' requires " + decoder));
        }
    }

    // A profile with a missing preset must fail even when no image references it.
    @Test
    public void testMissingPresetIsProfileBuildError() throws Exception {
        getProject().setOption("texture-compression", "true");
        String path = "/test.texture_profiles";
        String source = "profiles { name: \"Default\" platforms { os: OS_ID_GENERIC mipmaps: false "
                + "formats { format: TEXTURE_FORMAT_RGBA compressor: \"BasisU\" "
                + "compressor_preset: \"MISSING_PRESET\" } } }";
        try {
            build(path, source);
            fail("Expected a missing preset build error");
        } catch (CompileExceptionError e) {
            assertEquals(getProject().getResource(path).getPath(), e.getResource().getPath());
            assertEquals("Texture compressor preset 'MISSING_PRESET' not found in texture profile 'Default'.", e.getMessage());
        }
    }

    // Unavailable compression settings for other target platforms must not block a build.
    @Test
    public void testCompressionValidationIgnoresInactivePlatforms() throws Exception {
        getProject().setOption("texture-compression", "true");
        getProject().setOption("platform", "x86_64-linux");
        String source = "profiles { name: \"Default\" "
                + "platforms { os: OS_ID_GENERIC mipmaps: false formats { format: TEXTURE_FORMAT_RGBA "
                + "compressor: \"Uncompressed\" compressor_preset: \"UNCOMPRESSED\" } } "
                + "platforms { os: OS_ID_WINDOWS mipmaps: false formats { format: TEXTURE_FORMAT_RGBA "
                + "compressor: \"MISSING_COMPRESSOR\" compressor_preset: \"MISSING_PRESET\" } } }";
        Graphics.TextureProfiles profiles = getMessage(build("/test.texture_profiles", source), Graphics.TextureProfiles.class);
        assertEquals(1, profiles.getProfiles(0).getPlatformsCount());
        assertEquals(Graphics.PlatformProfile.OS.OS_ID_GENERIC, profiles.getProfiles(0).getPlatforms(0).getOs());
    }

    // Legacy profiles may omit compressor names and presets and keep their compression fields.
    @Test
    public void testCompressionValidationAcceptsLegacyProfiles() throws Exception {
        getProject().setOption("texture-compression", "true");
        String source = "profiles { name: \"Default\" platforms { os: OS_ID_GENERIC mipmaps: false "
                + "formats { format: TEXTURE_FORMAT_RGBA compression_type: COMPRESSION_TYPE_BASIS_UASTC "
                + "compression_level: BEST } } }";
        Graphics.TextureProfiles profiles = getMessage(build("/test.texture_profiles", source), Graphics.TextureProfiles.class);
        Graphics.TextureFormatAlternative format = profiles.getProfiles(0).getPlatforms(0).getFormats(0);
        assertEquals("", format.getCompressor());
        assertEquals("", format.getCompressorPreset());
        assertEquals(Graphics.TextureImage.CompressionType.COMPRESSION_TYPE_BASIS_UASTC, format.getCompressionType());
        assertEquals(Graphics.TextureFormatAlternative.CompressionLevel.BEST, format.getCompressionLevel());
    }

    @Test
    public void testTextureCompressionPresets() throws Exception {
        ensureBuildProject();

        TextureCompressorPreset presetOne = TextureCompression.getPreset("PresetOne");
        assertNotNull(presetOne);

        assert (presetOne.getOptionInt("test_int") == 7);
        assert (presetOne.getOptionFloat("test_float") == 42.0);
        assert (presetOne.getOptionString("test_string").equals("test_preset_one"));

        TextureCompressorPreset presetTwo = TextureCompression.getPreset("PresetTwo");
        assert (presetTwo.getOptionInt("test_int") == 1337);
        assert (presetTwo.getOptionFloat("test_float") == 999.0);
        assert (presetTwo.getOptionString("test_string").equals("test_preset_two"));
    }

    @Test
    public void testTextureCompressionPresetsGettingUsed() throws Exception {
        TestTextureCompressor testCompressor = new TestTextureCompressor();
        TestTextureCompressor.expectedOptionOne = 1234;
        TestTextureCompressor.expectedOptionTwo = 8080.0f;
        TestTextureCompressor.expectedOptionThree = "test_default_param";

        Graphics.TextureProfile.Builder textureProfile = Graphics.TextureProfile.newBuilder();
        Graphics.PlatformProfile.Builder platformProfile = Graphics.PlatformProfile.newBuilder();
        Graphics.TextureFormatAlternative.Builder textureFormatAlt1 = Graphics.TextureFormatAlternative.newBuilder();

        textureFormatAlt1.setFormat(Graphics.TextureImage.TextureFormat.TEXTURE_FORMAT_RGBA);
        textureFormatAlt1.setCompressor("TestCompressor");
        textureFormatAlt1.setCompressorPreset("TEST_PRESET");

        platformProfile.setOs(Graphics.PlatformProfile.OS.OS_ID_GENERIC);
        platformProfile.addFormats(textureFormatAlt1.build());
        platformProfile.setMipmaps(false);
        platformProfile.setMaxTextureSize(0);
        platformProfile.setPremultiplyAlpha(false);

        textureProfile.setName("Test Profile");
        textureProfile.addPlatforms(platformProfile.build());

        Graphics.PathSettings genericPath = Graphics.PathSettings.newBuilder().setProfile("Test Profile").setPath("**").build();

        Graphics.TextureProfiles.Builder texProfilesBuilder = Graphics.TextureProfiles.newBuilder();
        texProfilesBuilder.addProfiles(textureProfile.build()).addPathSettings(genericPath);

        this.getProject().setOption("texture-compression", "true");

        this.getProject().getProjectProperties().putStringValue("graphics", "texture_profiles", "my.texture_profile");
        IResource res = this.getProject().getResource("my.texture_profilesc");
        res.output().setContent(texProfilesBuilder.build().toByteArray());
        TextureCompression.registerCompressor(testCompressor);
        ensureBuildProject();

        assert (TestTextureCompressor.didRun);
    }
}
