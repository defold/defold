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

import com.dynamo.bob.pipeline.LuaScanner.Property;
import com.dynamo.bob.pipeline.LuaScanner.Property.Status;
import com.dynamo.gameobject.proto.GameObject.PropertyType;
import org.apache.commons.io.IOUtils;
import org.junit.Test;

import javax.vecmath.Quat4d;
import javax.vecmath.Vector3d;
import javax.vecmath.Vector4d;
import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.List;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class LuaScannerTest {

    String getFile(String file) throws IOException {
        InputStream input = getClass().getResourceAsStream(file);
        ByteArrayOutputStream output = new ByteArrayOutputStream(1024);
        IOUtils.copy(input, output);
        return output.toString();
    }

    private void assertValidRequire(String test, String expected) {
        List<String> modules = LuaScanner.parse(test).modules();
        assertEquals(1, modules.size());
        assertEquals(expected, modules.getFirst());
    }

    // Validate the shared grammar's Lua 5.1 restrictions against source cases checked with stock web Lua.
    @Test
    public void testLua51Syntax() {
        for (String source : new String[]{
                "return 7 ^ 3, 7 ~= 3",
                "local t = {}; for k,v in pairs(t) do if v then break end end",
                "return [[& // ::label::]]",
                "local f=function(...) return ... end; return f(1,2)",
                "while true do break; end",
                "local x=1; return x",
                "return 0x1p2",
                "return \"\\x41\"",
                "local goto=1; return goto"}) {
            assertTrue(source, LuaScanner.validateLua51(source).isEmpty());
        }
        for (String source : new String[]{
                "return 7 & 3",
                "return 7 | 3",
                "return ~3",
                "return 7 << 3",
                "return 7 >> 3",
                "return 7 // 3",
                "::label:: return 1",
                "goto label",
                "local x <const> = 1",
                "; return 1",
                "local x=1;; return x",
                "while true do break print(1) end",
                "return \"\\z\nhi\"",
                "return 0x1.2p3",
                "return 0x1p-1"}) {
            assertTrue(source, !LuaScanner.validateLua51(source).isEmpty());
        }
    }

    @Test
    public void testScanner() throws Exception {
        String file = getFile("test_scanner.lua");
        var result = LuaScanner.parse(file);
        List<String> modules = result.modules();

        assertEquals("a", modules.get(0));
        assertEquals("b", modules.get(1));
        assertEquals("c.d", modules.get(2));
        assertEquals("e.f", modules.get(3));
        assertEquals("g", modules.get(4));
        assertEquals("h", modules.get(5));
        assertEquals("i.j", modules.get(6));
        assertEquals("k.l", modules.get(7));
        assertEquals("m.n.o", modules.get(8));
        assertEquals("p.q.r", modules.get(9));
        assertEquals("s", modules.get(10));
        assertEquals("t", modules.get(11));
        assertEquals("foo1", modules.get(12));
        assertEquals("foo2", modules.get(13));
        assertEquals("foo3", modules.get(14));
        assertEquals("foo4", modules.get(15));
        assertEquals("foo5", modules.get(16));
        assertEquals("foo6", modules.get(17));
        assertEquals("foo7", modules.get(18));
        assertEquals("foo8", modules.get(19));
        assertEquals("foo9", modules.get(20));
        assertEquals("foo10", modules.get(21));
        assertEquals("foo11", modules.get(22));
        assertEquals("foo12", modules.get(23));
        assertEquals("foo13", modules.get(24));
        assertEquals("foo14", modules.get(25));
        assertEquals("foo15", modules.get(26));
        assertEquals("foo16", modules.get(27));
        assertEquals(28, modules.size());

        // test require detection with a trailing comment
        assertValidRequire("require \"foo.bar\" -- some comment", "foo.bar");
        assertValidRequire("require 'foo.bar' -- some comment", "foo.bar");
        assertValidRequire("require (\"foo.bar\") -- some comment", "foo.bar");
        assertValidRequire("require ('foo.bar') -- some comment", "foo.bar");

        // test require detection with a trailing empty comment
        assertValidRequire("require \"foo.bar\" --", "foo.bar");
        assertValidRequire("require 'foo.bar' --", "foo.bar");
        assertValidRequire("require (\"foo.bar\") --", "foo.bar");
        assertValidRequire("require ('foo.bar') --", "foo.bar");

        // test require detection with a trailing multi-line comment
        assertValidRequire("require \"foo.bar\" --[[ some comment]]--", "foo.bar");
        assertValidRequire("require 'foo.bar' --[[ some comment]]--", "foo.bar");
        assertValidRequire("require (\"foo.bar\") --[[ some comment]]--", "foo.bar");
        assertValidRequire("require ('foo.bar') --[[ some comment]]--", "foo.bar");

        int linesInFile = file.split("\r\n|\r|\n").length;
        int linesAfterScanner = result.code().split("\r\n|\r|\n").length;
        assertEquals(linesInFile, linesAfterScanner);
    }

    private Property findProperty(List<Property> properties, String name) {
        for (Property p : properties) {
            if (p.name() != null && p.name().equals(name)) {
                return p;
            }
        }
        return null;
    }

    private void assertProperty(List<Property> properties, String name, Object value, int line) {
        assertProperty(properties, name, null, value, line);
    }

    private void assertProperty(List<Property> properties, String name, PropertyType type, Object value, int line) {
        Property property = findProperty(properties, name);
        if (property != null && property.status() == Status.OK && property.name().equals(name)) {
            if (type != null) {
                assertEquals(type, property.type());
            }
            assertEquals(value, property.value());
            assertEquals(line, property.startLine());
            return;
        }
        fail();
    }

    private void assertPropertyStatus(List<Property> properties, String name, Status status, int line) {
        Property property = findProperty(properties, name);
        assertTrue(property != null && property.status() == status && property.startLine() == line);
    }

    private List<Property> getPropertiesFromString(String s) {
        return LuaScanner.parse(s).properties();
    }

    private List<Property> getPropertiesFromFile(String path) throws IOException {
        return getPropertiesFromString(getFile(path));
    }

    @Test
    public void testProps() throws Exception {
        List<Property> properties = getPropertiesFromFile("test_props.lua");

        assertEquals(12, properties.size());
        assertProperty(properties, "prop1", Double.valueOf(0), 10);
        assertProperty(properties, "prop2", Double.valueOf(0), 13);
        assertProperty(properties, "prop3", Double.valueOf(0), 14);
        assertProperty(properties, "prop4", Double.valueOf(0), 15);
        assertProperty(properties, "prop5", Double.valueOf(0), 16);
        assertEquals(Status.INVALID_ARGS, properties.get(5).status());
        assertPropertyStatus(properties, "three_args", Status.INVALID_VALUE, 19);
        assertProperty(properties, "text_type", PropertyType.PROPERTY_TYPE_TEXT, "hello", 20);
        assertProperty(properties, "text_utf8", PropertyType.PROPERTY_TYPE_TEXT, "Spelare åäö", 21);
        assertProperty(properties, "text_lua", PropertyType.PROPERTY_TYPE_TEXT, "function init(self)\n\tprint('hello')\nend", 22);
        assertProperty(properties, "text_xml", PropertyType.PROPERTY_TYPE_TEXT, "<root attr=\"value\">å</root>", 23);
        assertProperty(properties, "text_json", PropertyType.PROPERTY_TYPE_TEXT, "{\"key\":\"value\",\"enabled\":true}", 24);
    }

    @Test
    public void testPropsStripped() throws Exception {
        String source = getFile("test_props.lua");
        var result = LuaScanner.parse(source);
        source = result.code();
        List<Property> properties = result.properties();
        assertEquals(12, properties.size());
        assertProperty(properties, "prop1", Double.valueOf(0), 10);
        assertProperty(properties, "prop2", Double.valueOf(0), 13);
        assertProperty(properties, "prop3", Double.valueOf(0), 14);
        assertProperty(properties, "prop4", Double.valueOf(0), 15);
        assertProperty(properties, "prop5", Double.valueOf(0), 16);
        assertEquals(Status.INVALID_ARGS, properties.get(5).status());
        assertPropertyStatus(properties, "three_args", Status.INVALID_VALUE, 19);
        assertProperty(properties, "text_type", PropertyType.PROPERTY_TYPE_TEXT, "hello", 20);
        assertProperty(properties, "text_utf8", PropertyType.PROPERTY_TYPE_TEXT, "Spelare åäö", 21);
        assertProperty(properties, "text_lua", PropertyType.PROPERTY_TYPE_TEXT, "function init(self)\n\tprint('hello')\nend", 22);
        assertProperty(properties, "text_xml", PropertyType.PROPERTY_TYPE_TEXT, "<root attr=\"value\">å</root>", 23);
        assertProperty(properties, "text_json", PropertyType.PROPERTY_TYPE_TEXT, "{\"key\":\"value\",\"enabled\":true}", 24);

        int linesInSource = source.split("\r\n|\r|\n").length;
        int linesAfterScanner = result.code().split("\r\n|\r|\n").length;
        assertEquals(linesInSource, linesAfterScanner);

        // parse the already stripped source
        // there should be no properties left
        properties = LuaScanner.parse(source).properties();
        assertEquals(0, properties.size());
    }

    @Test
    public void testPropsNumber() throws Exception {
        List<Property> properties = getPropertiesFromFile("test_props_number.lua");

        assertEquals(4, properties.size());
        assertProperty(properties, "prop1", Double.valueOf(12), 0);
        assertProperty(properties, "prop2", Double.valueOf(1.0), 1);
        assertProperty(properties, "prop3", Double.valueOf(.1), 2);
        assertProperty(properties, "prop4", Double.valueOf(-1.0E2), 3);

        properties = getPropertiesFromString(
                "go.property(\"hex\", 0x1)\n" +
                "go.property(\"hex_float\", 0x1.8)\n" +
                "go.property(\"negative_hex\", -0x1)");
        assertEquals(3, properties.size());
        assertProperty(properties, "hex", Double.valueOf(1.0), 0);
        assertProperty(properties, "hex_float", Double.valueOf(1.5), 1);
        assertProperty(properties, "negative_hex", Double.valueOf(-1.0), 2);
    }

    @Test
    public void testPropsFail() throws Exception {
        List<Property> properties = getPropertiesFromFile("test_props_fail.lua");

        assertEquals(2, properties.size());
        for (Property property : properties) {
            assertEquals(Status.INVALID_VALUE, property.status());
        }
    }

    @Test
    public void testPropsHash() throws Exception {
        List<Property> properties = getPropertiesFromFile("test_props_hash.lua");

        assertEquals(4, properties.size());
        assertProperty(properties, "prop1", "hash", 0);
        assertProperty(properties, "prop2", "", 1);
        assertPropertyStatus(properties, "prop3", Status.INVALID_VALUE, 2);
        assertProperty(properties, "prop4", "hash", 3);
    }

    @Test
    public void testPropsText() throws Exception {
        var result = LuaScanner.parse(
                "go.property(\"pattern\", \".*\")\n" +
                "go.property(\"name\", 'Player')\n" +
                "go.property(\"escaped\", \"line\\n\\t\\\\\\\"\\'end\")\n" +
                "go.property(\"long\", [[\nhello\nworld]])\n" +
                "go.property(\"long_equals\", [=[hello ] inside]=])\n" +
                "go.property(\"utf8\", \"Spelare \u00e5\u00e4\u00f6\")\n" +
                "go.property(\"unicode_escape\", \"\\u{1F600}\")\n" +
                "go.property(\"hex_utf8_escape\", \"\\xC3\\xA5\")\n" +
                "go.property(\"decimal_utf8_escape\", \"\\195\\165\")");

        assertEquals(0, result.errors().size());
        List<Property> properties = result.properties();
        assertEquals(9, properties.size());
        assertProperty(properties, "pattern", PropertyType.PROPERTY_TYPE_TEXT, ".*", 0);
        assertProperty(properties, "name", PropertyType.PROPERTY_TYPE_TEXT, "Player", 1);
        assertProperty(properties, "escaped", PropertyType.PROPERTY_TYPE_TEXT, "line\n\t\\\"'end", 2);
        assertProperty(properties, "long", PropertyType.PROPERTY_TYPE_TEXT, "hello\nworld", 3);
        assertProperty(properties, "long_equals", PropertyType.PROPERTY_TYPE_TEXT, "hello ] inside", 6);
        assertProperty(properties, "utf8", PropertyType.PROPERTY_TYPE_TEXT, "Spelare \u00e5\u00e4\u00f6", 7);
        assertProperty(properties, "unicode_escape", PropertyType.PROPERTY_TYPE_TEXT, "\uD83D\uDE00", 8);
        assertProperty(properties, "hex_utf8_escape", PropertyType.PROPERTY_TYPE_TEXT, "\u00e5", 9);
        assertProperty(properties, "decimal_utf8_escape", PropertyType.PROPERTY_TYPE_TEXT, "\u00e5", 10);
    }

    @Test
    public void testPropsTextFail() throws Exception {
        var result = LuaScanner.parse(
                "local value = \"text\"\n" +
                "go.property(\"variable\", value)\n" +
                "go.property(\"concat\", \"a\" .. \"b\")\n" +
                "go.property(\"nul\", \"\\0\")\n" +
                "go.property(\"invalid_utf8\", \"\\xE5\")");

        List<Property> properties = result.properties();
        assertEquals(4, properties.size());
        assertPropertyStatus(properties, "variable", Status.INVALID_VALUE, 1);
        assertPropertyStatus(properties, "concat", Status.INVALID_VALUE, 2);
        assertPropertyStatus(properties, "nul", Status.INVALID_VALUE, 3);
        assertPropertyStatus(properties, "invalid_utf8", Status.INVALID_VALUE, 4);
        assertEquals(4, result.errors().size());
        assertEquals("expecting a function", result.errors().get(0).message());
        assertEquals("unexpected argument", result.errors().get(1).message());
        assertEquals("string properties cannot contain NUL bytes", result.errors().get(2).message());
        assertEquals("invalid string literal", result.errors().get(3).message());
    }

    @Test
    public void testPropsUrl() throws Exception {
        var result = LuaScanner.parse(getFile("test_props_url.lua"));
        var properties = result.properties();
        var errors = result.errors();

        assertEquals(11, properties.size());
        assertProperty(properties, "prop1", "url", 0);
        assertProperty(properties, "prop2", "", 1);
        assertProperty(properties, "prop3", "", 2);
        assertProperty(properties, "prop4", "url", 3);
        assertProperty(properties, "prop5", "", 4);
        assertProperty(properties, "prop6", "socket:/path/to/object#fragment", 5);
        assertProperty(properties, "prop7", "socket-hash:/path/to/object-hash#fragment-hash", 6);
        assertProperty(properties, "prop8", ":#", 7);

        // prop9, prop10, prop11 throw exception and line number starts from 0
        assertEquals(3, errors.size());
        assertEquals(8, errors.get(0).startLine());
        assertEquals(9, errors.get(1).startLine());
        assertEquals(10, errors.get(2).startLine());
    }

    @Test
    public void testPropsVec3() throws Exception {
        List<Property> properties = getPropertiesFromFile("test_props_vec3.lua");

        assertEquals(3, properties.size());
        assertProperty(properties, "prop1", new Vector3d(), 0);
        assertProperty(properties, "prop2", new Vector3d(1, 2, 3), 1);
        assertPropertyStatus(properties, "prop3", Status.INVALID_VALUE, 2);

        var result = LuaScanner.parse("go.property('hex', vmath.vector3(0x1, 0x1.8, 0x1p2))");
        assertEquals(0, result.errors().size());
        assertEquals(1, result.properties().size());
        assertProperty(result.properties(), "hex", new Vector3d(1, 1.5, 4), 0);

        result = LuaScanner.parse("go.property('vec', vmath.vector3(1,,2))");
        assertEquals(1, result.properties().size());
        assertPropertyStatus(result.properties(), "vec", Status.INVALID_VALUE, 0);
        assertEquals(1, result.errors().size());
        assertEquals("extraneous input ','", result.errors().get(0).message().substring(0, "extraneous input ','".length()));
    }

    @Test
    public void testPropsVec4() throws Exception {
        List<Property> properties = getPropertiesFromFile("test_props_vec4.lua");

        assertEquals(3, properties.size());
        assertProperty(properties, "prop1", new Vector4d(), 0);
        assertProperty(properties, "prop2", new Vector4d(1, 2, 3, 4), 1);
        assertPropertyStatus(properties, "prop3", Status.INVALID_VALUE, 2);
    }

    @Test
    public void testPropsQuat() throws Exception {
        List<Property> properties = getPropertiesFromFile("test_props_quat.lua");

        assertEquals(3, properties.size());
        assertProperty(properties, "prop1", new Quat4d(), 0);
        Quat4d q = new Quat4d();
        q.set(1, 2, 3, 4);
        assertProperty(properties, "prop2", q, 1);
    }

    @Test
    public void testPropsBool() throws Exception {
        List<Property> properties = getPropertiesFromFile("test_props_bool.lua");

        assertEquals(2, properties.size());
        assertProperty(properties, "prop1", true, 0);
        assertProperty(properties, "prop2", false, 1);
    }

    @Test
    public void testPropsMaterial() throws Exception {
        List<Property> properties = getPropertiesFromFile("test_props_material.lua");

        assertEquals(4, properties.size());
        assertProperty(properties, "prop1", "material", 0);
        assertProperty(properties, "prop2", "", 1);
        assertProperty(properties, "prop3", "", 2);
        assertProperty(properties, "prop4", "material", 3);
    }

    @Test
    public void testCommentRemoving() throws Exception {
        // few comments
        String luaCode =
            "local var = 1\n" +
            "-- comment 1\n" +
            "-- comment 2\n" +
            "-- comment 3\n" +
            "local var2 = 2\n";
        String expected =
            "local var = 1\n" +
            "\n" +
            "\n" +
            "\n" +
            "local var2 = 2\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        // Function with comment
        luaCode =
            "local function run(self)\n" +
            "self.temp = 1" +
            "-- Some comment\n" +
            "end\n";

        expected =
            "local function run(self)\n" +
            "self.temp = 1" +
            "\n" +
            "end\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        // With comment
        luaCode =
            "local var = 2 -- Some comment\n";

        expected =
            "local var = 2 \n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        // With multiline comment
        luaCode =
            "local var = 2 --[[Some multiline comment\n" +
            "line two]]--\n";

        expected =
            "local var = 2 \n" +
            "\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        // With multiline comment
        luaCode =
            "--[[Some comment\n" +
            "line two]]--\n";

        expected =
            "\n" +
            "\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        // With multiline comment
        luaCode =
            "--[[Some comment\n" +
            "line two]]local var = 2\n";

        expected =
            "\n" +
            "local var = 2\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());
    }

    @Test
    public void testRemoveEmptyLifecycleFunctions() {
        // Basic
        String luaCode =
            "local var = 1\n" +
            "function update(self, dt)\n" +
            "\n" +
            "end\n" +
            "local var2 = 2\n";
        String expected =
            "local var = 1\n" +
            "  \n" +
            "\n" +
            "\n" +
            "local var2 = 2\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        // With comment
        luaCode =
            "local var = 1\n" +
            "function on_reload(self)\n" +
            "-- Some comment\n" +
            "end\n" +
            "local var2 = 2\n";

        expected =
            "local var = 1\n" +
            " \n" +
            "\n" +
            "\n" +
            "local var2 = 2\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        // With multiline comment
        luaCode =
            "function on_message(self)\n" +
            "--[[Some comment\n" +
            "next line]]--\n" +
            "end\n";

        expected =
            " \n" +
            "\n" +
            "\n" +
            "\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        // With _G
        luaCode =
            "function _G.final(self)\n" +
            "end\n" +
            "local var2 = 2\n";

        expected =
            " \n" +
            "\n" +
            "local var2 = 2\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        // local function
        luaCode =
            "local var = 1\n" +
            "local init = function(self)\n" +
            "\n" +
            "end\n" +
            "local var2 = 2\n";

        expected =
            "local var = 1\n" +
            "local init = function(self)\n" +
            "\n" +
            "end\n" +
            "local var2 = 2\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        // local function 2
        luaCode =
            "local var = 1\n" +
            "local function init(self)\n" +
            "\n" +
            "end\n" +
            "local var2 = 2\n";

        expected =
            "local var = 1\n" +
            "local function init(self)\n" +
            "\n" +
            "end\n" +
            "local var2 = 2\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        // not empty
        luaCode =
            "local var = 1\n" +
            "local function fixed_update(self)\n" +
            "self.var = 1\n" +
            "end\n" +
            "local var2 = 2\n";

        expected =
            "local var = 1\n" +
            "local function fixed_update(self)\n" +
            "self.var = 1\n" +
            "end\n" +
            "local var2 = 2\n";
        assertEquals(expected, LuaScanner.parse(luaCode).code());
    }

    @Test
    public void testSemicolon() {
        // Basic
        String luaCode = "do return nil end;else end;";
        String expected = "do return nil end;else end;";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        luaCode = "local tbl = {a = 1,b=2;c=3}";
        expected = "local tbl = {a = 1,b=2;c=3}";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        luaCode = "go.property('semi1', 1);go.property('semi2', 2)";
        expected = "  ";
        assertEquals(expected, LuaScanner.parse(luaCode).code());
    }

    @Test
    public void testGoPropertyHash() {
        String luaCode = "go.property(\"hash1\", hash(\"value\"))";
        String expected = " ";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        expected = "                     hash(\"value\") ";
        assertEquals(expected, LuaScanner.parse(luaCode, true).code());

        luaCode = "go.property(\"hash2\", hash \"value\")";
        expected = "  ";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        luaCode  = "go.property(\"hash3\", hash \"value\")";
        expected = "                     hash \"value\" ";
        assertEquals(expected, LuaScanner.parse(luaCode, true).code());

        luaCode = "go.property(\"data_texture\", resource.texture(\"/builtins/assets/images/logo/logo_256.png\"))";
        expected = " ";
        assertEquals(expected, LuaScanner.parse(luaCode).code());

        expected = "                                                                                          ";
        assertEquals(expected, LuaScanner.parse(luaCode, true).code());
    }

    private static void assertCompilesToInDebug(String expected, String actual) {
        assertEquals("`" + expected + "`", "`" + LuaScanner.parse(actual, true).code() + "`");
    }

    @Test
    public void testGoPropertyWhitespace() {
        assertCompilesToInDebug(
                "             ",
                "go.property()");
        assertCompilesToInDebug(
                "                    hash('') ",
                "go.property('name', hash(''))");
        assertCompilesToInDebug(
                "                   hash('') ",
                "go.property('name',hash(''))");
        assertCompilesToInDebug(
                "                                                   ",
                "go.property('name', resource.texture('/image.png'))");
        assertCompilesToInDebug(
                "                       \nfoo()",
                "go.property('name', 1) -- comment\nfoo()");

        assertCompilesToInDebug(
                "                                                             ",
                "go.property('name1', 1) --[[comment]] go.property('name2', 2)");
        assertCompilesToInDebug(
                "                   \n                    ",
                "go.property('name',\n            123456) ");
        assertCompilesToInDebug(
                "do\n                          \nend",
                "do\n    go.property('name', 1)\nend");
        assertCompilesToInDebug(
                "              ",
                "go.property();");
        assertCompilesToInDebug(
                "             \n ",
                "go.property()\n;");
        assertCompilesToInDebug(
                "               ",
                "go.property(); -- comment");
        assertCompilesToInDebug(
                "             \n  ",
                "go.property()\n; -- comment");
        assertCompilesToInDebug(
                "                                                     ",
                "go.property('name;', resource.texture('/image.png'));");
        assertCompilesToInDebug(
                "                    \n                     ",
                "go.property('name;',\n            123456); -- comment");
    }

    @Test
    public void testGoPropertyNesting() {

        var properties = LuaScanner.parse("go.property('top-level', 1)\nfunction init() go.property('nested', 2) end").properties();
        assertEquals(2, properties.size());
        assertPropertyStatus(properties, "top-level", Status.OK, 0);
        assertPropertyStatus(properties, "nested", Status.INVALID_LOCATION, 1);

        // ret fn
        properties = LuaScanner.parse("return function() go.property('ret', 1) end").properties();
        assertEquals(1, properties.size());
        assertPropertyStatus(properties, "ret", Status.INVALID_LOCATION, 0);

        // ret
        properties = LuaScanner.parse("return go.property('ret', 1)").properties();
        assertEquals(1, properties.size());
        assertPropertyStatus(properties, "ret", Status.INVALID_LOCATION, 0);

        // do
        properties = LuaScanner.parse("do go.property('do', 1) end").properties();
        assertEquals(1, properties.size());
        assertPropertyStatus(properties, "do", Status.INVALID_LOCATION, 0);

        // while
        properties = LuaScanner.parse("while false do go.property('while', 1) end").properties();
        assertEquals(1, properties.size());
        assertPropertyStatus(properties, "while", Status.INVALID_LOCATION, 0);

        // nested function call
        properties = LuaScanner.parse("print(go.property('printed', 1))").properties();
        assertEquals(1, properties.size());
        assertPropertyStatus(properties, "printed", Status.INVALID_LOCATION, 0);

        // index
        properties = LuaScanner.parse("foo[go.property('index', 1)] = 1").properties();
        assertEquals(1, properties.size());
        assertPropertyStatus(properties, "index", Status.INVALID_LOCATION, 0);

        // invalid syntax
        properties = LuaScanner.parse("a,b,c\ngo.property('var', 1)").properties();
        assertEquals(0, properties.size());

        // if
        properties = LuaScanner.parse("if go.property('enabled', true) then end").properties();
        assertEquals(1, properties.size());
        assertPropertyStatus(properties, "enabled", Status.INVALID_LOCATION, 0);
    }

    @Test
    public void testErrorMessages() {
        var errors = LuaScanner.parse("go.property)").errors();
        assertEquals(1, errors.size());
        assertEquals("extraneous input ')' expecting <EOF>", errors.get(0).message());

        errors = LuaScanner.parse("local max_speed = 60|= <!ed\\n\\tend\\nend+-!\\n").errors();
        assertEquals(8, errors.size());

        errors = LuaScanner.parse("go.property('foo', vmath.vector3(1a, 2, 3))").errors();
        assertEquals(3, errors.size());
        assertEquals("missing ')' at '('", errors.get(0).message());
        assertEquals("mismatched input '2' expecting {'(', NAME}", errors.get(1).message());
        assertEquals("mismatched input '3' expecting {'(', NAME}", errors.get(2).message());

        errors = LuaScanner.parse("go.property('local', resource.atlas(atlas_path))").errors();
        assertEquals(1, errors.size());
        assertEquals("expected a string literal resource argument", errors.get(0).message());

        errors = LuaScanner.parse("go.property('vec', vmath.vector3(1, 2, 3, 4))").errors();
        assertEquals(1, errors.size());
        assertEquals("wrong number of numeric arguments", errors.get(0).message());
    }
}
