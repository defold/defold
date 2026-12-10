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
import com.dynamo.bob.Platform;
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

    @Test
    public void testCompressedLuaSourceForHTML5() throws Exception {
        Project p = getProject();
        p.setOption("platform", "wasm-web");

        final String path = "/test.script";
        final String scriptSource = "function foo() print('foo') end";
        LuaModule luaModule = (LuaModule)build(path, scriptSource).get(0);
        LuaSource luaSource = luaModule.getSource();
        assertNotNull(luaSource.getScript());
        assertTrue(luaSource.getScript().size() > 0);
        assertEquals(0, luaSource.getBytecode().size());
        assertEquals(0, luaSource.getBytecode64().size());
        assertEquals(0, luaSource.getDelta().size());
        assertTrue(p.getOutputFlags("build" + path + "c").contains(Task.OutputFlags.ENCRYPTED));
        assertFalse(p.getOutputFlags("build" + path + "c").contains(Task.OutputFlags.UNCOMPRESSED));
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
            assertEquals("LUAJIT", p.getCompilationOptions().get("lua-runtime"));
            LuaSource luaSource = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertFalse(luaSource.getBytecode().isEmpty());

            p.getResource("/luajit.appmanifest").setContent((selected + "      optLevel: 2\n").getBytes(StandardCharsets.UTF_8));
            configureLuaBuilders();
            assertTrue(Arrays.equals(bytecodeSignature, task.calculateSignature()));

            p.getResource("/luajit.appmanifest").setContent("platforms: {}\n".getBytes(StandardCharsets.UTF_8));
            configureLuaBuilders();
            assertEquals("LUA51", p.getCompilationOptions().get("lua-runtime"));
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

    // Extender sorts extension names as strings, including YAML boolean spellings.
    @Test
    public void testHTML5ExtensionRuntimeOrder() throws Exception {
        Project p = getProject();
        p.getProjectProperties().putStringValue("native_extension", "app_manifest", "/luajit.appmanifest");
        getFileSystem().addDirectory("/a/src");
        getFileSystem().addDirectory("/z/src");
        addFile("/a/src/zulu.cpp", "void zulu() {}\n");
        addFile("/z/src/off.cpp", "void off() {}\n");
        addFile("/z/ext.manifest", "name: Off\nplatforms:\n  common:\n    context:\n"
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

    // Extender also links archives provided by native extensions when no manifest lists them explicitly.
    @Test
    public void testExtensionLuaLibrary() throws Exception {
        Project project = getProject();
        getFileSystem().addDirectory("/custom/src");
        addFile("/custom/src/custom.cpp", "void custom() {}\n");
        addFile("/custom/ext.manifest", "name: Custom\n");
        addFile("/custom/lib/osx/liblua.a", "");
        project.setOption("platform", "arm64-macos");
        Task task = buildLuaTask("/custom.script", "return 7");
        assertEquals("return 7", LuaModule.parseFrom(task.output(0).getContent()).getSource().getScript().toStringUtf8());

        addFile("/custom/lib/osx/libluajit-5.1.a", "");
        configureLuaBuilders();
        assertEquals("MIXED", project.getCompilationOptions().get("lua-runtime"));

        project.getProjectProperties().putStringValue("native_extension", "app_manifest", "/runtime.appmanifest");
        addFile("/runtime.appmanifest", "platforms:\n  osx:\n    context:\n      excludeLibs: [lua]\n");
        task = buildLuaTask("/excluded.script", "return 7 & 3");
        assertFalse(LuaModule.parseFrom(task.output(0).getContent()).getSource().getBytecode().isEmpty());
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
        assertEquals("MIXED", p.getCompilationOptions().get("lua-runtime"));
        try {
            buildLuaTask("/mixed_escape.script", "return '\\u{110000}'");
            fail("LuaJIT rejects an out-of-range Unicode escape accepted by Lua 5.1");
        } catch (CompileExceptionError e) {
            assertEquals(1, e.getLineNumber());
            assertTrue(e.getMessage(), e.getMessage().contains("invalid escape sequence"));
        }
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

    // Validate the packaged source with Lua 5.1 and report the original resource and line for every script type.
    @Test
    public void testLua51CompilerDiagnostics() throws Exception {
        getProject().setOption("platform", "wasm-web");
        for (String extension : new String[]{".lua", ".script", ".gui_script", ".render_script"}) {
            String path = "/invalid" + extension;
            try {
                buildLuaTask(path, "local x = 7\nreturn x & 3");
                fail("Stock Lua accepted a LuaJIT bitwise operator");
            } catch (CompileExceptionError e) {
                assertEquals(getProject().getResource(path), e.getResource());
                assertEquals(2, e.getLineNumber());
                assertTrue(e.getMessage(), e.getMessage().contains("near '&'"));
            }
        }

        String escapedNewline = "return 'a\\\n\rb'";
        Task task = buildLuaTask("/escaped.script", escapedNewline);
        assertEquals(escapedNewline, LuaModule.parseFrom(task.output(0).getContent()).getSource().getScript().toStringUtf8());
        String lua51Escape = "return '\\u{110000}'";
        task = buildLuaTask("/lua51_escape.script", lua51Escape);
        assertEquals(lua51Escape, LuaModule.parseFrom(task.output(0).getContent()).getSource().getScript().toStringUtf8());
        // A Windows text-mode reader would stop at Ctrl-Z before reaching the syntax error.
        try {
            buildLuaTask("/control.script", "local x = 'a\u001ab'\nreturn 7 & 3");
            fail("Expected the compiler to read past Ctrl-Z");
        } catch (CompileExceptionError e) {
            assertEquals(2, e.getLineNumber());
            assertTrue(e.getMessage(), e.getMessage().contains("near '&'"));
        }
        try {
            buildLuaTask("/shebang.script", "#!/usr/bin/lua\nreturn 1");
            fail("The engine buffer loader rejects a shebang");
        } catch (CompileExceptionError e) {
            assertEquals(1, e.getLineNumber());
            assertTrue(e.getMessage(), e.getMessage().contains("near '#'"));
        }
    }

    // A native app manifest can select stock Lua, including the Windows library spelling.
    @Test
    public void testNativeLua51Override() throws Exception {
        Project project = getProject();
        project.getProjectProperties().putStringValue("native_extension", "app_manifest", "/runtime.appmanifest");
        for (String platform : new String[]{"arm64-macos", "x86_64-linux", "arm64-ios", "arm64-android", "x86_64-win32"}) {
            project.setOption("platform", platform);
            project.setOption("architectures", platform);
            Platform target = Platform.get(platform);
            String library = target.isWindows() ? "liblua" : "lua";
            addFile("/runtime.appmanifest", "platforms:\n  " + target.getExtenderPair() + ":\n    context:\n"
                    + "      excludeLibs: ['.*luajit.*']\n      libs: [" + library + "]\n");
            Task task = buildLuaTask("/valid_" + platform + ".script", "return 7");
            LuaSource source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertEquals(platform, "return 7", source.getScript().toStringUtf8());
            assertTrue(source.getBytecode().isEmpty());
            try {
                buildLuaTask("/invalid_" + platform + ".script", "return 7 & 3");
                fail("Expected the selected Lua 5.1 compiler on " + platform);
            } catch (CompileExceptionError e) {
                assertTrue(e.getMessage(), e.getMessage().contains("near '&'"));
            }
        }
    }

    // Linux links engine libraries first, and a forced-source LuaJIT build still accepts LuaJIT syntax.
    @Test
    public void testNativeLuaJITLinkOrderAndForcedSource() throws Exception {
        Project project = getProject();
        project.setOption("platform", "x86_64-linux");
        project.getProjectProperties().putStringValue("native_extension", "app_manifest", "/runtime.appmanifest");
        addFile("/runtime.appmanifest", "platforms:\n  linux:\n    context:\n      libs: [lua]\n");
        String script = "return 7 & 3";
        Task task = buildLuaTask("/native.script", script);
        assertFalse(LuaModule.parseFrom(task.output(0).getContent()).getSource().getBytecode().isEmpty());
        project.setOption("use-uncompressed-lua-source", "true");
        task = buildLuaTask("/native_source.script", script);
        assertEquals(script, LuaModule.parseFrom(task.output(0).getContent()).getSource().getScript().toStringUtf8());
    }

    // Explicit Lua linker flags precede library lists and select the compiler for script validation.
    @Test
    public void testLuaRuntimeFromLinkFlags() throws Exception {
        Project project = getProject();
        project.setOption("platform", "arm64-macos");
        project.setOption("architectures", "arm64-macos");
        project.getProjectProperties().putStringValue("native_extension", "app_manifest", "/runtime.appmanifest");
        String context = "platforms:\n  arm64-osx:\n    context:\n";
        addFile("/runtime.appmanifest", context + "      linkFlags: ['-Wl,-lluajit-5.1']\n      libs: [lua]\n");

        Task task = buildLuaTask("/jit.script", "return 7 & 3");
        assertFalse(LuaModule.parseFrom(task.output(0).getContent()).getSource().getBytecode().isEmpty());

        addFile("/runtime.appmanifest", context + "      linkFlags: ['-Wl,-dead_strip,-l,lua']\n");
        task = buildLuaTask("/stock.script", "return 7");
        assertEquals("return 7", LuaModule.parseFrom(task.output(0).getContent()).getSource().getScript().toStringUtf8());
    }

    // GNU linkers accept both -l and --library for the same Lua runtime.
    @Test
    public void testLuaRuntimeFromGnuLinkFlags() throws Exception {
        Project project = getProject();
        project.setOption("platform", "x86_64-linux");
        project.setOption("architectures", "x86_64-linux");
        project.getProjectProperties().putStringValue("native_extension", "app_manifest", "/runtime.appmanifest");
        String context = "platforms:\n  x86_64-linux:\n    context:\n"
                + "      libs: [lua]\n      excludeLibs: [luajit-5.1]\n";
        for (String flag : new String[]{"-Wl,-lluajit-5.1", "-Wl,--library,luajit-5.1", "-Wl,--library=luajit-5.1"}) {
            addFile("/runtime.appmanifest", context + "      linkFlags: ['" + flag + "']\n");
            Task task = buildLuaTask("/jump.script", "goto done\n::done::\nreturn 42\n");
            LuaSource source = LuaModule.parseFrom(task.output(0).getContent()).getSource();
            assertEquals(flag, "LUAJIT", project.getCompilationOptions().get("lua-runtime"));
            assertFalse(flag, source.getBytecode().isEmpty());
        }
    }

    // Runtime selection must use the same migrated Windows library names that Bob sends to Extender.
    @Test
    public void testWindowsLuaLibraryMigration() throws Exception {
        Project project = getProject();
        project.setOption("platform", "x86_64-win32");
        project.getProjectProperties().putStringValue("native_extension", "app_manifest", "/runtime.appmanifest");
        addFile("/runtime.appmanifest", "platforms:\n  win32:\n    context:\n"
                + "      libs: [liblua.lib]\n      excludeLibs: [lua]\n");
        Task task = buildLuaTask("/windows.script", "return 7 & 3");
        assertFalse(LuaModule.parseFrom(task.output(0).getContent()).getSource().getBytecode().isEmpty());
    }

    // CMake's MemorySanitizer target links stock Lua even without an app manifest.
    @Test
    public void testLua51CMakeTarget() throws Exception {
        String property = "defold.bob.lua51.platform";
        String previous = System.setProperty(property, "x86_64-linux");
        try {
            getProject().setOption("platform", "x86_64-linux");
            Task task = buildLuaTask("/msan.script", "return 7");
            assertEquals("return 7", LuaModule.parseFrom(task.output(0).getContent()).getSource().getScript().toStringUtf8());
            getProject().setOption("platform", "arm64-linux");
            task = buildLuaTask("/other.script", "return 7 & 3");
            assertFalse(LuaModule.parseFrom(task.output(0).getContent()).getSource().getBytecode().isEmpty());
        } finally {
            if (previous == null) {
                System.clearProperty(property);
            } else {
                System.setProperty(property, previous);
            }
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
