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

import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Progress;
import com.dynamo.bob.Task;
import com.dynamo.bob.TaskResult;
import com.dynamo.bob.font.FontRenderer;
import com.dynamo.bob.font.Fontc;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.fs.ResourceUtil;
import com.dynamo.bob.util.MurmurHash;
import com.dynamo.font.proto.GlyphBankProto.GlyphBank;
import com.dynamo.render.proto.Font.FontDesc;
import com.dynamo.render.proto.Font.FontMap;
import com.dynamo.render.proto.Font.FontRenderMode;
import com.dynamo.render.proto.Font.FontTextureFormat;
import com.dynamo.render.proto.Font.VectorFontMode;
import com.google.protobuf.Message;
import org.junit.Before;
import org.junit.Test;

import java.io.ByteArrayInputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.List;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotEquals;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class FontBuilderTest extends AbstractProtoBuilderTest {

    static FontMap getFontMap(List<Message> buildResults) {
        for (Message m : buildResults) {
            if (m instanceof FontMap) {
                return (FontMap) m;
            }
        }

        return null;
    }

    static GlyphBank getGlyphBank(List<Message> buildResults) {
        for (Message message : buildResults) {
            if (message instanceof GlyphBank) {
                return (GlyphBank) message;
            }
        }
        return null;
    }

    @Before
    public void setup() {
        addTestFiles();
        ParseUtil.addParser("ttf", content -> null);
        ParseUtil.addParser("otf", content -> null);
        ParseUtil.addParser("labelc", content -> com.dynamo.gamesys.proto.Label.LabelDesc.parseFrom(content));

        StringBuilder src = new StringBuilder();
        src.append("name: \"test_material\"\n");
        src.append("tags: \"text\"\n");
        src.append("vertex_program: \"/test.vp\"\n");
        src.append("fragment_program: \"/test.fp\"\n");
        addFile("/test.material", src.toString());
        addFile("/builtins/fonts/font.material", src.toString());
        addFile("/builtins/fonts/label.material", src.toString());

        src.append("samplers { name: \"curve_texture\" wrap_u: WRAP_MODE_CLAMP_TO_EDGE wrap_v: WRAP_MODE_CLAMP_TO_EDGE filter_min: FILTER_MODE_MIN_DEFAULT filter_mag: FILTER_MODE_MAG_DEFAULT }\n");
        src.append("samplers { name: \"band_texture\" wrap_u: WRAP_MODE_CLAMP_TO_EDGE wrap_v: WRAP_MODE_CLAMP_TO_EDGE filter_min: FILTER_MODE_MIN_NEAREST filter_mag: FILTER_MODE_MAG_NEAREST }\n");
        addFile("/test-vector.material", src.toString());

        src = new StringBuilder();
        src.append("name: \"test_2_material\"\n");
        src.append("tags: \"test_2\"\n");
        src.append("vertex_program: \"/test2.vp\"\n");
        src.append("fragment_program: \"/test2.fp\"\n");
        addFile("/test2.material", src.toString());

        String runtimeMaterial = "name: \"runtime_font_material\"\n"
                + "tags: \"text\"\n"
                + "vertex_program: \"/test.vp\"\n"
                + "fragment_program: \"/test.fp\"\n";
        String vectorRuntimeMaterial = runtimeMaterial
                + "samplers { name: \"curve_texture\" wrap_u: WRAP_MODE_CLAMP_TO_EDGE wrap_v: WRAP_MODE_CLAMP_TO_EDGE filter_min: FILTER_MODE_MIN_DEFAULT filter_mag: FILTER_MODE_MAG_DEFAULT }\n";
        vectorRuntimeMaterial += "samplers { name: \"band_texture\" wrap_u: WRAP_MODE_CLAMP_TO_EDGE wrap_v: WRAP_MODE_CLAMP_TO_EDGE filter_min: FILTER_MODE_MIN_NEAREST filter_mag: FILTER_MODE_MAG_NEAREST }\n";
        addFile("/builtins/fonts/font-df.material", runtimeMaterial);
        addFile("/builtins/fonts/font-vector.material", vectorRuntimeMaterial);
        addFile("/builtins/fonts/label-vector.material", vectorRuntimeMaterial);
        addFile("/builtins/fonts/label-df.material", runtimeMaterial);
    }

    @Test
    public void testAuthoredStylesAreCompiled() throws Exception {
        String source = "font: \"/Tuffy.ttf\"\nmaterial: \"/test.material\"\nsize: 16\n"
                + "render_mode: MODE_MULTI_LAYER\n"
                + "outline_width: 1.375\noutline_alpha: 0.3725\nshadow_alpha: 0.6235\n"
                + "shadow_x: 2.125\nshadow_y: -1.625\nshadow_blur: 0\n"
                + "styles { name: \"default\" }\n"
                + "styles { name: \"alert\" markup: \"<color=#123456><ul><strike><wave amplitude=2><shake amplitude=1>\" }\n";
        FontDesc.Builder description = FontDesc.newBuilder();
        com.google.protobuf.TextFormat.merge(source, description);
        FontMap compiled = getFontMap(build("/styles.font", source));
        assertEquals(com.dynamo.bob.font.FontStyles.compileStyles(description.build()), compiled.getStylesList());
        assertEquals(2, compiled.getStylesCount());
        com.dynamo.render.proto.Font.CompiledStyle defaults = compiled.getStyles(0);
        assertEquals(1.375f, defaults.getOutlineWidth(), 0.0f);
        assertEquals(0.3725f, defaults.getOutlineAlpha(), 0.0f);
        assertEquals(0.6235f, defaults.getShadowAlpha(), 0.0f);
        assertEquals(-1.625f, defaults.getShadowY(), 0.0f);
        assertEquals(0, defaults.getFlags() & ((1 << 2) | (1 << 4)));
        assertEquals(3, compiled.getStyles(1).getDecorationFlags());
        assertEquals(com.dynamo.render.proto.Font.StyleEffect.Type.WAVE, compiled.getStyles(1).getEffects(0).getType());
        assertEquals(com.dynamo.render.proto.Font.StyleEffect.Type.SHAKE, compiled.getStyles(1).getEffects(1).getType());
    }

    @Test
    public void testLegacyRenderModeDoesNotDisableDefaultStyleEffects() throws Exception {
        for (String outputFormat : new String[] { "TYPE_BITMAP", "TYPE_DISTANCE_FIELD" }) {
            for (String renderMode : new String[] { "", "render_mode: MODE_SINGLE_LAYER\n" }) {
                String source = "font: \"/Tuffy.ttf\"\nmaterial: \"/test.material\"\nsize: 16\ncharacters: \"A\"\n"
                        + "output_format: " + outputFormat + "\n" + renderMode
                        + "outline_width: 1.375\noutline_alpha: 0.3725\nshadow_alpha: 0.6235\n"
                        + "shadow_x: 2.125\nshadow_y: -1.625\nshadow_blur: 1\n";
                FontMap compiled = getFontMap(build("/single-layer.font", source));
                assertEquals(outputFormat.equals("TYPE_BITMAP") ? 1 : 7, compiled.getLayerMask());
                assertTrue(compiled.getStyles(0).getFlags() != 0);
                assertEquals(1.375f, compiled.getStyles(0).getOutlineWidth(), 0.0f);
                assertEquals(0.3725f, compiled.getStyles(0).getOutlineAlpha(), 0.0f);
                assertEquals(0.6235f, compiled.getStyles(0).getShadowAlpha(), 0.0f);
                assertEquals(1.375f, compiled.getOutlineWidth(), 0.0f);
                assertEquals(1, compiled.getShadowBlur());
                com.dynamo.render.proto.Font.CompiledStyle defaults = compiled.getStyles(0);
                assertEquals(1.375f, defaults.getOutlineWidth(), 0.0f);
                assertEquals(0.3725f, defaults.getOutlineAlpha(), 0.0f);
                assertEquals(0.6235f, defaults.getShadowAlpha(), 0.0f);

                FontRenderer.Params params = new FontRenderer.Params();
                params.size = 16.0f;
                params.cacheWidth = 128;
                params.cacheHeight = 128;
                params.outputBitmap = outputFormat.equals("TYPE_BITMAP");
                params.hasOutline = true;
                params.hasShadow = true;
                params.outlineWidth = compiled.getOutlineWidth();
                params.shadowBlur = compiled.getShadowBlur();
                params.shadowX = compiled.getShadowX();
                params.shadowY = compiled.getShadowY();
                params.sdfSpread = 6.0f;
                try (FontRenderer renderer = new FontRenderer("Tuffy.ttf", getProject().getResource("/Tuffy.ttf").getContent(), params)) {
                    renderer.setStyle(defaults.getNameHash(), com.dynamo.bob.font.FontStyles.toNativeStyle(defaults));
                    FontRenderer.Properties properties = new FontRenderer.Properties();
                    properties.width = 128.0f;
                    properties.height = 64.0f;
                    properties.leading = 1.0f;
                    properties.sdfScale = 1.0f;
                    properties.outlineColor = new float[] {0.0f, 0.0f, 1.0f, 1.0f};
                    properties.baseStyle = defaults.getNameHash();
                    properties.useBaseStyle = true;
                    renderer.setProperties(properties);
                    renderer.setText("A");
                    renderer.beginBatch();
                    renderer.generateTexture(0);
                    FontRenderer.VertexBufferRequirements requirements = renderer.getVertexBufferRequirements();
                    // Restoring the effects must keep one quad, not add outline and shadow quads.
                    assertEquals(6, requirements.vertexCount);
                    ByteBuffer vertices = ByteBuffer.allocateDirect(requirements.byteCount).order(ByteOrder.nativeOrder());
                    float[] transform = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                    renderer.getVertices(transform, vertices, requirements);
                    // FontGlyphVertex has a 72-byte stride: outline RGBA at 20, shadow RGBA at 24,
                    // and face/outline/shadow masks at 44. Alpha comparisons allow one byte of quantization.
                    for (int i = 0; i < requirements.vertexCount; ++i) {
                        int offset = i * 72;
                        assertEquals(0, Byte.toUnsignedInt(vertices.get(offset + 20)));
                        assertEquals(0, Byte.toUnsignedInt(vertices.get(offset + 21)));
                        assertEquals(255, Byte.toUnsignedInt(vertices.get(offset + 22)));
                        assertEquals(0.3725f * 255, Byte.toUnsignedInt(vertices.get(offset + 23)), 1.0f);
                        assertEquals(0.6235f * 255, Byte.toUnsignedInt(vertices.get(offset + 27)), 1.0f);
                        assertEquals(1.0f, vertices.getFloat(offset + 44), 0.0f);
                        assertEquals(1.0f, vertices.getFloat(offset + 48), 0.0f);
                        assertEquals(1.0f, vertices.getFloat(offset + 52), 0.0f);
                    }

                    // Without a base style, font opacity comes from draw properties. Applying the
                    // generated default must produce identical geometry, colors and SDF thresholds,
                    // including ignoring shadow X/Y offsets in the combined quad.
                    properties.useBaseStyle = false;
                    properties.outlineColor[3] = defaults.getOutlineAlpha();
                    properties.baseShadowAlpha = defaults.getShadowAlpha();
                    renderer.setProperties(properties);
                    renderer.beginBatch();
                    renderer.generateTexture(0);
                    FontRenderer.VertexBufferRequirements legacyRequirements = renderer.getVertexBufferRequirements();
                    assertEquals(requirements.vertexCount, legacyRequirements.vertexCount);
                    ByteBuffer legacyVertices = ByteBuffer.allocateDirect(legacyRequirements.byteCount);
                    renderer.getVertices(transform, legacyVertices, legacyRequirements);
                    assertEquals(legacyVertices.flip(), vertices.flip());
                }
            }
        }
    }

    // Spatial stop metadata survives the compiled font protobuf and restoration to native styles.
    @Test
    public void testSpatialGradientStyleSerialization() throws Exception {
        FontDesc.Builder font = FontDesc.newBuilder().setFont("/Tuffy.ttf").setMaterial("/test.material").setSize(16);
        font.addStyles(com.dynamo.render.proto.Font.StyleDesc.newBuilder().setName("default"));
        font.addStyles(com.dynamo.render.proto.Font.StyleDesc.newBuilder().setName("gradient").setMarkup(
                "<gradient type=linear fit=block angle=45 color0=#FF0000 color1=#00FF00 color2=#0000FF color3=#FFFF00 stop1=0.2 stop2=0.8>"));
        com.dynamo.render.proto.Font.CompiledStyle compiled = com.dynamo.bob.font.FontStyles.compileStyles(font.build()).get(1);
        compiled = com.dynamo.render.proto.Font.CompiledStyle.parseFrom(compiled.toByteArray());
        com.dynamo.bob.font.FontRenderer.StyleEffect effect = com.dynamo.bob.font.FontStyles.toNativeStyle(compiled).effects[0];
        assertEquals(1, effect.colorType);
        assertEquals(4, effect.stopCount);
        assertEquals(45.0f, effect.parameters[0], 0.0f);
        assertEquals(0.2f, effect.positions[1], 0.0f);
        assertEquals(0.8f, effect.positions[2], 0.0f);
        assertEquals(1.0f, effect.colors[0], 0.0f);
        assertEquals(1.0f, effect.colors[5], 0.0f);
        assertEquals(1.0f, effect.colors[10], 0.0f);
        assertEquals(1.0f, effect.colors[12], 0.0f);
        assertEquals(1.0f, effect.colors[13], 0.0f);
    }

    // Ellipse radii and rotation survive compilation and restoration of a named radial style.
    @Test
    public void testRadialEllipseStyleSerialization() throws Exception {
        FontDesc.Builder font = FontDesc.newBuilder().setFont("/Tuffy.ttf").setMaterial("/test.material").setSize(16);
        font.addStyles(com.dynamo.render.proto.Font.StyleDesc.newBuilder().setName("default"));
        font.addStyles(com.dynamo.render.proto.Font.StyleDesc.newBuilder().setName("ellipse").setMarkup(
                "<gradient type=radial fit=block pivot-x=0.3 pivot-y=0.7 radius=0.6 radius-y=0.25 angle=45 color0=#FF0000 color1=#0000FF>"));
        com.dynamo.render.proto.Font.CompiledStyle compiled = com.dynamo.bob.font.FontStyles.compileStyles(font.build()).get(1);
        compiled = com.dynamo.render.proto.Font.CompiledStyle.parseFrom(compiled.toByteArray());
        FontRenderer.StyleEffect effect = com.dynamo.bob.font.FontStyles.toNativeStyle(compiled).effects[0];
        assertEquals(2, effect.colorType);
        assertEquals(2, effect.stopCount);
        float[] parameters = {0.3f, 0.7f, 0.6f, 0.25f, 45.0f, 0.0f};
        assertEquals(parameters.length, compiled.getEffects(0).getParametersCount());
        assertEquals(parameters.length, effect.parameters.length);
        for (int i = 0; i < parameters.length; ++i) {
            assertEquals(parameters[i], effect.parameters[i], 0.0f);
        }
    }

    @Test
    public void testStyleMigrationAndDeletion() throws Exception {
        FontDesc.Builder font = FontDesc.newBuilder().setFont("/Tuffy.ttf").setMaterial("/test.material").setSize(16);
        List<com.dynamo.render.proto.Font.CompiledStyle> styles = com.dynamo.bob.font.FontStyles.compileStyles(font.build());
        assertEquals(4, styles.size());
        assertEquals("default", styles.get(0).getName());
        assertEquals("link", styles.get(1).getName());
        assertEquals(1, styles.get(1).getDecorationFlags());
        assertEquals(0, styles.get(1).getUnderlinePattern());
        font.addStyles(com.dynamo.render.proto.Font.StyleDesc.newBuilder().setName("default"));
        assertEquals(1, com.dynamo.bob.font.FontStyles.compileStyles(font.build()).size());
        for (String markup : new String[] { "<size=25%>", "<link>", "<sprite id=icon>", "<shake fit=span><color=#FC6600><size=25%>" }) {
            font.addStyles(com.dynamo.render.proto.Font.StyleDesc.newBuilder().setName("valid").setMarkup(markup));
            com.dynamo.render.proto.Font.CompiledStyle compiled = com.dynamo.bob.font.FontStyles.compileStyles(font.build()).get(1);
            compiled = com.dynamo.render.proto.Font.CompiledStyle.parseFrom(compiled.toByteArray());
            com.dynamo.bob.font.FontRenderer.Style restored = com.dynamo.bob.font.FontStyles.toNativeStyle(compiled);
            assertEquals(compiled.getFontSize(), restored.fontSize, 0.0f);
            assertEquals(compiled.getFontSizeUnit().getNumber(), restored.fontSizeUnit);
            if (markup.contains("<size")) {
                assertEquals(com.dynamo.render.proto.Font.CompiledStyle.FontSizeUnit.EM, compiled.getFontSizeUnit());
                assertEquals(0.25f, restored.fontSize, 0.0f);
                assertEquals(com.dynamo.bob.font.FontRenderer.Style.SIZE_EM, restored.fontSizeUnit);
            }
            font.removeStyles(1);
        }
        for (String markup : new String[] { "text", "<size=invalid>", "<style=other>", "<color=#fff></color>", "<wave unknown=1>" }) {
            font.addStyles(com.dynamo.render.proto.Font.StyleDesc.newBuilder().setName("invalid").setMarkup(markup));
            try {
                com.dynamo.bob.font.FontStyles.compileStyles(font.build());
                fail("Accepted invalid style: " + markup);
            } catch (IllegalArgumentException expected) {
                assertTrue(expected.getMessage().contains("invalid"));
            }
            font.removeStyles(1);
        }
    }

    // Style build failures retain the native diagnostic and identify the authored style and invalid radius.
    @Test
    public void testGradientStyleDiagnostic() {
        com.dynamo.render.proto.Font.FontDesc font = com.dynamo.render.proto.Font.FontDesc.newBuilder()
                .setFont("/Tuffy.ttf").setMaterial("/test.material").setSize(16)
                .addStyles(com.dynamo.render.proto.Font.StyleDesc.newBuilder().setName("ellipse")
                        .setMarkup("<gradient type=radial radius-x=0 color0=#FF0000>"))
                .build();
        try {
            com.dynamo.bob.font.FontStyles.compileStyles(font);
            fail("Accepted a style with a zero gradient radius");
        } catch (IllegalArgumentException exception) {
            assertTrue(exception.getMessage().contains("Font style 'ellipse'"));
            assertTrue(exception.getMessage().contains("gradient radius must be greater than zero"));
            com.dynamo.bob.font.FontRenderer.MarkupException cause =
                    (com.dynamo.bob.font.FontRenderer.MarkupException) exception.getCause();
            assertEquals(15, cause.error.errorType);
            assertEquals(1, cause.error.line);
            assertEquals(32, cause.error.column);
        }
    }

    @Test
    public void testLabelAndGuiStyleSelection() throws Exception {
        ParseUtil.addParser("labelc", com.dynamo.gamesys.proto.Label.LabelDesc::parseFrom);
        addFile("/styles.font", "font: \"/Tuffy.ttf\"\nmaterial: \"/test.material\"\nsize: 16\nstyles { name: \"default\" }\nstyles { name: \"notice\" markup: \"<ul>\" }\n");
        for (String style : new String[] { null, "default", "", "notice" }) {
            String label = "size { x: 100 y: 32 }\nfont: \"/styles.font\"\nmaterial: \"/test.material\"\ntext: \"A\"\n"
                    + (style == null ? "" : "style: \"" + style + "\"\n");
            String expectedStyle = style == null ? "default" : style;
            boolean found = false;
            for (Message result : build("/selection.label", label)) {
                if (result instanceof com.dynamo.gamesys.proto.Label.LabelDesc) {
                    com.dynamo.gamesys.proto.Label.LabelDesc compiled = (com.dynamo.gamesys.proto.Label.LabelDesc) result;
                    assertEquals(expectedStyle, compiled.getStyle());
                    assertEquals(expectedStyle.isEmpty() ? 0 : MurmurHash.hash64(expectedStyle), compiled.getStyleHash());
                    found = true;
                }
            }
            assertTrue(found);
        }
        try {
            build("/missing.label", "size { x: 100 y: 32 }\nfont: \"/styles.font\"\nmaterial: \"/test.material\"\ntext: \"A\"\nstyle: \"missing\"\n");
            fail("Accepted a missing Label style");
        } catch (CompileExceptionError expected) {
            assertTrue(expected.getMessage().contains("missing"));
        }
        String gui = "material: \"/test.material\"\nfonts { name: \"font\" font: \"/styles.font\" }\nnodes { type: TYPE_TEXT id: \"text\" font: \"font\" text: \"A\" style: \"notice\" }\n";
        build("/selection.gui", gui);
        try {
            build("/missing.gui", gui.replace("style: \"notice\"", "style: \"missing\""));
            fail("Accepted a missing GUI style");
        } catch (CompileExceptionError expected) {
            assertTrue(expected.getMessage().contains("missing"));
        }
    }

    // Labels retain authored arc controls, supply backward-compatible defaults, and reject invalid sweeps.
    @Test
    public void testLabelArcProperties() throws Exception {
        ParseUtil.addParser("labelc", com.dynamo.gamesys.proto.Label.LabelDesc::parseFrom);
        addFile("/arc.font", "font: \"/Tuffy.ttf\"\nmaterial: \"/test.material\"\nsize: 16\n");
        String label = "size { x: 100 y: 32 }\nfont: \"/arc.font\"\nmaterial: \"/test.material\"\ntext: \"AA\\nAA\"\n";
        String controls = "arc_radius: -200\narc_angle: 120\n";
        for (boolean authored : new boolean[] { false, true }) {
            boolean found = false;
            for (Message result : build("/arc.label", label + (authored ? controls : ""))) {
                if (result instanceof com.dynamo.gamesys.proto.Label.LabelDesc) {
                    com.dynamo.gamesys.proto.Label.LabelDesc compiled = (com.dynamo.gamesys.proto.Label.LabelDesc) result;
                    assertEquals(authored ? -200.0f : 100.0f, compiled.getArcRadius(), 0.0f);
                    assertEquals(authored ? 120.0f : 0.0f, compiled.getArcAngle(), 0.0f);
                    found = true;
                }
            }
            assertTrue(found);
        }
        for (String invalid : new String[] {"arc_angle: 361\n", "arc_angle: -1\n", "arc_radius: nan\n"}) {
            try {
                build("/invalid_arc.label", label + invalid);
                fail("Accepted invalid arc parameters");
            } catch (CompileExceptionError expected) {
                assertTrue(expected.getMessage().contains("arc"));
            }
        }
    }

    @Test
    public void testTTF() throws Exception {

        StringBuilder src = new StringBuilder();
        src.append("font: \"/Tuffy.ttf\"\n");
        src.append("material: \"/test-vector.material\"\n");
        src.append("size: 16\n");
        src.append("runtime: true\n");
        src.append("output_format: TYPE_BITMAP\n");
        src.append("render_mode: MODE_SINGLE_LAYER\n");
        src.append("characters: \"ABC\"\n");
        src.append("all_chars: true\n");
        src.append("shadow_blur: 3\n");
        src.append("shadow_alpha: 1\n");
        src.append("vector_font_mode: VECTOR_FONT_MODE_VECTOR\n");

        FontMap fontMap = getFontMap(build("/test.font", src.toString()));
        assertEquals(fontMap.getMaterial(), ResourceUtil.minifyPath("/test-vector.materialc"));
        assertEquals(FontTextureFormat.TYPE_DISTANCE_FIELD, fontMap.getOutputFormat());
        assertEquals(FontRenderMode.MODE_MULTI_LAYER, fontMap.getRenderMode());
        assertEquals("ABC", fontMap.getCharacters());
        assertTrue(!fontMap.getAllChars());
        assertEquals("/Tuffy.ttf", fontMap.getFont());
        assertTrue(fontMap.getGlyphBank().isEmpty());
        assertEquals(16, fontMap.getSize());
        assertTrue(!fontMap.hasAntialias());
    }

    // Static vector fonts bake curves and omit the source font from the runtime resources.
    @Test
    public void testStaticVectorFontBakesCurvesWithoutCopyingSourceFont() throws Exception {
        StringBuilder src = new StringBuilder();
        src.append("font: \"/Tuffy.ttf\"\n");
        src.append("material: \"/test-vector.material\"\n");
        src.append("vector_font_mode: VECTOR_FONT_MODE_VECTOR\n");
        src.append("runtime: false\n");
        src.append("characters: \"A\"\n");

        addFile("/static-vector.font", src.toString());
        getProject().setInputs(Collections.singletonList("/static-vector.font"));
        List<TaskResult> results = getProject().build(Progress.discarding(), "build");
        FontMap fontMap = null;
        GlyphBank glyphBank = null;
        for (TaskResult result : results) {
            assertTrue(result.getMessage(), result.isOk());
            for (IResource output : result.getTask().getOutputs()) {
                assertTrue("Static vector font copied source font to build output: " + output.getPath(),
                        !output.getPath().endsWith(".ttf"));
                Message message = ParseUtil.parse(output);
                if (message instanceof FontMap)
                    fontMap = (FontMap) message;
                else if (message instanceof GlyphBank)
                    glyphBank = (GlyphBank) message;
            }
        }

        assertTrue(fontMap != null);
        assertTrue(fontMap.getFont().isEmpty());
        assertTrue(fontMap.getGlyphBank().endsWith(".glyph_bankc"));
        assertTrue(fontMap.getCharacters().isEmpty());
        assertEquals(Fontc.VECTOR_REFERENCE_SIZE, fontMap.getSize());
        assertTrue(glyphBank != null);
        assertEquals(com.dynamo.font.proto.GlyphBankProto.FontTextureFormat.TYPE_VECTOR,
                glyphBank.getImageFormat());
        assertEquals(1, glyphBank.getGlyphsCount());
        assertTrue(glyphBank.getGlyphData().isEmpty());

        GlyphBank.Glyph glyph = glyphBank.getGlyphs(0);
        assertEquals(0, glyph.getGlyphDataSize());
        assertEquals((int) 'A', glyph.getCharacter());
        assertEquals(11 * 8 * Float.BYTES, glyph.getVectorDataSize());
        ByteBuffer curves = ByteBuffer.wrap(glyphBank.getVectorData().toByteArray())
                    .order(ByteOrder.nativeOrder());
        curves.position((int) glyph.getVectorDataOffset());
        float[] expectedFirstCurve = {
            0.49957448f, 0.83379120f,
            0.41276595f, 0.63015109f,
            0.32595745f, 0.42651099f,
            -3.13543630f, -0.98687697f
        };
        for (float expected : expectedFirstCurve)
            assertEquals(expected, curves.getFloat(), 0.00001f);
    }

    // Implicit and explicit defaults share the same glyph bank instead of duplicating baked data.
    @Test
    public void testGlyphBankHashNormalizesDefaults() {
        FontDesc implicit = FontDesc.newBuilder()
                    .setFont("/Tuffy.ttf")
                    .setMaterial("/test.material")
                    .setSize(16)
                    .build();
        FontDesc explicit = implicit.toBuilder()
                    .setAntialias(1)
                    .setOutlineWidth(0.0f)
                    .setShadowBlur(0)
                    .setAllChars(false)
                    .setCacheWidth(0)
                    .setCacheHeight(0)
                    .setCharacters("")
                    .setExtraCharacters("")
                    .setVectorFontMode(VectorFontMode.VECTOR_FONT_MODE_BITMAP)
                    .build();

        assertEquals(Fontc.FontDescToHash(implicit), Fontc.FontDescToHash(explicit));
    }

    // Render-only vector properties do not create duplicate glyph banks.
    @Test
    public void testGlyphBankHashSharesRenderPropertyVariants() throws Exception {
        FontDesc desc = FontDesc.newBuilder()
                    .setFont("/Tuffy.ttf")
                    .setMaterial("/test-vector.material")
                    .setSize(36)
                    .setCharacters("AB")
                    .setVectorFontMode(VectorFontMode.VECTOR_FONT_MODE_VECTOR)
                    .setRenderMode(FontRenderMode.MODE_MULTI_LAYER)
                    .setOutputFormat(FontTextureFormat.TYPE_DISTANCE_FIELD)
                    .setOutlineWidth(2.0f)
                    .setOutlineAlpha(1.0f)
                    .setShadowBlur(2)
                    .setShadowAlpha(1.0f)
                    .setShadowX(2.0f)
                    .setShadowY(-2.0f)
                    .build();
        FontDesc variant = desc.toBuilder()
            .setMaterial("/other.material")
            .setRuntime(true)
            .setAlpha(0.25f)
            .setOutlineAlpha(0.5f)
            .setShadowAlpha(0.5f)
            .setShadowX(-6.0f)
            .setShadowY(6.0f)
            .addStyles(com.dynamo.render.proto.Font.StyleDesc.newBuilder()
                .setName("notice").setMarkup("<color=red>"))
            .build();

        assertEquals(Fontc.FontDescToHash(desc), Fontc.FontDescToHash(variant));
        byte[] fontBytes = getProject().getResource("/Tuffy.ttf").getContent();
        GlyphBank bank = new Fontc().compileForEditorBuild(new ByteArrayInputStream(fontBytes), desc, null, null);
        GlyphBank variantBank = new Fontc().compileForEditorBuild(new ByteArrayInputStream(fontBytes), variant, null, null);
        assertEquals(bank, variantBank);
    }

    // Render-only bitmap and SDF effect variants reuse their baked glyph data.
    @Test
    public void testGlyphBankHashSharesNonVectorEffectVariants() {
        for (String font : new String[] { "/Tuffy.ttf", "/bmfont.fnt" }) {
            FontDesc desc = FontDesc.newBuilder()
                        .setFont(font)
                        .setMaterial("/test.material")
                        .setSize(16)
                        .setOutlineWidth(2.0f)
                        .setShadowBlur(2)
                        .build();
            FontDesc variant = desc.toBuilder()
                        .setOutlineAlpha(0.5f)
                        .setShadowAlpha(0.5f)
                        .setShadowX(2.0f)
                        .setShadowY(-2.0f)
                        .build();

            assertEquals(Fontc.FontDescToHash(desc), Fontc.FontDescToHash(variant));
        }
    }

    // Single-layer and multi-layer fonts keep separate glyph banks because their baked data differs.
    @Test
    public void testGlyphBankHashRetainsRenderMode() {
        FontDesc singleLayer = FontDesc.newBuilder()
                    .setFont("/Tuffy.ttf")
                    .setMaterial("/test.material")
                    .setSize(16)
                    .build();
        FontDesc multiLayer = singleLayer.toBuilder().setRenderMode(FontRenderMode.MODE_MULTI_LAYER).build();

        assertNotEquals(Fontc.FontDescToHash(singleLayer), Fontc.FontDescToHash(multiLayer));
    }

    // Extra characters affect the bank hash so fonts cannot reuse a bank missing their glyphs.
    @Test
    public void testExtraCharactersHaveSeparateGlyphBanks() throws Exception {
        String source = "font: \"/Tuffy.ttf\"\nmaterial: \"/test.material\"\nsize: 16\n";
        List<Message> ordinary = build("/ordinary.font", source);
        List<Message> extended = build("/extended.font", source + "extra_characters: \"é\"\n");

        assertNotEquals(getFontMap(ordinary).getGlyphBank(), getFontMap(extended).getGlyphBank());
        assertTrue(getGlyphBank(ordinary).getGlyphsList().stream().noneMatch(glyph -> glyph.getCharacter() == 'é'));
        assertTrue(getGlyphBank(extended).getGlyphsList().stream().anyMatch(glyph -> glyph.getCharacter() == 'é'));
    }

    // Vector curves and SDF bitmaps never share a glyph-bank resource path.
    @Test
    public void testVectorAndSdfFontsHaveDifferentGlyphBankHashes() {
        FontDesc sdf = FontDesc.newBuilder()
                    .setFont("/Tuffy.ttf")
                    .setMaterial("/test.material")
                    .setSize(Fontc.VECTOR_REFERENCE_SIZE)
                    .setCharacters("A")
                    .setVectorFontMode(VectorFontMode.VECTOR_FONT_MODE_SDF)
                    .build();
        FontDesc vector = sdf.toBuilder()
                    .setVectorFontMode(VectorFontMode.VECTOR_FONT_MODE_VECTOR)
                    .build();

        assertNotEquals(Fontc.FontDescToHash(sdf), Fontc.FontDescToHash(vector));
    }

    // Vector effect settings that change baked images produce distinct glyph banks.
    @Test
    public void testStaticVectorEffectChangesGlyphBankHash() {
        FontDesc withoutEffectImage = FontDesc.newBuilder()
                    .setFont("/Tuffy.ttf")
                    .setMaterial("/test-vector.material")
                    .setSize(Fontc.VECTOR_REFERENCE_SIZE)
                    .setCharacters("A")
                    .setOutlineWidth(2.0f)
                    .setOutlineAlpha(0.0f)
                    .setVectorFontMode(VectorFontMode.VECTOR_FONT_MODE_VECTOR)
                    .setRuntime(false)
                    .build();
        FontDesc withEffectImage = withoutEffectImage.toBuilder()
                    .setOutlineAlpha(1.0f)
                    .build();

        assertNotEquals(Fontc.FontDescToHash(withoutEffectImage),
                Fontc.FontDescToHash(withEffectImage));
        assertEquals(Fontc.FontDescToHash(withEffectImage),
                Fontc.FontDescToHash(withEffectImage.toBuilder().setOutlineAlpha(0.5f).build()));

        FontDesc withoutShadowImage = withoutEffectImage.toBuilder()
                    .setOutlineWidth(0.0f)
                    .setShadowAlpha(1.0f)
                    .setShadowX(0.0f)
                    .build();
        FontDesc withShadowImage = withoutShadowImage.toBuilder()
                    .setShadowX(1.0f)
                    .build();
        assertNotEquals(Fontc.FontDescToHash(withoutShadowImage),
                Fontc.FontDescToHash(withShadowImage));
        assertEquals(Fontc.FontDescToHash(withShadowImage),
                Fontc.FontDescToHash(withShadowImage.toBuilder().setShadowAlpha(0.5f).build()));

        FontDesc shadowWithOutline = withShadowImage.toBuilder().setOutlineWidth(4.0f).setOutlineAlpha(1.0f).build();
        FontDesc shadowWithoutOutline = shadowWithOutline.toBuilder().setOutlineAlpha(0.0f).build();
        assertNotEquals(Fontc.FontDescToHash(shadowWithOutline), Fontc.FontDescToHash(shadowWithoutOutline));

        FontDesc invisibleShadow = withShadowImage.toBuilder().setShadowAlpha(0.0f).build();
        assertEquals(Fontc.FontDescToHash(withoutShadowImage), Fontc.FontDescToHash(invisibleShadow));
    }

    // Static vector fonts bake outline bitmaps alongside their analytical face curves.
    @Test
    public void testStaticVectorFontBakesOutlineBitmap() throws Exception {
        StringBuilder src = new StringBuilder();
        src.append("font: \"/Tuffy.ttf\"\n");
        src.append("material: \"/test-vector.material\"\n");
        src.append("vector_font_mode: VECTOR_FONT_MODE_VECTOR\n");
        src.append("runtime: false\n");
        src.append("characters: \"A\"\n");
        src.append("size: 32\n");
        src.append("outline_width: 2\n");
        src.append("outline_alpha: 1\n");

        List<Message> buildResults = build("/static-vector-outline.font", src.toString());
        FontMap fontMap = getFontMap(buildResults);
        GlyphBank glyphBank = getGlyphBank(buildResults);

        assertTrue(fontMap != null);
        assertEquals(32, fontMap.getSize());
        assertTrue(fontMap.getVectorBitmapEffects());
        assertTrue(fontMap.getFont().isEmpty());
        assertEquals(3, glyphBank.getGlyphChannels());
        assertTrue(glyphBank.getVectorBitmapEffects());
        assertTrue(glyphBank != null);
        assertEquals(com.dynamo.font.proto.GlyphBankProto.FontTextureFormat.TYPE_VECTOR,
                glyphBank.getImageFormat());
        assertTrue(!glyphBank.getVectorData().isEmpty());
        assertTrue(!glyphBank.getGlyphData().isEmpty());
        assertTrue(glyphBank.getGlyphs(0).getVectorDataSize() > 0);
        assertTrue(glyphBank.getGlyphs(0).getGlyphDataSize() > 0);
    }

    // Static vector fonts bake shadow bitmaps alongside their analytical face curves.
    @Test
    public void testStaticVectorFontBakesShadowBitmap() throws Exception {
        StringBuilder src = new StringBuilder();
        src.append("font: \"/Tuffy.ttf\"\n");
        src.append("material: \"/test-vector.material\"\n");
        src.append("vector_font_mode: VECTOR_FONT_MODE_VECTOR\n");
        src.append("runtime: false\n");
        src.append("characters: \"A\"\n");
        src.append("size: 32\n");
        src.append("outline_width: 4\n");
        src.append("outline_alpha: 1\n");

        src.append("shadow_blur: 16\nshadow_alpha: 1\nshadow_x: 4\n");

        List<Message> buildResults = build("/static-vector-shadow.font", src.toString());
        FontMap fontMap = getFontMap(buildResults);
        GlyphBank glyphBank = getGlyphBank(buildResults);

        assertTrue(fontMap != null);
        assertEquals(32, fontMap.getSize());
        assertTrue(fontMap.getVectorBitmapEffects());
        assertTrue(fontMap.getFont().isEmpty());
        assertEquals(3, glyphBank.getGlyphChannels());
        assertTrue(glyphBank.getVectorBitmapEffects());
        assertTrue(glyphBank != null);
        assertEquals(com.dynamo.font.proto.GlyphBankProto.FontTextureFormat.TYPE_VECTOR,
                glyphBank.getImageFormat());
        assertTrue(!glyphBank.getVectorData().isEmpty());
        assertTrue(!glyphBank.getGlyphData().isEmpty());
        assertTrue(glyphBank.getGlyphs(0).getVectorDataSize() > 0);
        assertTrue(glyphBank.getGlyphs(0).getGlyphDataSize() > 0);
    }

    // Dynamic SDF fonts retain their source font and prewarm configuration for runtime generation.
    @Test
    public void testTTFSdfRuntime() throws Exception {
        StringBuilder src = new StringBuilder();
        src.append("vector_font_mode: VECTOR_FONT_MODE_SDF\n");
        src.append("font: \"/Tuffy.ttf\"\n");
        src.append("material: \"/test.material\"\n");
        src.append("size: 24\n");
        src.append("runtime: true\n");
        src.append("characters: \"Prewarm\"\n");
        src.append("all_chars: true\n");

        FontMap fontMap = getFontMap(build("/test.font", src.toString()));
        assertEquals(FontTextureFormat.TYPE_DISTANCE_FIELD, fontMap.getOutputFormat());
        assertEquals(FontRenderMode.MODE_SINGLE_LAYER, fontMap.getRenderMode());
        assertEquals(24, fontMap.getSize());
        assertEquals("Prewarm", fontMap.getCharacters());
        assertTrue(!fontMap.getAllChars());
        assertEquals("/Tuffy.ttf", fontMap.getFont());
        assertTrue(fontMap.getGlyphBank().isEmpty());
    }

    // Runtime SDF/vector fonts reference their minified TTF/OTF outputs and rebuild legacy references (#13738).
    @Test
    public void testRuntimeFontPathMinification() throws Exception {
        boolean minificationEnabled = ResourceUtil.isMinificationEnabled();
        getProject().setOption("experimental-path-minification", "true");
        try {
            byte[] fontBytes = getFile("/Tuffy.ttf");
            for (String extension : new String[] { "ttf", "otf" }) {
                String fontPath = "/runtime-font." + extension;
                addFile(fontPath, fontBytes);
                for (String mode : new String[] { "SDF", "VECTOR" }) {
                    String material = mode.equals("VECTOR") ? "/test-vector.material" : "/test.material";
                    String source = "font: \"" + fontPath + "\"\n"
                            + "material: \"" + material + "\"\n"
                            + "vector_font_mode: VECTOR_FONT_MODE_" + mode + "\n"
                            + "runtime: true\n";
                    String fontFile = "/runtime-" + extension + "-" + mode + ".font";
                    FontMap fontMap = getFontMap(build(fontFile, source));

                    assertNotNull(fontMap);
                    assertEquals(ResourceUtil.minifyPath(fontPath), fontMap.getFont());
                    assertNotEquals(fontPath, fontMap.getFont());
                    assertTrue(fontMap.getFont().endsWith("." + extension));
                    IResource fontOutput = getProject().getResource(fontMap.getFont()).output();
                    assertTrue(fontOutput.exists());
                    assertArrayEquals(fontBytes, fontOutput.getContent());
                    assertTrue(fontMap.getGlyphBank().isEmpty());

                    // Seed the old output and its signature, which did not include an extra cache key.
                    Task fontTask = getProject().createTask(getProject().getResource(fontFile));
                    Task.TaskBuilder<?> legacyTaskBuilder = Task.newBuilder(fontTask.getBuilder());
                    for (IResource input : fontTask.getInputs()) {
                        legacyTaskBuilder.addInput(input);
                    }
                    IResource fontMapOutput = fontTask.output(0);
                    fontMapOutput.setContent(fontMap.toBuilder().setFont(fontPath).build().toByteArray());
                    getProject().getState().putSignature(fontMapOutput.getAbsPath(), legacyTaskBuilder.build().calculateSignature());
                    getProject().getState().save(getFileSystem().get(getProject().getBuildDirectory() + "/_BobBuildState_"));

                    assertEquals(fontMap.getFont(), getFontMap(build(fontFile, source)).getFont());
                }
            }
        } finally {
            ResourceUtil.enableMinification(minificationEnabled);
        }
    }

    // Invisible vector effects do not allocate unnecessary baked bitmap data.
    @Test
    public void testInvisibleVectorEffectsDoNotBakeSdf() throws Exception {
        String font = "font: \"/Tuffy.ttf\"\nmaterial: \"/test-vector.material\"\n"
                + "vector_font_mode: VECTOR_FONT_MODE_VECTOR\nruntime: false\ncharacters: \"A\"\n"
                + "outline_width: 2\noutline_alpha: 0\nshadow_blur: 3\nshadow_x: 2\nshadow_alpha: 0\n";
        List<Message> results = build("/invisible-effects.font", font);
        FontMap fontMap = getFontMap(results);
        GlyphBank glyphBank = getGlyphBank(results);
        assertEquals(16, fontMap.getSize());
        assertTrue(glyphBank.getGlyphData().isEmpty());
        assertTrue(!glyphBank.getVectorData().isEmpty());
    }

    // Static and dynamic vector effects require the font resource to supply their bitmap size.
    @Test
    public void testVectorEffectsUseAuthoredSizeForStaticAndDynamic() throws Exception {
        for (boolean runtime : new boolean[] {false, true}) {
            for (String effect : new String[] {"outline_width: 2\noutline_alpha: 1\n", "shadow_x: 2\nshadow_alpha: 1\n", "shadow_blur: 3\nshadow_alpha: 1\n"}) {
                String source = "font: \"/Tuffy.ttf\"\nmaterial: \"/test-vector.material\"\n"
                        + "vector_font_mode: VECTOR_FONT_MODE_VECTOR\ncharacters: \"A\"\nruntime: " + runtime + "\n" + effect;
                try {
                    build("/effect.font", source);
                    fail("Vector effects must not infer a generation size from consumers");
                } catch (CompileExceptionError e) {
                    assertTrue(e.getMessage(), e.getMessage().contains("positive Size"));
                }
                FontMap fontMap = getFontMap(build("/effect.font", source + "size: 37\n"));
                assertEquals(37, fontMap.getSize());
                assertEquals(runtime, fontMap.getGlyphBank().isEmpty());
            }
        }
    }

    // An explicit static setting overrides the legacy project-wide runtime-generation option.
    @Test
    public void testExplicitStaticSdfOverridesLegacyRuntimeGeneration() throws Exception {
        getProject().setOption("font-runtime-generation", "true");

        StringBuilder src = new StringBuilder();
        src.append("vector_font_mode: VECTOR_FONT_MODE_SDF\n");
        src.append("font: \"/Tuffy.ttf\"\n");
        src.append("material: \"/test.material\"\n");
        src.append("size: 16\n");
        src.append("runtime: false\n");
        src.append("characters: \"A\"\n");

        FontMap fontMap = getFontMap(build("/static-sdf.font", src.toString()));
        assertTrue(fontMap.getFont().isEmpty());
        assertTrue(!fontMap.getGlyphBank().isEmpty());
        assertTrue(fontMap.getCharacters().isEmpty());
    }

    // Omitted properties must compile like explicit defaults, even with the legacy global flag enabled.
    @Test
    public void testOmittedFontPropertiesUseDefaults() throws Exception {
        getProject().setOption("font-runtime-generation", "true");
        for (String mode : new String[] {"", "vector_font_mode: VECTOR_FONT_MODE_VECTOR\n"}) {
            String material = mode.isEmpty() ? "/test.material" : "/test-vector.material";
            String source = "font: \"/Tuffy.ttf\"\nmaterial: \"" + material + "\"\ncharacters: \"A\"\n" + mode;
            String size = mode.isEmpty() ? "size: 16\n" : "";
            FontMap omitted = getFontMap(build("/default.font", source + size));
            FontMap explicit = getFontMap(build("/default.font", source + size + "runtime: false\n"
                    + (mode.isEmpty() ? "vector_font_mode: VECTOR_FONT_MODE_BITMAP\n" : "size: 0\n")));
            assertEquals(omitted, explicit);
            assertTrue(omitted.getFont().isEmpty());
            assertTrue(!omitted.getGlyphBank().isEmpty());
        }
    }

    // Font type, rendering mode, and generation settings resolve consistently across their combinations.
    @Test
    public void testEffectiveFontSettingsMatrix() {
        String[] extensions = {"ttf", "otf", "fnt"};
        VectorFontMode[] modes = {VectorFontMode.VECTOR_FONT_MODE_SDF, VectorFontMode.VECTOR_FONT_MODE_VECTOR, VectorFontMode.VECTOR_FONT_MODE_BITMAP};
        Boolean[] runtimeOptions = {null, false, true};
        boolean[] booleans = {false, true};

        for (String extension : extensions) {
            for (VectorFontMode mode : modes) {
                for (Boolean runtime : runtimeOptions) {
                    for (boolean allChars : booleans) {
                        FontDesc.Builder builder = FontDesc.newBuilder()
                                    .setFont("/source." + extension)
                                    .setMaterial("/test.material")
                                    .setSize(24)
                                    .setCharacters("A")
                                    .setAllChars(allChars)
                                    .setVectorFontMode(mode);
                        if (runtime != null)
                            builder.setRuntime(runtime);

                        FontDesc effective = FontBuilder.getEffectiveFontDesc(builder.build());
                        String context = extension + ", " + mode + ", runtime=" + runtime
                                + ", allChars=" + allChars;
                        boolean bitmap = extension.equals("fnt") || mode == VectorFontMode.VECTOR_FONT_MODE_BITMAP;
                        boolean vector = !bitmap && mode == VectorFontMode.VECTOR_FONT_MODE_VECTOR;
                        boolean dynamic = !bitmap && Boolean.TRUE.equals(runtime);

                        assertEquals(context, dynamic, effective.getRuntime());
                        assertEquals(context, !dynamic && allChars, effective.getAllChars());
                        assertEquals(context, bitmap ? FontTextureFormat.TYPE_BITMAP : FontTextureFormat.TYPE_DISTANCE_FIELD,
                                effective.getOutputFormat());
                        assertEquals(context, vector ? FontRenderMode.MODE_MULTI_LAYER : FontRenderMode.MODE_SINGLE_LAYER,
                                effective.getRenderMode());
                        assertEquals(context, vector, effective.getVectorFontMode() == VectorFontMode.VECTOR_FONT_MODE_VECTOR);
                        assertEquals(context, vector ? Fontc.VECTOR_REFERENCE_SIZE : 24, effective.getSize());
                    }
                }
            }
        }
    }

    // Legacy bitmap fonts retain their rendering settings when built from TTF or OTF resources.
    @Test
    public void testLegacyBitmapSettingsArePreserved() throws Exception {
        addFile("/Test.otf", getFile("/Tuffy.ttf"));
        for (String extension : new String[] { "ttf", "otf" }) {
            String path = extension.equals("ttf") ? "/Tuffy.ttf" : "/Test.otf";
            String source = "font: \"" + path + "\"\nmaterial: \"/builtins/fonts/font.material\"\n"
                    + "size: 16\ncharacters: \"A\"\nantialias: 0\nruntime: true\n";
            FontMap font = getFontMap(build("/legacy.font", source));
            assertEquals(FontTextureFormat.TYPE_BITMAP, font.getOutputFormat());
            assertEquals(ResourceUtil.minifyPath("/builtins/fonts/font.materialc"), font.getMaterial());
            assertEquals(0, font.getAntialias());
            assertTrue(font.getFont().isEmpty());
            assertTrue(!font.getGlyphBank().isEmpty());
            String label = "size { x: 100 y: 32 }\nfont: \"/legacy.font\"\n"
                    + "material: \"/builtins/fonts/label.material\"\ntext: \"A\"\n";
            boolean foundLabel = false;
            for (Message message : build("/legacy.label", label)) {
                if (message instanceof com.dynamo.gamesys.proto.Label.LabelDesc) {
                    foundLabel = true;
                    assertEquals(ResourceUtil.minifyPath("/builtins/fonts/label.materialc"),
                            ((com.dynamo.gamesys.proto.Label.LabelDesc) message).getMaterial());
                }
            }
            assertTrue("The build must produce the compiled Label", foundLabel);
        }
        FontDesc custom = FontDesc.newBuilder().setFont("/Tuffy.ttf").setMaterial("/custom.material").setSize(16).build();
        assertEquals("/custom.material", FontBuilder.getEffectiveFontDesc(custom).getMaterial());
        FontDesc bitmap = custom.toBuilder().setFont("/custom.fnt").setMaterial("/builtins/fonts/font.material").build();
        assertEquals("/builtins/fonts/font.material", FontBuilder.getEffectiveFontDesc(bitmap).getMaterial());
    }

    // Dynamic vector fonts retain the shadow settings needed for runtime bitmap generation.
    @Test
    public void testDynamicVectorShadowBitmap() throws Exception {
        StringBuilder src = new StringBuilder();
        src.append("font: \"/Tuffy.ttf\"\n");
        src.append("material: \"/test-vector.material\"\n");
        src.append("size: 16\n");
        src.append("shadow_blur: 1\n");
        src.append("shadow_alpha: 1\n");
        src.append("vector_font_mode: VECTOR_FONT_MODE_VECTOR\n");
        src.append("runtime: true\n");

        FontMap fontMap = getFontMap(build("/test.font", src.toString()));

        assertTrue(fontMap.getVectorBitmapEffects());
    }

    // Vector faces and outlines use the same material instead of selecting an SDF-only material.
    @Test
    public void testTTFOutlineUsesSharedVectorMaterial() throws Exception {
        StringBuilder src = new StringBuilder();
        src.append("font: \"/Tuffy.ttf\"\n");
        src.append("material: \"/test-vector.material\"\n");
        src.append("size: 16\n");
        src.append("outline_width: 2\n");
        src.append("outline_alpha: 1\n");
        src.append("shadow_blur: 0\n");
        src.append("vector_font_mode: VECTOR_FONT_MODE_VECTOR\n");
        src.append("runtime: true\n");

        FontMap fontMap = getFontMap(build("/test.font", src.toString()));

        assertTrue(fontMap.getVectorBitmapEffects());
    }

    // Label vector fonts retain their vector material when an outline is enabled.
    @Test
    public void testTTFLabelOutlineUsesSharedVectorMaterial() throws Exception {
        StringBuilder src = new StringBuilder();
        src.append("font: \"/Tuffy.ttf\"\n");
        src.append("material: \"/builtins/fonts/label-vector.material\"\n");
        src.append("size: 16\n");
        src.append("outline_width: 2\n");
        src.append("outline_alpha: 1\n");
        src.append("vector_font_mode: VECTOR_FONT_MODE_VECTOR\n");
        src.append("runtime: true\n");

        FontMap fontMap = getFontMap(build("/test.font", src.toString()));

        assertTrue(fontMap.getVectorBitmapEffects());
    }

    @Test
    public void testLegacyGlyphBankWireFormat() throws Exception {
        // Produced by the former com.dynamo.render.proto.Font.GlyphBank schema.
        byte[] bitmapGlyphBank = new byte[] { 0x50, 0x00 };
        byte[] distanceFieldGlyphBank = new byte[] { 0x50, 0x01 };

        assertEquals(com.dynamo.font.proto.GlyphBankProto.FontTextureFormat.TYPE_BITMAP,
                GlyphBank.parseFrom(bitmapGlyphBank).getImageFormat());
        assertEquals(com.dynamo.font.proto.GlyphBankProto.FontTextureFormat.TYPE_DISTANCE_FIELD,
                GlyphBank.parseFrom(distanceFieldGlyphBank).getImageFormat());
        byte[] unsignedCacheAscent = new byte[] { (byte) 0x90, 0x01, 0x66 };
        assertEquals(102, GlyphBank.parseFrom(unsignedCacheAscent).getCacheCellMaxAscent());
    }

    // Building all characters must preserve the complete glyph bank regardless of runner speed.
    @Test
    public void testTTFAllCharsBuild() throws Exception {
        String src = "font: \"/Tuffy.ttf\"\n"
                + "material: \"/test.material\"\n"
                + "size: 16\n"
                + "output_format: TYPE_DISTANCE_FIELD\n"
                + "all_chars: true\n";

        List<Message> buildResults = build("/all-chars.font", src);
        FontMap fontMap = getFontMap(buildResults);
        GlyphBank glyphBank = null;
        for (Message message : buildResults) {
            if (message instanceof GlyphBank) {
                glyphBank = (GlyphBank) message;
                break;
            }
        }

        assertNotNull(fontMap);
        assertTrue(fontMap.getAllChars());
        assertTrue(fontMap.getGlyphBank().endsWith(".glyph_bankc"));
        assertTrue(fontMap.getCharacters().isEmpty());
        assertNotNull(glyphBank);
        assertEquals(1499, glyphBank.getGlyphsCount());
    }

    @Test
    public void testRuntimeGeneratedOTF() throws Exception {
        getProject().setOption("font-runtime-generation", "true");
        addFile("/Test.otf", getFile("/Tuffy.ttf"));

        String src = "font: \"/Test.otf\"\n"
                + "material: \"/test.material\"\n"
                + "size: 16\n"
                + "output_format: TYPE_DISTANCE_FIELD\n"
                + "runtime: true\n";

        addFile("/test.font", src);
        getProject().setInputs(Collections.singletonList("/test.font"));
        List<TaskResult> results = getProject().build(Progress.discarding(), "build");
        assertTrue(results.stream().allMatch(TaskResult::isOk));

        FontMap fontMap = null;
        for (TaskResult result : results) {
            for (IResource output : result.getTask().getOutputs()) {
                if (output.getPath().endsWith(".fontc")) {
                    fontMap = FontMap.parseFrom(output.getContent());
                }
            }
        }
        assertNotNull(fontMap);
        assertEquals("/Test.otf", fontMap.getFont());
        assertTrue(fontMap.getGlyphBank().isEmpty());
    }

    // OTF resources use the same vector-font build path as TTF resources.
    @Test
    public void testVectorOTF() throws Exception {
        addFile("/Test.otf", getFile("/Tuffy.ttf"));

        StringBuilder src = new StringBuilder();
        src.append("font: \"/Test.otf\"\n");
        src.append("material: \"/test-vector.material\"\n");
        src.append("size: 48\n");
        src.append("vector_font_mode: VECTOR_FONT_MODE_VECTOR\n");
        src.append("runtime: true\n");

        FontMap fontMap = getFontMap(build("/test.font", src.toString()));
        assertEquals("/Test.otf", fontMap.getFont());
        assertTrue(fontMap.getGlyphBank().isEmpty());
        assertEquals(Fontc.VECTOR_REFERENCE_SIZE, fontMap.getSize());
    }

    @Test
    public void testFNT() throws Exception {

        StringBuilder src = new StringBuilder();
        src.append("font: \"/bmfont.fnt\"\n");
        src.append("material: \"/test.material\"\n");
        src.append("size: 16\n");
        src.append("output_format: TYPE_DISTANCE_FIELD\n");
        src.append("render_mode: MODE_MULTI_LAYER\n");
        src.append("characters: \"ABC\"\n");
        src.append("shadow_blur: 3\n");
        List<Message> buildResults = build("/test.font", src.toString());
        FontMap fontMap = getFontMap(buildResults);
        GlyphBank glyphBank = getGlyphBank(buildResults);

        assertEquals(fontMap.getMaterial(), ResourceUtil.minifyPath("/test.materialc"));
        assertEquals(FontTextureFormat.TYPE_BITMAP, fontMap.getOutputFormat());
        assertEquals(FontRenderMode.MODE_SINGLE_LAYER, fontMap.getRenderMode());
        assertEquals(32, fontMap.getSize());
        assertTrue(fontMap.getCharacters().isEmpty());
        assertTrue(fontMap.getFont().isEmpty());
        assertTrue(!fontMap.getGlyphBank().isEmpty());
        assertEquals(3, glyphBank.getGlyphsCount());
    }

    // BMFont's "Match char height" option exports a negative size for the baked glyphs.
    @Test
    public void testFNTWithNegativeSize() throws Exception {
        String fnt = new String(getFile("/bmfont.fnt"), StandardCharsets.UTF_8);
        addFile("/em-height.fnt", fnt.replace("size=32", "size=-41"));
        FontMap fontMap = getFontMap(build("/test.font", "font: \"/em-height.fnt\"\nmaterial: \"/test.material\"\n"));
        assertEquals(41, fontMap.getSize());
    }

    // Re-exporting the .fnt or its atlas must update the existing glyph bank on an incremental build.
    @Test
    public void testFNTRebuildsGlyphBankWhenSourceOrAtlasChanges() throws Exception {
        String fnt = new String(getFile("/bmfont.fnt"), StandardCharsets.UTF_8);
        addFile("/fonts/bmfont.fnt", fnt);
        addFile("/fonts/bmfont.png", getFile("/bmfont.png"));
        String font = "font: \"/fonts/bmfont.fnt\"\nmaterial: \"/test.material\"\ncharacters: \"!\"\n";
        FontMap fontMap = getFontMap(build("/test.font", font));
        IResource output = getProject().getResource(fontMap.getGlyphBank()).output();
        assertEquals(25.0f, GlyphBank.parseFrom(output.getContent()).getGlyphs(0).getAdvance(), 0.0f);

        addFile("/fonts/bmfont.fnt", fnt.replace("size=32", "size=-32").replace("xadvance=25 ", "xadvance=26 "));
        build("/test.font", font);
        GlyphBank reexported = GlyphBank.parseFrom(output.getContent());
        assertEquals(26.0f, reexported.getGlyphs(0).getAdvance(), 0.0f);

        addImage("/fonts/bmfont.png", 512, 1024);
        build("/test.font", font);
        assertNotEquals(reexported.getGlyphData(), GlyphBank.parseFrom(output.getContent()).getGlyphData());
    }

    // BMFont resources ignore stale vector and dynamic settings after switching font type.
    @Test
    public void testFNTIgnoresStaleVectorAndDynamicSettings() throws Exception {
        StringBuilder src = new StringBuilder();
        src.append("font: \"/bmfont.fnt\"\n");
        src.append("material: \"/test.material\"\n");
        src.append("vector_font_mode: VECTOR_FONT_MODE_VECTOR\n");
        src.append("runtime: true\n");

        List<Message> buildResults = build("/stale-bmfont.font", src.toString());
        FontMap fontMap = getFontMap(buildResults);
        GlyphBank glyphBank = getGlyphBank(buildResults);

        assertEquals(FontTextureFormat.TYPE_BITMAP, fontMap.getOutputFormat());
        assertTrue(fontMap.getFont().isEmpty());
        assertTrue(!fontMap.getGlyphBank().isEmpty());
        assertEquals(com.dynamo.font.proto.GlyphBankProto.FontTextureFormat.TYPE_BITMAP,
                glyphBank.getImageFormat());
    }

    // BMFont all-chars builds include glyphs beyond the explicitly authored characters.
    @Test
    public void testFNTAllChars() throws Exception {
        StringBuilder src = new StringBuilder();
        src.append("font: \"/bmfont.fnt\"\n");
        src.append("material: \"/test.material\"\n");
        src.append("characters: \"A\"\n");
        src.append("all_chars: true\n");

        GlyphBank glyphBank = getGlyphBank(build("/test.font", src.toString()));
        assertTrue(glyphBank.getGlyphsCount() > 1);
    }

    @Test
    public void testFNTWithNegativeCacheAscent() throws Exception {
        addFile("/negative.fnt", "info face=\"Negative\" size=10 bold=0 italic=0 charset=\"\" unicode=1 stretchH=100 smooth=1 aa=1 padding=0,0,0,0 spacing=1,1\n"
                + "common lineHeight=10 base=10 scaleW=16 scaleH=16 pages=1 packed=0\n"
                + "page id=0 file=\"bmfont.png\"\n"
                + "chars count=1\n"
                + "char id=95 x=1 y=1 width=2 height=3 xoffset=0 yoffset=13 xadvance=3 page=0 chnl=15\n");
        List<Message> results = build("/negative.font", "font: \"/negative.fnt\"\nmaterial: \"/test.material\"\nsize: 10\n");
        GlyphBank glyphBank = null;
        for (Message message : results) {
            if (message instanceof GlyphBank)
                glyphBank = (GlyphBank) message;
        }
        assertNotNull(glyphBank);
        assertEquals(-3, glyphBank.getCacheCellMaxAscent());
        assertEquals(-3, GlyphBank.parseFrom(glyphBank.toByteArray()).getCacheCellMaxAscent());
        assertEquals(5, glyphBank.getCacheCellHeight());
        assertEquals(-3.0f, glyphBank.getMaxAscent(), 0.0f);
        assertEquals(6.0f, glyphBank.getMaxDescent(), 0.0f);
        GlyphBank serializedGlyphBank = GlyphBank.parseFrom(glyphBank.toByteArray());
        assertEquals(3.0f, serializedGlyphBank.getMaxAscent() + serializedGlyphBank.getMaxDescent(), 0.0f);
    }

    @Test
    public void testFNTWithGlyphsAboveBaseline() throws Exception {
        addFile("/above.fnt", "info face=\"Above\" size=10 bold=0 italic=0 charset=\"\" unicode=1 stretchH=100 smooth=1 aa=1 padding=0,0,0,0 spacing=1,1\n"
                + "common lineHeight=10 base=10 scaleW=16 scaleH=16 pages=1 packed=0\n"
                + "page id=0 file=\"bmfont.png\"\n"
                + "chars count=1\n"
                + "char id=65 x=1 y=1 width=2 height=2 xoffset=0 yoffset=1 xadvance=3 page=0 chnl=15\n");
        List<Message> results = build("/above.font", "font: \"/above.fnt\"\nmaterial: \"/test.material\"\nsize: 10\n");
        GlyphBank glyphBank = null;
        for (Message message : results) {
            if (message instanceof GlyphBank)
                glyphBank = GlyphBank.parseFrom(message.toByteArray());
        }
        assertNotNull(glyphBank);
        assertEquals(9.0f, glyphBank.getMaxAscent(), 0.0f);
        assertEquals(0.0f, glyphBank.getMaxDescent(), 0.0f);
        assertEquals(-7, glyphBank.getGlyphs(0).getDescent());
        assertEquals(4, glyphBank.getCacheCellHeight());

        FontDesc desc = FontDesc.newBuilder().setFont("/above.fnt").setMaterial("/test.material").setSize(10).build();
        try (ByteArrayInputStream input = new ByteArrayInputStream(getProject().getResource("/above.fnt").getContent());
        ByteArrayInputStream bitmap = new ByteArrayInputStream(getProject().getResource("/bmfont.png").getContent())) {
            GlyphBank previewBank = new Fontc().compileForEditor(input, desc, "bmfont.png", bitmap).glyphBank;
            GlyphBank.Glyph glyph = previewBank.getGlyphs(0);
            FontRenderer.GlyphBankGlyph[] glyphs = {
                new FontRenderer.GlyphBankGlyph(glyph.getCharacter(), glyph.getWidth(), glyph.getAdvance(), glyph.getLeftBearing(),
                        glyph.getAscent(), glyph.getDescent(), (int) glyph.getGlyphDataOffset(), (int) glyph.getGlyphDataSize())
            };
            FontRenderer.GlyphBank nativeBank = new FontRenderer.GlyphBank(glyphs, previewBank.getGlyphData().toByteArray(),
                    (int) previewBank.getGlyphPadding(), previewBank.getGlyphChannels(), previewBank.getMaxAscent(), previewBank.getMaxDescent());
            FontRenderer.Params params = new FontRenderer.Params();
            params.size = 10.0f;
            params.cacheWidth = 16;
            params.cacheHeight = 16;
            try (FontRenderer renderer = new FontRenderer("above.fnt", nativeBank, params)) {
                assertEquals(9.0f, renderer.measure("A", false, 0.0f, 1.0f, 0.0f).height, 0.001f);
                FontRenderer.Properties properties = new FontRenderer.Properties();
                properties.height = 16.0f;
                properties.leading = 1.0f;
                properties.faceColor = new float[] {1.0f, 1.0f, 1.0f, 1.0f};
                properties.outlineColor = properties.faceColor;
                properties.shadowColor = properties.faceColor;
                properties.sdfScale = 1.0f;
                renderer.setProperties(properties);
                renderer.setText("A");
                renderer.beginBatch();
                assertNotNull(renderer.generateTexture(0).pixels);
            }
        }
    }

    @Test
    public void testInvalidFNTReportsCompileException() throws Exception {
        addFile("/invalid.fnt", "invalid");

        String src = "font: \"/invalid.fnt\"\n"
                + "material: \"/test.material\"\n"
                + "size: 16\n";
        addFile("/invalid.font", src);

        try {
            Task task = getProject().createTask(getProject().getResource("/invalid.font"), GlyphBankBuilder.class);
            task.getBuilder().build(task);
            fail("Expected malformed BMFont data to produce a CompileExceptionError");
        } catch (CompileExceptionError e) {
            assertEquals("invalid.fnt", e.getResource().getPath());
            assertTrue(!e.getMessage().isEmpty());
        }
    }

    // A missing atlas page must report a compile error on the .fnt that should declare it.
    @Test
    public void testFNTWithoutPageReportsSource() throws Exception {
        addFile("/missing-page.fnt", "info size=32 padding=0,0,0,0 spacing=1,1\ncommon pages=1\n");
        try {
            build("/test.font", "font: \"/missing-page.fnt\"\nmaterial: \"/test.material\"\n");
            fail("Expected a compile error for the missing BMFont page");
        } catch (CompileExceptionError e) {
            assertEquals(getProject().getResource("/missing-page.fnt"), e.getResource());
            assertEquals("BMFont is missing an atlas page entry", e.getMessage());
        }
    }

    @Test
    public void testFNTSubDir() throws Exception {
        byte[] toff_file = getFile("/bmfont.png");
        assertNotNull(toff_file);
        addFile("/subdir/bmfont.png", toff_file);

        String src = "font: \"/bmfont.fnt\"\n"
                + "material: \"/test.material\"\n"
                + "size: 16\n";
        FontMap fontMap = getFontMap(build("/subdir/test.font", src));

        assertEquals(fontMap.getMaterial(), ResourceUtil.minifyPath("/test.materialc"));
    }

    // Static fonts can share a generated glyph bank when path minification is enabled (#13739).
    @Test
    public void testSharedGlyphBankPathMinification() throws Exception {
        boolean minificationEnabled = ResourceUtil.isMinificationEnabled();
        getProject().setOption("experimental-path-minification", "true");
        try {
            String source = "font: \"/Tuffy.ttf\"\nsize: 16\ncharacters: \"A\"\n";
            addFile("/shared-a.font", source + "material: \"/test.material\"\n");
            addFile("/shared-b.font", source + "material: \"/test2.material\"\n");
            getProject().setInputs(List.of("/shared-a.font", "/shared-b.font"));

            List<TaskResult> results = getProject().build(Progress.discarding(), "build");
            for (TaskResult result : results) {
                assertTrue(result.toString(), result.isOk());
            }

            FontMap first = FontMap.parseFrom(getProject().getResource("/shared-a.font").changeExt(".fontc").getContent());
            FontMap second = FontMap.parseFrom(getProject().getResource("/shared-b.font").changeExt(".fontc").getContent());
            assertEquals(first.getGlyphBank(), second.getGlyphBank());
            assertTrue(first.getGlyphBank().endsWith(".glyph_bankc"));
            assertTrue(!first.getGlyphBank().contains("_generated_"));
            assertNotEquals(first.getMaterial(), second.getMaterial());

            IResource output = getProject().getResource(first.getGlyphBank()).output();
            GlyphBank glyphBank = GlyphBank.parseFrom(output.getContent());
            assertTrue(glyphBank.getGlyphsList().stream().anyMatch(glyph -> glyph.getCharacter() == 'A'));
        } finally {
            ResourceUtil.enableMinification(minificationEnabled);
        }
    }

    @Test
    public void testFNTGlpyBankPath() throws Exception {

        String srcOne = "font: \"/bmfont.fnt\"\n"
                + "material: \"/test.material\"\n"
                + "size: 16\n";

        String srcTwo = "font: \"/bmfont.fnt\"\n"
                + "material: \"/test2.material\"\n"
                + "size: 16\n";

        String srcThree = "font: \"/bmfont.fnt\"\n"
                + "material: \"/test2.material\"\n"
                + "size: 16\n"
                + "shadow_x: 1337.0\n";

        FontMap fontMapOne = getFontMap(build("/test1.font", srcOne));
        FontMap fontMapTwo = getFontMap(build("/test2.font", srcTwo));
        FontMap fontMapThree = getFontMap(build("/test3.font", srcThree));

        assertEquals(fontMapOne.getGlyphBank(), fontMapTwo.getGlyphBank());
        assertEquals(fontMapOne.getGlyphBank(), fontMapThree.getGlyphBank());

        assertNotEquals(fontMapOne.getMaterial(), fontMapTwo.getMaterial());
        assertNotEquals(fontMapOne.getShadowX(), fontMapThree.getShadowX());
    }
}
