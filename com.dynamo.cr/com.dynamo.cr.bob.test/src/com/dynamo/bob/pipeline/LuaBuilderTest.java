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

import com.dynamo.bob.Bob;
import com.dynamo.bob.ClassLoaderScanner;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Project;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.ResourceUtil;
import com.dynamo.bob.test.util.PropertiesTestUtil;
import com.dynamo.bob.util.MurmurHash;
import com.dynamo.lua.proto.Lua.LuaModule;
import com.dynamo.properties.proto.PropertiesProto.PropertyDeclarationEntry;
import com.dynamo.properties.proto.PropertiesProto.PropertyDeclarations;
import com.dynamo.script.proto.Lua.LuaSource;
import org.junit.Test;

import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.Set;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class LuaBuilderTest extends AbstractProtoBuilderTest {

    private void configureLuaBuilders() throws Exception {
        getProject().configurePreBuildProjectOptions();
        getProject().scan(new ClassLoaderScanner(), "com.dynamo.bob.pipeline");
    }

    private Task buildLuaTask(String path, String source) throws Exception {
        Bob.ensureBobInitialized();
        configureLuaBuilders();
        addFile(path, source);
        Task task = getProject().createTask(getProject().getResource(path));
        task.getBuilder().build(task);
        return task;
    }

    private static void assertSubElementsV3(PropertyDeclarationEntry entry) {
        assertEquals(MurmurHash.hash64(entry.getKey() + ".x"), entry.getElementIds(0));
        assertEquals(MurmurHash.hash64(entry.getKey() + ".y"), entry.getElementIds(1));
        assertEquals(MurmurHash.hash64(entry.getKey() + ".z"), entry.getElementIds(2));
    }

    private static void assertSubElementsV4(PropertyDeclarationEntry entry) {
        assertEquals(MurmurHash.hash64(entry.getKey() + ".x"), entry.getElementIds(0));
        assertEquals(MurmurHash.hash64(entry.getKey() + ".y"), entry.getElementIds(1));
        assertEquals(MurmurHash.hash64(entry.getKey() + ".z"), entry.getElementIds(2));
        assertEquals(MurmurHash.hash64(entry.getKey() + ".w"), entry.getElementIds(3));
    }

    @Test
    public void testProps() throws Exception {
        addFile("/vp.vp", ShaderProgramBuilderTest.vp);
        addFile("/fp.fp", ShaderProgramBuilderTest.fp);
        addFile("/material.material", "name: \"material\"\nvertex_program: \"/vp.vp\"\nfragment_program: \"/fp.fp\"");
        String src = "\n" +
                "go.property(\"number\", 1)\n" +
                "go.property(\"hash\", hash(\"hash\"))\n" +
                "go.property(\"url\", msg.url())\n" +
                "go.property(\"vec3\", vmath.vector3(1, 2, 3))\n" +
                "go.property(\"vec3empt\", vmath.vector3())\n" +
                "go.property(\"vec3negative\", vmath.vector3(-1))\n" +
                "go.property(\"vec4\", vmath.vector4(4, 5, 6, 7))\n" +
                "go.property(\"quat\", vmath.quat(8, 9, 10, 11))\n" +
                "go.property(\"bool\", true)\n" +
                "go.property(\"text\", \"hello\")\n" +
                "go.property(\"long_text\", [[\nhello\nworld]])\n" +
                "go.property(\"material\", resource.material(\"/material.material\"))\n" +
                "\n" +
                "    go.property(  \"space_number\"  ,  1   )\n" +
                "go.property(\"semi_colon\", 1);\n";
        LuaModule luaModule = getMessage(build("/test.script", src), LuaModule.class);
        PropertyDeclarations properties = luaModule.getProperties();
        assertEquals(3, properties.getNumberEntriesCount());
        PropertiesTestUtil.assertNumber(properties, 1, 0);
        PropertiesTestUtil.assertNumber(properties, 1, 1);
        PropertiesTestUtil.assertNumber(properties, 1, 2);
        PropertiesTestUtil.assertHash(properties, MurmurHash.hash64("hash"), 0);
        PropertiesTestUtil.assertHash(properties, MurmurHash.hash64(ResourceUtil.minifyPath("/material.materialc")), 1);
        PropertiesTestUtil.assertURL(properties, "", 0);
        PropertiesTestUtil.assertVector3(properties, 1, 2, 3, 0);
        PropertiesTestUtil.assertVector3(properties, 0, 0, 0, 1);
        PropertiesTestUtil.assertVector3(properties, -1, -1, -1, 2);
        PropertiesTestUtil.assertVector4(properties, 4, 5, 6, 7, 0);
        PropertiesTestUtil.assertQuat(properties, 8, 9, 10, 11, 0);
        PropertiesTestUtil.assertBoolean(properties, true, 0);
        PropertiesTestUtil.assertText(properties, "hello", 0);
        PropertiesTestUtil.assertText(properties, "hello\nworld", 1);
        assertEquals(ResourceUtil.minifyPath("/material.materialc"), luaModule.getPropertyResources(0));

        // Verify that .x, .y, .z and .w exists as sub element ids for Vec3, Vec4 and Quat.
        assertSubElementsV3(properties.getVector3Entries(0));
        assertSubElementsV4(properties.getVector4Entries(0));
        assertSubElementsV4(properties.getQuatEntries(0));
    }

    // Verifies directory-valued script hashes stay hashes and are not included as resources (#11091).
    @Test
    public void testHashPropertyMatchingDirectory() throws Exception {
        getFileSystem().addDirectory("/operator/operator");
        String src = "go.property(\"hash\", hash(\"/operator/operator\"))";

        LuaModule luaModule = getMessage(build("/test.script", src), LuaModule.class);
        PropertiesTestUtil.assertHash(luaModule.getProperties(), MurmurHash.hash64("/operator/operator"), 0);
        assertEquals(0, luaModule.getPropertyResourcesCount());
    }

    // DEF-7341 - using resource.xxx(path) for resources that doesn't exist should raise an error
    @Test
    public void testPropResourceNotFound() throws Exception {
        StringBuilder src = new StringBuilder();
        src.append("\n");
        src.append("go.property(\"material\", resource.material(\"/invalid.material\"))\n");

        try {
            @SuppressWarnings("unused")
            LuaModule luaModule = (LuaModule) build("/test.script", src.toString()).get(0);
            fail();
        } catch (CompileExceptionError e) { }
    }

    @Test
    public void testPropString() throws Exception {
        String src = "\n" +
                "go.property(\"string\", \"\")\n";

        LuaModule luaModule = getMessage(build("/test.script", src), LuaModule.class);
        PropertiesTestUtil.assertText(luaModule.getProperties(), "", 0);
    }

    @Test
    public void testGoPropertyOnlyAllowedInScriptFiles() throws Exception {
        String source = "go.property(\"number\", 1)";
        String resourceSource = "go.property(\"material\", resource.material(\"/missing.material\"))";
        String invalidArgsSource = "go.property()";
        String invalidValueSource = "go.property(\"value\", \"string\")";
        String invalidLocationSource = "function init() go.property(\"number\", 1) end";

        LuaModule luaModule = getMessage(build("/test.script", source), LuaModule.class);
        assertEquals(1, luaModule.getProperties().getNumberEntriesCount());

        for (String path : new String[]{"/test.lua", "/test.gui_script", "/test.render_script"}) {
            for (String invalidSource : new String[]{source, resourceSource, invalidArgsSource, invalidValueSource, invalidLocationSource}) {
                try {
                    build(path, invalidSource);
                    fail("Expected go.property rejection for " + path);
                } catch (CompileExceptionError e) {
                    assertEquals("go.property cannot be used in this file type", e.getMessage());
                    assertEquals(1, e.getLineNumber());
                }
            }
        }
    }

    @Test
    public void testUseUncompressedLuaSource() throws Exception {
        Project p = getProject();
        p.setOption("use-uncompressed-lua-source", "true");

        final String path = "/test.script";
        final String scriptSource = "function foo() print('foo') end";
        LuaModule luaModule = (LuaModule)build(path, scriptSource).get(0);
        LuaSource luaSource = luaModule.getSource();
        assertNotNull(luaSource.getScript());
        assertTrue(luaSource.getScript().size() > 0);
        assertEquals(0, luaSource.getBytecode().size());
        assertEquals(0, luaSource.getBytecode64().size());
        assertEquals(0, luaSource.getDelta().size());
        assertTrue(p.getOutputFlags("build" + path + "c").contains(Task.OutputFlags.UNCOMPRESSED));
    }

    // Opt-in web runtimes load non-GC64 LuaJIT bytecode for every Lua resource type.
    @Test
    public void testLuaJITBytecode32ForHTML5() throws Exception {
        ParseUtil.addParser("luac", LuaModule::parseFrom);
        ParseUtil.addParser("gui_scriptc", LuaModule::parseFrom);
        Project p = getProject();
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            p.setOption("architectures", platform);
            addFile("/luajit.appmanifest", "platforms:\n  web:\n    context:\n      optLevel: 2\n  " + platform + ":\n    context:\n      optLevel: 3\n"
                    + "      excludeLibs: [lua]\n      libs: [luajit-5.1]\n");
            for (String extension : new String[]{".lua", ".script", ".gui_script", ".render_script"}) {
                String path = "/test_" + platform + extension;
                Task task = buildLuaTask(path, "function foo() print('foo') end");
                LuaSource luaSource = LuaModule.parseFrom(task.output(0).getContent()).getSource();
                assertEquals(0, luaSource.getScript().size());
                assertTrue(luaSource.getBytecode().size() > 5);
                assertEquals(0x1b, luaSource.getBytecode().byteAt(0));
                assertEquals('L', luaSource.getBytecode().byteAt(1));
                assertEquals('J', luaSource.getBytecode().byteAt(2));
                assertEquals(2, luaSource.getBytecode().byteAt(3));
                assertEquals(0, luaSource.getBytecode().byteAt(4) & 0x08); // BCDUMP_F_FR2: GC64.
                assertEquals(0, luaSource.getBytecode32().size());
                assertEquals(0, luaSource.getBytecode64().size());
                assertEquals(0, luaSource.getDelta().size());
                assertTrue(task.getOutputFlags(task.output(0)).contains(Task.OutputFlags.ENCRYPTED));
                assertFalse(task.getOutputFlags(task.output(0)).contains(Task.OutputFlags.UNCOMPRESSED));
            }
        }
    }

    // Default web engines retain Lua source; enabling another web target must not change this.
    @Test
    public void testLuaSourceForHTML5() throws Exception {
        ParseUtil.addParser("luac", LuaModule::parseFrom);
        ParseUtil.addParser("gui_scriptc", LuaModule::parseFrom);
        Project p = getProject();
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            for (String extension : new String[]{".lua", ".script", ".gui_script", ".render_script"}) {
                String path = "/default_" + platform + extension;
                LuaSource source = ((LuaModule) build(path, "return 42").get(0)).getSource();
                assertFalse(source.getScript().isEmpty());
                assertTrue(source.getBytecode().isEmpty());
                assertTrue(p.getOutputFlags("build" + path + "c").contains(Task.OutputFlags.ENCRYPTED));
            }
        }
    }

    // Runtime changes invalidate all Lua builders; unrelated manifest edits retain their cache signatures.
    @Test
    public void testHTML5RuntimeSelectionInvalidatesLua() throws Exception {
        Project p = getProject();
        p.setOption("platform", "wasm-web");
        p.setOption("architectures", "wasm-web");
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        String selected = "platforms:\n  web:\n    context:\n"
                + "      excludeLibs: [lua]\n      libs: [luajit-5.1]\n";
        for (String extension : new String[]{".lua", ".script", ".gui_script", ".render_script"}) {
            addFile("/luajit.appmanifest", selected);
            Task task = buildLuaTask("/runtime" + extension, "return 42");
            byte[] bytecodeSignature = task.calculateSignature();
            assertEquals("true", p.getCompilationOptions().get("use-luajit"));
            LuaSource luaSource = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertFalse(luaSource.getBytecode().isEmpty());

            p.getResource("/luajit.appmanifest").setContent((selected + "      optLevel: 2\n").getBytes(StandardCharsets.UTF_8));
            configureLuaBuilders();
            assertTrue(Arrays.equals(bytecodeSignature, task.calculateSignature()));

            p.getResource("/luajit.appmanifest").setContent("platforms: {}\n".getBytes(StandardCharsets.UTF_8));
            configureLuaBuilders();
            assertEquals("false", p.getCompilationOptions().get("use-luajit"));
            assertFalse(Arrays.equals(bytecodeSignature, task.calculateSignature()));
            task.getBuilder().build(task);
            luaSource = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertTrue(luaSource.getBytecode().isEmpty());
            assertFalse(luaSource.getScript().isEmpty());

            p.getResource("/luajit.appmanifest").setContent(selected.getBytes(StandardCharsets.UTF_8));
            configureLuaBuilders();
            assertTrue(Arrays.equals(bytecodeSignature, task.calculateSignature()));
            task.getBuilder().build(task);
            luaSource = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertTrue(luaSource.getScript().isEmpty());
            assertFalse(luaSource.getBytecode().isEmpty());
        }
    }

    // Platform exclusions override a shared web selection and other targets remain on Lua.
    @Test
    public void testHTML5RuntimeSelectionScope() throws Exception {
        Project p = getProject();
        p.setOption("platform", "wasm_pthread-web");
        p.setOption("architectures", "wasm_pthread-web");
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        addFile("/luajit.appmanifest", "platforms:\n  wasm-web:\n    context:\n"
                + "      excludeLibs: [lua]\n      libs: [luajit-5.1]\n");
        Task task = buildLuaTask("/scope.script", "return 42");
        LuaSource source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
        assertFalse(source.getScript().isEmpty());
        addFile("/luajit.appmanifest", "platforms:\n  web:\n    context:\n"
                + "      libs: [luajit-5.1]\n  wasm_pthread-web:\n    context:\n"
                + "      excludeLibs: [luajit-5.1]\n");
        task = buildLuaTask("/scope.script", "return 42");
        source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
        assertFalse(source.getScript().isEmpty());
        assertTrue(source.getBytecode().isEmpty());
    }

    // Regex exclusions remove LuaJIT before Bob chooses the script format, as they do in Extender.
    @Test
    public void testHTML5RuntimeRegexExclusion() throws Exception {
        Project p = getProject();
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            p.setOption("architectures", platform);
            addFile("/luajit.appmanifest", "platforms:\n  web:\n    context:\n"
                    + "      libs: [luajit-5.1]\n  " + platform + ":\n    context:\n"
                    + "      excludeLibs: ['{{unused.library}}', 'luajit-.*']\n");
            Task task = buildLuaTask("/excluded_" + platform + ".script", "return 42");
            LuaSource luaSource = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertFalse(luaSource.getScript().isEmpty());
            assertTrue(luaSource.getBytecode().isEmpty());
        }
    }

    // Include filters override exclusions across app-manifest sections without adding absent libraries.
    @Test
    public void testHTML5RuntimeIncludeOverride() throws Exception {
        Project p = getProject();
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            p.setOption("architectures", platform);
            String manifest = "platforms:\n  web:\n    context:\n"
                    + "      excludeLibs: [lua, luajit-5.1]\n  " + platform + ":\n    context:\n"
                    + "      includeLibs: ['luajit-.*']\n";
            addFile("/luajit.appmanifest", manifest + "      engineLibs: [luajit-5.1]\n");
            Task task = buildLuaTask("/included_" + platform + ".script", "return 42");
            LuaSource luaSource = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertTrue(luaSource.getScript().isEmpty());
            assertFalse(luaSource.getBytecode().isEmpty());
            addFile("/luajit.appmanifest", "platforms:\n  web:\n    context:\n"
                    + "      includeLibs: ['luajit-.*']\n");
            task = buildLuaTask("/absent_" + platform + ".script", "return 42");
            luaSource = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertFalse(luaSource.getScript().isEmpty());
            assertTrue(luaSource.getBytecode().isEmpty());
        }
    }

    // Re-included Lua providers follow Extender's link order, so shared scripts use the matching format.
    @Test
    public void testHTML5IncludedLibraryLinkOrder() throws Exception {
        Project p = getProject();
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            p.setOption("architectures", platform);
            String manifest = "platforms:\n  web:\n    context:\n      libs: [luajit-5.1, lua]\n";
            addFile("/luajit.appmanifest", manifest
                    + "      excludeLibs: ['luajit-.*']\n      includeLibs: ['luajit-.*']\n");
            Task task = buildLuaTask("/included_lua_" + platform + ".script", "return 42");
            LuaSource source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertFalse(source.getScript().isEmpty());
            assertTrue(source.getBytecode().isEmpty());

            // Re-including both providers preserves their relative order from the original list.
            addFile("/luajit.appmanifest", manifest
                    + "      excludeLibs: ['lua.*']\n      includeLibs: ['lua.*']\n");
            task = buildLuaTask("/included_luajit_" + platform + ".script", "return 42");
            source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertTrue(source.getScript().isEmpty());
            assertFalse(source.getBytecode().isEmpty());
        }
    }

    // App-manifest filters apply after extension filters; includes cannot restore an already removed library.
    @Test
    public void testHTML5ExtensionRuntimePrecedence() throws Exception {
        Project p = getProject();
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        getFileSystem().addDirectory("/runtime/src");
        addFile("/runtime/src/runtime.cpp", "void runtime() {}\n");
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            p.setOption("architectures", platform);
            String extension = "name: Runtime\nplatforms:\n  web:\n    context:\n"
                    + "      libs: [luajit-5.1]\n";
            addFile("/runtime/ext.manifest", extension + "      includeLibs: [luajit-5.1]\n");
            addFile("/luajit.appmanifest", "platforms:\n  web:\n    context:\n"
                    + "      excludeLibs: [luajit-5.1]\n");
            Task task = buildLuaTask("/extension_" + platform + ".script", "return 42");
            LuaSource source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertFalse(source.getScript().isEmpty());
            assertTrue(source.getBytecode().isEmpty());

            addFile("/runtime/ext.manifest", extension + "      excludeLibs: [luajit-5.1]\n");
            addFile("/luajit.appmanifest", "platforms:\n  web:\n    context:\n"
                    + "      includeLibs: [luajit-5.1]\n");
            task = buildLuaTask("/removed_" + platform + ".script", "return 42");
            source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertFalse(source.getScript().isEmpty());
            assertTrue(source.getBytecode().isEmpty());
        }
    }

    // The common section participates in both library selection and exclusions on each web target.
    @Test
    public void testHTML5CommonRuntimeSelection() throws Exception {
        Project p = getProject();
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            p.setOption("architectures", platform);
            addFile("/luajit.appmanifest", "platforms:\n  common:\n    context:\n"
                    + "      excludeLibs: [luajit-5.1]\n  web:\n    context:\n"
                    + "      libs: [luajit-5.1]\n");
            Task task = buildLuaTask("/common_" + platform + ".script", "return 42");
            LuaSource source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertFalse(source.getScript().isEmpty());
            assertTrue(source.getBytecode().isEmpty());

            addFile("/luajit.appmanifest", "platforms:\n  common:\n    context:\n"
                    + "      excludeLibs: [lua]\n      libs: [luajit-5.1]\n");
            task = buildLuaTask("/common_selected_" + platform + ".script", "return 42");
            source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertTrue(source.getScript().isEmpty());
            assertFalse(source.getBytecode().isEmpty());

            addFile("/luajit.appmanifest", "platforms:\n  common:\n  web:\n    context:\n      libs: [luajit-5.1]\n");
            task = buildLuaTask("/empty_common_" + platform + ".script", "return 42");
            source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertTrue(source.getScript().isEmpty());
            assertFalse(source.getBytecode().isEmpty());
        }
    }

    // Extender sorts extensions by manifest name and permits later contexts to select a removed library again.
    @Test
    public void testHTML5ExtensionRuntimeOrder() throws Exception {
        Project p = getProject();
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        getFileSystem().addDirectory("/a/src");
        getFileSystem().addDirectory("/z/src");
        addFile("/a/src/zulu.cpp", "void zulu() {}\n");
        addFile("/z/src/alpha.cpp", "void alpha() {}\n");
        addFile("/z/ext.manifest", "name: Alpha\nplatforms:\n  common:\n    context:\n"
                + "      engineLibs: [luajit-5.1]\n      excludeLibs: [luajit-5.1]\n");
        addFile("/luajit.appmanifest", "platforms:\n  web:\n    context:\n      excludeLibs: [lua]\n");
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            p.setOption("architectures", platform);
            String extension = "name: Zulu\nplatforms:\n  common:\n    context:\n"
                    + "      engineLibs: [luajit-5.1]\n";
            addFile("/a/ext.manifest", extension);
            Task task = buildLuaTask("/ordered_" + platform + ".script", "return 42");
            LuaSource source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertTrue(source.getScript().isEmpty());
            assertFalse(source.getBytecode().isEmpty());

            addFile("/a/ext.manifest", extension + "  " + platform + ":\n    context:\n      engineLibs_replace: []\n");
            task = buildLuaTask("/replaced_" + platform + ".script", "return 42");
            source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertFalse(source.getScript().isEmpty());
            assertTrue(source.getBytecode().isEmpty());
        }
    }

    // Asset-only extension manifests are not uploaded to Extender and must not select a different Lua runtime.
    @Test
    public void testHTML5RuntimeIgnoresAssetManifests() throws Exception {
        Project p = getProject();
        addFile("/assets/ext.manifest", "name: Assets\nplatforms:\n  web:\n    context:\n      libs: [luajit-5.1]\n");
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            p.setOption("architectures", platform);
            Task task = buildLuaTask("/assets_" + platform + ".script", "return 42");
            LuaSource source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertFalse(source.getScript().isEmpty());
            assertTrue(source.getBytecode().isEmpty());
        }
    }

    // Default Lua precedes appended engine libraries; explicit libraries precede engine defaults.
    @Test
    public void testHTML5RuntimeLinkOrder() throws Exception {
        Project p = getProject();
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            p.setOption("architectures", platform);
            addFile("/luajit.appmanifest", "platforms:\n  web:\n    context:\n      engineLibs: [luajit-5.1]\n");
            Task task = buildLuaTask("/lua_first_" + platform + ".script", "return 42");
            LuaSource source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertFalse(source.getScript().isEmpty());
            assertTrue(source.getBytecode().isEmpty());

            addFile("/luajit.appmanifest", "platforms:\n  web:\n    context:\n      libs: [luajit-5.1]\n");
            task = buildLuaTask("/jit_first_" + platform + ".script", "return 42");
            source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertTrue(source.getScript().isEmpty());
            assertFalse(source.getBytecode().isEmpty());
        }
    }

    // Default Lua validates every Lua resource against 5.1 syntax, including LuaJIT-only operators and labels.
    @Test
    public void testHTML5Lua51Syntax() throws Exception {
        Project p = getProject();
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            p.setOption("architectures", platform);
            for (String extension : new String[]{".lua", ".script", ".gui_script", ".render_script"}) {
                for (String script : new String[]{"return 7 & 3", "::label:: return 1", "while true do break local x = 1 end"}) {
                    try {
                        buildLuaTask("/syntax_" + platform + extension, script);
                        fail("Lua 5.1 must reject: " + script);
                    } catch (CompileExceptionError e) {
                        assertTrue(e.getMessage(), e.getMessage().contains("Lua 5.1"));
                    }
                }
            }
        }
    }

    // Mixed-runtime bundles require 5.1 syntax; all-LuaJIT bundles retain extensions even with source output forced.
    @Test
    public void testHTML5Lua51ValidationScope() throws Exception {
        Project p = getProject();
        p.setOption("platform", "wasm-web");
        p.setOption("architectures", "wasm-web,wasm_pthread-web");
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        addFile("/luajit.appmanifest", "platforms:\n  wasm-web:\n    context:\n      libs: [luajit-5.1]\n      excludeLibs: [lua]\n");
        try {
            buildLuaTask("/mixed_syntax.script", "return 7 & 3");
            fail("A bundled Lua 5.1 runtime must reject bitwise syntax");
        } catch (CompileExceptionError e) {
            assertTrue(e.getMessage(), e.getMessage().contains("Lua 5.1"));
        }
        addFile("/luajit.appmanifest", "platforms:\n  web:\n    context:\n      libs: [luajit-5.1]\n      excludeLibs: [lua]\n");
        p.setOption("use-uncompressed-lua-source", "true");
        Task task = buildLuaTask("/jit_syntax.script", "return 7 & 3");
        LuaSource source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
        assertFalse(source.getScript().isEmpty());
        assertTrue(source.getBytecode().isEmpty());
    }

    // Shared resources use bytecode only when both bundled web architectures select LuaJIT.
    @Test
    public void testMixedHTML5RuntimesUseSource() throws Exception {
        Project p = getProject();
        p.setOption("platform", "wasm-web");
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        addFile("/luajit.appmanifest", "platforms:\n  wasm-web:\n    context:\n"
                + "      excludeLibs: [lua]\n      libs: [luajit-5.1]\n");
        Task task = buildLuaTask("/mixed.script", "return 42");
        LuaSource source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
        assertFalse(source.getScript().isEmpty());
        assertTrue(source.getBytecode().isEmpty());
        p.getResource("/luajit.appmanifest").setContent(("platforms:\n  web:\n    context:\n"
                + "      excludeLibs: [lua]\n      libs: [luajit-5.1]\n").getBytes(StandardCharsets.UTF_8));
        configureLuaBuilders();
        task.getBuilder().build(task);
        source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
        assertTrue(source.getScript().isEmpty());
        assertFalse(source.getBytecode().isEmpty());
        assertEquals(0, source.getBytecode().byteAt(4) & 0x08);
    }

    // The explicit source override remains available on both web targets.
    @Test
    public void testUseUncompressedLuaSourceForHTML5() throws Exception {
        Project p = getProject();
        p.setOption("use-uncompressed-lua-source", "true");
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        addFile("/luajit.appmanifest", "platforms:\n  web:\n    context:\n"
                + "      excludeLibs: [lua]\n      libs: [luajit-5.1]\n");
        for (String platform : new String[]{"wasm-web", "wasm_pthread-web"}) {
            p.setOption("platform", platform);
            String path = "/source_" + platform + ".script";
            Task task = buildLuaTask(path, "function foo() print('foo') end");
            LuaSource luaSource = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertTrue(luaSource.getScript().size() > 0);
            assertEquals(0, luaSource.getBytecode().size());
            assertEquals(0, luaSource.getBytecode32().size());
            assertEquals(0, luaSource.getBytecode64().size());
            assertEquals(0, luaSource.getDelta().size());
            assertTrue(task.getOutputFlags(task.output(0)).contains(Task.OutputFlags.UNCOMPRESSED));
        }
    }

    // Verifies that every Lua output declares its archive flags before compilation, including cached and skipped builds.
    @Test
    public void testOutputFlagsDeclaredDuringTaskCreation() throws Exception {
        Project project = getProject();
        project.setOption("platform", "wasm-web");
        for (boolean uncompressed : new boolean[]{false, true}) {
            project.setOption("use-uncompressed-lua-source", Boolean.toString(uncompressed));
            for (String extension : new String[]{".lua", ".script", ".gui_script", ".render_script"}) {
                String path = "/flags_" + uncompressed + extension;
                addFile(path, "function foo() print('foo') end");
                Task task = project.createTask(project.getResource(path));
                assertEquals(Set.of(uncompressed ? Task.OutputFlags.UNCOMPRESSED : Task.OutputFlags.ENCRYPTED),
                        task.getOutputFlags(task.output(0)));
            }
        }
    }

    // Leaving these tests in case we decide to reintroduce bytecode generation for Lua 5.1.5
    //
    // @Test
    // public void testVanillaLuaBytecode() throws Exception {
    //     Project p = GetProject();
    //     p.setOption("platform", "wasm-web");

    //     StringBuilder src = new StringBuilder();
    //     LuaModule luaModule = (LuaModule)build("/test.script", "function foo() print('foo') end").get(0);
    //     LuaSource luaSource = luaModule.getSource();
    //     assertTrue(luaSource.getScript().size() == 0);
    //     assertTrue(luaSource.getBytecode().size() > 0);
    //     assertTrue(luaSource.getBytecode64().size() == 0);
    //     assertTrue(luaSource.getDelta().size() == 0);
    // }

    // @Test
    // public void testVanillaLuaBytecodeChunkname() throws Exception {
    //     Project p = GetProject();
    //     p.setOption("platform", "wasm-web");

    //     StringBuilder src = new StringBuilder();
    //     LuaModule luaModule = (LuaModule)build("/test.script", "function foo() print('foo') end").get(0);
    //     LuaSource luaSource = luaModule.getSource();
    //     String chunkname = luaSource.getBytecode().substring(12+4, 12+4+12).toStringUtf8();
    //     assertEquals("@test.script", chunkname);
    // }

    @Test
    public void testLuaJITBytecode64WithoutDelta() throws Exception {
        Project p = getProject();
        p.setOption("platform", "armv7-android");
        p.setOption("architectures", "arm64-android");

        LuaModule luaModule = (LuaModule)build("/test.script", "function foo() print('foo') end").get(0);
        LuaSource luaSource = luaModule.getSource();
        assertEquals(0, luaSource.getScript().size());
        assertTrue(luaSource.getBytecode().size() > 0);
        assertEquals(0, luaSource.getBytecode64().size());
        assertEquals(0, luaSource.getDelta().size());
    }

    @Test
    public void testLuaJITBytecode32WithoutDelta() throws Exception {
        Project p = getProject();
        p.setOption("platform", "armv7-android");
        p.setOption("architectures", "armv7-android");

        StringBuilder src = new StringBuilder();
        LuaModule luaModule = (LuaModule)build("/test.script", "function foo() print('foo') end").get(0);
        LuaSource luaSource = luaModule.getSource();
        assertEquals(0, luaSource.getScript().size());
        assertTrue(luaSource.getBytecode().size() > 0);
        assertEquals(0, luaSource.getBytecode64().size());
        assertEquals(0, luaSource.getDelta().size());
    }

    @Test
    public void testLuaJITBytecode32And64WithoutDelta() throws Exception {
        Project p = getProject();
        p.setOption("platform", "armv7-android");
        p.setOption("architectures", "armv7-android,arm64-android");

        LuaModule luaModule = (LuaModule)build("/test.script", "function foo() print('foo') end").get(0);
        LuaSource luaSource = luaModule.getSource();
        assertEquals(0, luaSource.getScript().size());
        assertTrue(luaSource.getBytecode32().size() > 0);
        assertTrue(luaSource.getBytecode64().size() > 0);
        assertEquals(0, luaSource.getDelta().size());
    }

    @Test
    public void testLuaJITBytecode64WithDelta() throws Exception {
        Project p = getProject();
        p.setOption("platform", "armv7-android");
        p.setOption("architectures", "armv7-android,arm64-android");
        p.setOption("use-lua-bytecode-delta", "true");

        StringBuilder src = new StringBuilder();
        LuaModule luaModule = (LuaModule)build("/test.script", "function foo() print('foo') end").get(0);
        LuaSource luaSource = luaModule.getSource();
        assertEquals(0, luaSource.getScript().size());
        assertTrue(luaSource.getBytecode().size() > 0);
        assertEquals(0, luaSource.getBytecode64().size());
        assertTrue(luaSource.getDelta().size() > 0);
    }

    @Test
    public void testLuaBytecodeDeltaCalculation() throws Exception {
        LuaBuilder builder = new LuaBuilder() {};

        // create some mock bytecode
        byte[] b32 = new byte[258];
        byte[] b64 = new byte[258];
        // byte 0 is the same
        b32[0] = 5;
        b64[0] = 5;
        // bytes 1 to 256 are diffing
        for (int i=1; i <= 256; i++) {
            b32[i] = 99;
            b64[i] = 66;
        }
        // byte 257 is the same
        b32[257] = 11;
        b64[257] = 11;

        // construct the delta
        byte[] delta = builder.constructBytecodeDelta(b64, b32);

        // each diff consists of index (1-4 bytes), count (1 byte), bytes (count bytes)
        // this means that each diff contains a maximum of 255 bytes

        // the bytecode in this test is larger than 256 bytes byte but less than
        // 65536 bytes which means that the index will use two bytes

        // first diff is on byte 1-255
        // index - diff is on the 2nd byte (0x0001)
        assertEquals(0x01, delta[0]);
        assertEquals(0x00, delta[1]);
        // count - diff consists of 255 values
        assertEquals(255, (delta[2] & 0xff));
        // byte - diffing bytes
        for (int i = 1; i <= 255; i++) {
            assertEquals(99, delta[2 + i]);
        }

        // second diff is on byte 256
        // index - diff is on the 256th byte (0x0100)
        assertEquals(0x00, delta[258]);
        assertEquals(0x01, delta[259]);
        // count - diff consists of 1 value
        assertEquals(1, (delta[260] & 0xff));
        // byte - the last diffing byte
        assertEquals(99, delta[261]);
    }

    @Test
    public void testCircularRequire() throws Exception {
        addFile("/first.lua", "require(\"second\")");
        addFile("/second.lua", "require(\"third\")");
        addFile("/third.lua", "require(\"first\")");
        try {
            build("/main.lua", "require(\"first\")");
            fail("Expected a CompileExceptionError due to circular dependency, but no exception was thrown.");
        }
        catch (CompileExceptionError e) {
            assertTrue(e.getMessage().contains("Circular dependency detected"));
        }
    }
}
