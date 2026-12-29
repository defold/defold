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

import com.dynamo.bob.Project;
import com.dynamo.bob.Task;
import com.dynamo.input.proto.Input.Gamepad;
import com.dynamo.input.proto.Input.GamepadMapEntry;
import com.dynamo.input.proto.Input.GamepadMapLayout;
import com.dynamo.input.proto.Input.GamepadMapRuntime;
import com.dynamo.input.proto.Input.GamepadMapsRuntime;
import com.dynamo.input.proto.Input.GamepadModifier;
import com.dynamo.input.proto.Input.GamepadType;
import org.junit.Test;

import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNotEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotSame;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class GamepadConverterTest extends AbstractProtoBuilderTest {

    @Test
    public void testNormalizePlatform() throws Exception {
        assertEquals("ios", GamepadConverter.normalizePlatform("arm64-ios"));
        assertEquals("ios", GamepadConverter.normalizePlatform("arm64_sim-ios"));
        assertEquals("macos", GamepadConverter.normalizePlatform("arm64-macos"));
        assertEquals("android", GamepadConverter.normalizePlatform("arm64-android"));
        assertEquals("web", GamepadConverter.normalizePlatform("wasm_pthread-web"));
    }

    @Test
    public void testConvertSdlMappingToGamepadMapsRuntime() throws Exception {
        String sdl = "03000000000000000000000000000000,Ignored Pad,a:b0,platform:Windows,\n"
                + "03000000000000000000000000000001,Test Pad,a:b0,b:b1,x:b2,y:b3,back:b8,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,leftshoulder:b4,leftstick:b10,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b11,righttrigger:b7,rightx:a3,righty:a4,start:b9,platform:Mac OS X,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-macos"));

        assertEquals(1, maps.getMappingsCount());
        GamepadMapRuntime driver = maps.getMappings(0);
        assertEquals("Test Pad", driver.getDevice());
        assertFalse(driver.hasDeadZone());
        assertMappingGuid(driver, "03000000000000000000000000000001");
        assertEquals("03000000000000000000000000000001,Test Pad,a:b0,b:b1,x:b2,y:b3,back:b8,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,leftshoulder:b4,leftstick:b10,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b11,righttrigger:b7,rightx:a3,righty:a4,start:b9,platform:Mac OS X,", driver.getRawMapping());

        GamepadMapEntry a = find(driver, Gamepad.GAMEPAD_RPAD_DOWN);
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, a.getType());
        assertEquals(0, a.getIndex());

        GamepadMapEntry left = find(driver, Gamepad.GAMEPAD_LSTICK_LEFT);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, left.getType());
        assertEquals(0, left.getIndex());
        assertHasModifier(left, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertHasModifier(left, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);

        GamepadMapEntry right = find(driver, Gamepad.GAMEPAD_LSTICK_RIGHT);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, right.getType());
        assertEquals(0, right.getIndex());
        assertHasModifier(right, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);

        GamepadMapEntry trigger = find(driver, Gamepad.GAMEPAD_LTRIGGER);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, trigger.getType());
        assertEquals(2, trigger.getIndex());
        assertHasModifier(trigger, GamepadModifier.GAMEPAD_MODIFIER_SCALE);

        GamepadMapEntry dpadUp = find(driver, Gamepad.GAMEPAD_LPAD_UP);
        assertEquals(GamepadType.GAMEPAD_TYPE_HAT, dpadUp.getType());
        assertEquals(0, dpadUp.getIndex());
        assertEquals(1, dpadUp.getHatMask());
    }

    @Test
    public void testConvertSdlXInputAliasToGamepadMapsRuntime() throws Exception {
        String sdl = "xinput,XInput Controller,a:b0,b:b1,x:b2,y:b3,back:b6,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,leftshoulder:b4,leftstick:b8,lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b9,righttrigger:a5,rightx:a3,righty:a4,start:b7,platform:Windows,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-win32"));
        GamepadMapRuntime driver = maps.getMappings(0);

        assertEquals("XInput Controller", driver.getDevice());
        assertMappingGuid(driver, "78696e70757401000000000000000000");
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
        assertEquals(0, find(driver, Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_RSTICK_LEFT).getIndex());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RSTICK_UP).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
        assertMissingInput(driver, Gamepad.GAMEPAD_GUIDE);
    }

    @Test
    public void testConvertWindowsXboxOneMappingToXInputPacketLayout() throws Exception {
        String sdl = "030000005e040000ff02000000000000,Xbox Wireless Controller,a:b0,b:b1,x:b2,y:b3,back:b6,guide:b10,start:b7,leftstick:b8,rightstick:b9,leftshoulder:b4,rightshoulder:b5,dpup:h0.1,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,leftx:a0,lefty:a1,rightx:a3,righty:a4,lefttrigger:a2,righttrigger:a5,platform:Windows,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-win32"));
        GamepadMapRuntime driver = maps.getMappings(0);

        assertEquals("Xbox Wireless Controller", driver.getDevice());
        assertMappingGuid(driver, "030000005e040000ff02000000000000");
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_RSTICK_LEFT).getIndex());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RSTICK_UP).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
        assertHasModifier(find(driver, Gamepad.GAMEPAD_RSTICK_UP), GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertHasModifier(find(driver, Gamepad.GAMEPAD_LTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_SCALE);
        assertHasModifier(find(driver, Gamepad.GAMEPAD_RTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_SCALE);

        GamepadMapEntry dpadUp = find(driver, Gamepad.GAMEPAD_LPAD_UP);
        assertEquals(GamepadType.GAMEPAD_TYPE_HAT, dpadUp.getType());
        assertEquals(0, dpadUp.getIndex());
        assertEquals(1, dpadUp.getHatMask());
        assertMissingInput(driver, Gamepad.GAMEPAD_GUIDE);
    }

    @Test
    public void testConvertWindowsXbox360SignedTriggerMappingToXInputPacketLayout() throws Exception {
        String sdl = "030000005e0400008e02000000000000,Xbox 360 Controller,a:b0,b:b1,x:b2,y:b3,back:b6,start:b7,leftstick:b8,rightstick:b9,leftshoulder:b4,rightshoulder:b5,dpup:h0.1,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,leftx:a0,lefty:a1,rightx:a3,righty:a4,lefttrigger:+a2,righttrigger:-a2,platform:Windows,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-win32"));
        GamepadMapRuntime driver = maps.getMappings(0);

        assertEquals("Xbox 360 Controller", driver.getDevice());
        assertMappingGuid(driver, "030000005e0400008e02000000000000");
        assertEquals(2, find(driver, Gamepad.GAMEPAD_RSTICK_LEFT).getIndex());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RSTICK_UP).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
        assertHasModifier(find(driver, Gamepad.GAMEPAD_LTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_SCALE);
        assertHasModifier(find(driver, Gamepad.GAMEPAD_RTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_SCALE);
    }

    // Inverting a stick on a shared-Z Xbox must keep both stick directions and unrelated button swaps.
    @Test
    public void testXbox360InvertedStickAxes() throws Exception {
        String row = "030000005e0400008e02000000000000,Xbox 360 Controller,a:b1,b:b0,lefttrigger:+a2,righttrigger:-a2,"
                + "leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,\n";
        String[] axes = { "leftx:a0", "lefty:a1", "rightx:a3", "righty:a4" };
        for (int i = 0; i < axes.length; ++i) {
            String sdl = row.replace(axes[i], axes[i] + "~");
            GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
            assertEquals(sdl, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
            assertEquals(1, find(driver, Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
            assertEquals(0, find(driver, Gamepad.GAMEPAD_RPAD_RIGHT).getIndex());
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_LTRIGGER, 4);
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RTRIGGER, 5);

            String stick = axes[i].split(":")[0];
            GamepadMapEntry negative = find(driver, Gamepad.valueOf(GamepadConverter.getDefoldInput("-" + stick)));
            GamepadMapEntry positive = find(driver, Gamepad.valueOf(GamepadConverter.getDefoldInput("+" + stick)));
            assertEquals(i, negative.getIndex());
            assertEquals(i, positive.getIndex());
            assertMissingModifier(negative, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
            assertHasModifier(positive, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
            assertHasModifier(negative, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
            assertHasModifier(positive, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
        }
    }

    // Omitting a stick axis or binding its directions separately must preserve the rest of an Xbox mapping.
    @Test
    public void testXboxPartialStickAxes() throws Exception {
        String[] pads = {
            "030000005e0400008e02000000000000,Xbox 360,lefttrigger:+a2,righttrigger:-a2,",
            "030000005e040000fd02000000000000,Xbox One,lefttrigger:a2,y:a5,righttrigger:b3,"
        };
        for (String pad : pads) {
            String row = pad + "a:b1,b:b0,leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,\n";
            GamepadMapRuntime full = parse(GamepadConverter.convertToRuntimeFormat(row, "windows")).getMappings(0);
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, full.getLayout());
            for (String axis : new String[] { "leftx:a0", "lefty:a1", "rightx:a3", "righty:a4" }) {
                String[] parts = axis.split(":");
                String minus = "-" + parts[0] + ":-" + parts[1];
                String plus = "+" + parts[0] + ":+" + parts[1];
                String sdl = row.replace(axis + ",", "") + row.replace(axis, minus) + row.replace(axis, minus + "," + plus);
                GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows"));
                Gamepad negative = Gamepad.valueOf(GamepadConverter.getDefoldInput("-" + parts[0]));
                Gamepad positive = Gamepad.valueOf(GamepadConverter.getDefoldInput("+" + parts[0]));
                assertOnlyInputsRemoved(full, maps.getMappings(0), negative, positive);
                assertOnlyInputsRemoved(full, maps.getMappings(1), positive);
                assertOnlyInputsRemoved(full, maps.getMappings(2));
            }
        }
    }

    // Conflicting stick or trigger bindings in partial recordings must keep their physical sources.
    @Test
    public void testPartialXboxHidAxes() throws Exception {
        String pad = "030000005e040000fd02000000000000,Recording,a:b1,b:b0,";
        String sdl = pad + "rightx:a2,righty:a3,platform:Windows,\n"
                + pad + "rightx:a3,lefttrigger:a4,platform:Windows,\n"
                + pad + "rightx:a3,righty:b2,platform:Windows,\n";
        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows"));
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DEVICE_FALLBACK, maps.getMappings(0).getLayout());
        assertEquals(2, find(maps.getMappings(0), Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, maps.getMappings(1).getLayout());
        assertEquals(3, find(maps.getMappings(1), Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(maps.getMappings(2), Gamepad.GAMEPAD_RSTICK_UP).getType());
    }

    private static String swapControls(String row, String first, String second) {
        return row.replace("," + first + ":", ",swap:")
                .replace("," + second + ":", "," + first + ":")
                .replace(",swap:", "," + second + ":");
    }

    private static GamepadMapRuntime windowsMapping(String row) throws Exception {
        return parse(GamepadConverter.convertToRuntimeFormat(row, "windows")).getMappings(0);
    }

    // A direction override replaces the entire previous binding, including its polarity and range.
    @Test
    public void testWindowsDirectionOverrides() throws Exception {
        String prefix = "xinput,Pad,leftx:a0,";
        String suffix = "lefttrigger:-a1,defold:xinput,platform:Windows,";
        GamepadMapRuntime split = windowsMapping(prefix + "-lefty:a2,+lefty:+a1," + suffix);
        GamepadMapRuntime override = windowsMapping(prefix + "lefty:a1,-lefty:a2," + suffix);
        assertEquals(split.getMapList(), override.getMapList());
        assertXInputTriggerAxis(override, Gamepad.GAMEPAD_LSTICK_UP, 4);

        GamepadMapRuntime original = windowsMapping(prefix + "lefty:a1," + suffix);
        GamepadMapRuntime replaced = windowsMapping(prefix + "-lefty:a2,lefty:a1," + suffix);
        assertEquals(original.getMapList(), replaced.getMapList());
        GamepadMapRuntime duplicate = windowsMapping(prefix + "y:-a1,y:a5,y:," + suffix);
        assertXInputTriggerAxis(duplicate, Gamepad.GAMEPAD_RPAD_UP, 5);
        assertEquals(4, duplicate.getMapCount());

        // The discarded sixth axis must not change how the surviving Z halves are decoded.
        String combined = prefix + "lefttrigger:+a2,righttrigger:-a2,y:b3,platform:Windows,";
        String shadowed = combined.replace("y:b3,", "y:a5,y:b3,");
        assertEquals(windowsMapping(combined).getMapList(), windowsMapping(shadowed).getMapList());
    }

    // Hardware lookup and profile lookup must ignore the same optional words without changing the saved GUID.
    @Test
    public void testWindowsProfileIdentity() throws Exception {
        for (String row : List.of(
                "030000005e0400008902000000000000,SDL,y:b4,back:b7,start:b6,defold:xinput,platform:Windows,",
                "030000005e0400008702000000000000,HID,y:b8,back:b5,start:b4,defold:xinput-hid,platform:Windows,",
                "030000005e040000fd02000000000000,Signed,a:b0,lefttrigger:+a2,righttrigger:-a2,platform:Windows,")) {
            GamepadMapRuntime original = windowsMapping(row);
            for (String words : List.of("12340000", "00000101", "12340101")) {
                String guid = "0300" + words.substring(0, 4) + row.substring(8, 24) + words.substring(4) + "0000";
                GamepadMapRuntime edit = windowsMapping(guid + row.substring(32));
                assertMappingGuid(edit, guid);
                assertOnlyInputsRemoved(original, edit);
                assertEquals(guid, original.getDirectInputButtonsList(), edit.getDirectInputButtonsList());
            }
            String raw = row.substring(0, 24) + "01017200" + row.substring(32);
            GamepadMapRuntime rawRow = windowsMapping(raw);
            assertEquals(rawRow.getLayout() == GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT
                    ? List.of(0, 1, 2, 3, 4, 5, 6, 7, 8, 9) : List.of(), rawRow.getDirectInputButtonsList());
        }
    }

    // Compact and explicit stick halves are the same inputs, including a trigger moved to Up.
    @Test
    public void testCompactStickDirections() throws Exception {
        String prefix = "030000005e0400008e02000000000000,Compact,lefttrigger:+a2,righttrigger:-a2,";
        String suffix = "platform:Windows,";
        GamepadMapRuntime expected = windowsMapping(prefix + "-lefty:-a2,+lefty:+a1," + suffix);
        assertXInputTriggerAxis(expected, Gamepad.GAMEPAD_LSTICK_UP, 5);
        for (String halves : List.of("lefty:-a2,lefty:+a1,", "lefty:+a1,lefty:-a2,", "lefty:a4,lefty:-a2,lefty:+a1,")) {
            GamepadMapRuntime row = windowsMapping(prefix + halves + suffix);
            assertEquals(expected.getLayout(), row.getLayout());
            assertEquals(expected.getMapCount(), row.getMapCount());
            for (GamepadMapEntry entry : expected.getMapList()) {
                assertEquals(halves, entry, find(row, entry.getInput()));
            }
        }
    }

    // Compact axes keep their logical destination when a tilde reverses their source.
    @Test
    public void testCompactAxisInversion() throws Exception {
        for (String layout : List.of("directinput", "xinput", "xinput-hid")) {
            for (String axis : List.of("leftx", "lefty", "rightx", "righty")) {
                for (String sign : List.of("-", "+")) {
                    String prefix = "030000005e040000ff02000000000000,Axis,";
                    String field = axis + ":" + sign + "a1~,defold:" + layout + ",platform:Windows,";
                    assertOnlyInputsRemoved(windowsMapping(prefix + sign + field), windowsMapping(prefix + field));
                }
            }
        }
    }

    // Pre-marker compact inversion selected the destination after applying the tilde, before later overrides.
    @Test
    public void testLegacyCompactAxisInversion() throws Exception {
        String prefix = "03000000341200009756000000000000,Compact,";
        String suffix = "righttrigger:a5,platform:Windows,";
        for (String axis : List.of("leftx", "lefty", "rightx", "righty")) {
            for (String sign : List.of("-", "+")) {
                String direction = (sign.equals("+") ? "-" : "+") + axis;
                String replacement = direction + ":+a1,";
                String row = prefix + axis + ":" + sign + "a4~," + replacement + suffix;
                GamepadMapRuntime expected = windowsMapping(prefix + replacement + suffix);
                assertEquals(row, expected.getMapList(), windowsMapping(row).getMapList());
                assertEquals(row, expected.getLayout(), windowsMapping(row).getLayout());
            }
        }
    }

    // XInput cannot report the Guide source, but can deliver another source to the Guide action.
    @Test
    public void testWindowsGuideSource() throws Exception {
        String prefix = "030000005e040000ff02000000000000,Guide,";
        for (String marker : List.of("", "defold:xinput,", "defold:xinput-hid,")) {
            String suffix = marker + "platform:Windows,";
            assertEquals(0, find(windowsMapping(prefix + "guide:b0," + suffix), Gamepad.GAMEPAD_GUIDE).getIndex());
            assertEquals(GamepadType.GAMEPAD_TYPE_HAT, find(windowsMapping(prefix + "guide:h0.1," + suffix), Gamepad.GAMEPAD_GUIDE).getType());
            GamepadMapRuntime swap = windowsMapping(prefix + "guide:b3,y:b10," + suffix);
            assertEquals(3, find(swap, Gamepad.GAMEPAD_GUIDE).getIndex());
            assertMissingInput(swap, Gamepad.GAMEPAD_RPAD_UP);
            assertMissingInput(windowsMapping(prefix + "guide:b10," + suffix), Gamepad.GAMEPAD_GUIDE);
        }
        assertEquals(10, find(windowsMapping(prefix + "guide:b10,defold:directinput,platform:Windows,"), Gamepad.GAMEPAD_GUIDE).getIndex());
    }

    // A name ending in 'r' can occupy the same bytes as the Raw Input driver tag. Keep all physical buttons.
    @Test
    public void testDirectInputGuidWithRawInputSuffix() throws Exception {
        for (String guid : List.of(
                "05000000555342204164617074657200", // USB Adapter
                "05000000555342204164617074656400", // USB Adapted
                "03000000555342204164617074657200", // Name in place of hardware IDs
                "0300000000000000ea02000000007200", // No vendor
                "030000005e0400000000000000007200")) { // No product
            GamepadMapRuntime row = windowsMapping(guid + ",Adapter,a:b10,b:b11,platform:Windows,");
            assertMappingGuid(row, guid);
            assertEquals(guid, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, row.getLayout());
            assertEquals(10, find(row, Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
            assertEquals(11, find(row, Gamepad.GAMEPAD_RPAD_RIGHT).getIndex());
        }
    }

    // dev's gdc wrote unmarked HID buttons with the same GUID as SDL. Rebuilding must keep their physical indices.
    @Test
    public void testUnmarkedRawInputGdcRecording() throws Exception {
        String prefix = "0300938d5e040000ea02000000007200,Xbox One S Controller,";
        String buttons = "back:b4,start:b5,leftstick:b6,rightstick:b7,leftshoulder:b8,rightshoulder:b9,";
        String axes = "rightx:a2,righty:a3,lefttrigger:a4,righttrigger:a5,";
        for (String controls : List.of(buttons + axes, "back:b6,", "y:a5,righttrigger:b3,", "crc:8d93," + buttons)) {
            String row = prefix + controls + "platform:Windows,";
            GamepadMapRuntime legacy = windowsMapping(row);
            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, legacy.getLayout());
            assertOnlyInputsRemoved(windowsMapping(row + "defold:xinput-hid,"), legacy);
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, windowsMapping(row + "defold:rawinput,").getLayout());
        }
    }

    // GLFW and the native backend encode an XInput subtype when hardware IDs are unavailable.
    // Only the generic gamepad (01) had a special conversion in older Bob versions.
    @Test
    public void testGdcXInputSubtypes() throws Exception {
        String controls = ",Wheel,back:b6,righty:a3,righttrigger:a5,platform:Windows,";
        for (String subtype : List.of("00", "02", "03", "04", "05", "06", "08", "0b", "ff")) {
            String guid = "78696e707574" + subtype + "000000000000000000";
            GamepadMapRuntime row = windowsMapping(guid + controls);
            assertMappingGuid(row, guid);
            assertEquals(guid, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, row.getLayout());
            assertEquals(6, find(row, Gamepad.GAMEPAD_BACK).getIndex());
            assertEquals(3, find(row, Gamepad.GAMEPAD_RSTICK_DOWN).getIndex());
            assertXInputTriggerAxis(row, Gamepad.GAMEPAD_RTRIGGER, 5);
        }
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT,
                windowsMapping("78696e70757402000000000000000001" + controls).getLayout());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT,
                windowsMapping("78696e70757401000000000000000000" + controls).getLayout());
    }

    // Explicit SDL Raw Input uses XInput buttons and physical axes, including sparse and remapped exports.
    @Test
    public void testWindowsRawInputSources() throws Exception {
        String guid = "0300938d5e040000ea02000000007200";
        String row = guid + ",Xbox One S Controller,crc:8d93,defold:rawinput,platform:Windows,back:b6,guide:b10,leftshoulder:b4,"
                + "lefttrigger:a4,righttrigger:a5,rightx:a2,righty:a3,y:b3,";
        GamepadMapRuntime original = windowsMapping(row);
        assertMappingGuid(original, guid);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, original.getLayout());
        assertEquals(6, find(original, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(4, find(original, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertMissingInput(original, Gamepad.GAMEPAD_GUIDE);
        assertEquals(2, find(original, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(3, find(original, Gamepad.GAMEPAD_RSTICK_DOWN).getIndex());
        assertXInputTriggerAxis(original, Gamepad.GAMEPAD_LTRIGGER, 4);
        assertXInputTriggerAxis(original, Gamepad.GAMEPAD_RTRIGGER, 5);

        String sparse = ",Pad,y:a5,righttrigger:b3,platform:Windows,";
        GamepadMapRuntime swapped = windowsMapping("030000006d0400001dc2000000007200" + sparse + "defold:rawinput,");
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, swapped.getLayout());
        assertXInputTriggerAxis(swapped, Gamepad.GAMEPAD_RPAD_UP, 5);
        assertEquals(3, find(swapped, Gamepad.GAMEPAD_RTRIGGER).getIndex());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, windowsMapping(guid + sparse + "defold:xinput-hid,").getLayout());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, windowsMapping(guid + sparse + "defold:directinput,").getLayout());
    }

    // Changing the action on any XInput source must preserve its index, direction, range and hat mask.
    @Test
    public void testXInputSourcePermutations() throws Exception {
        String row = "030000005e040000fd02000000000000,Xbox One,a:b0,b:b1,x:b2,y:b3,leftshoulder:b4,rightshoulder:b5,"
                + "back:b6,start:b7,leftstick:b8,rightstick:b9,dpup:h0.1,dpright:h0.2,dpdown:h0.4,dpleft:h0.8,"
                + "-leftx:-a0,+leftx:+a0,-lefty:-a1,+lefty:+a1,-rightx:-a3,+rightx:+a3,-righty:-a4,+righty:+a4,"
                + "lefttrigger:a2,righttrigger:a5,platform:Windows,";
        checkSourcePermutations(row);
        checkSourcePermutations(row.replace("fd02", "8e02").replace("lefttrigger:a2,righttrigger:a5", "lefttrigger:+a2,righttrigger:-a2"));
        checkSourcePermutations(row.replace("5e040000fd02", "6d0400001dc2"));
        String raw = row.replace("a3", "a2").replace("a4", "a3").replace("lefttrigger:a2", "lefttrigger:a4");
        String rawGuid = "0300938d5e040000ea02000000007200";
        checkSourcePermutations(rawGuid + raw.substring(32).replace("platform:", "defold:rawinput,platform:"));
        String recorded = raw.replace("leftshoulder:b4,rightshoulder:b5,back:b6,start:b7,leftstick:b8,rightstick:b9",
                "leftshoulder:b8,rightshoulder:b9,back:b4,start:b5,leftstick:b6,rightstick:b7");
        checkSourcePermutations(rawGuid + recorded.substring(32));
        checkSourcePermutations(recorded.replace("platform:", "defold:xinput-hid,platform:"));
        checkSourcePermutations(recorded.replace("platform:", "defold:hid,platform:"));
        checkSourcePermutations(row.replace("lefttrigger:a2,righttrigger:a5,", "lefttrigger:+a2,righttrigger:-a2,defold:directinput,"));
    }

    // Remapping a stick and a trigger cannot move a device's shared physical axis to Z.
    @Test
    public void testDirectInputPhysicalTriggerPermutations() throws Exception {
        String left = "a:b0,b:b1,-leftx:-a0,+leftx:+a0,-lefty:-a1,+lefty:+a1,";
        String suffix = "defold:directinput,platform:Windows,";
        checkSourcePermutations("03000000341a00000208000000000000,Speedlink 6555," + left
                + "-rightx:-a3,+rightx:+a3,-righty:-a2,+righty:+a2,lefttrigger:-a4,righttrigger:+a4," + suffix);
        checkSourcePermutations("03000000a306000022f6000000000000,Cyborg V.3 Rumble," + left
                + "-rightx:-a2,+rightx:+a2,-righty:-a4,+righty:+a4,lefttrigger:+a3,righttrigger:-a3," + suffix);
    }

    private static void checkSourcePermutations(String row) throws Exception {
        GamepadMapRuntime original = windowsMapping(row);
        String[] fields = row.split(",(?:defold|platform):")[0].split(",");
        for (int i = 2; i < fields.length; ++i) {
            String first = fields[i].split(":")[0];
            Gamepad a = Gamepad.valueOf(GamepadConverter.getDefoldInput(first));
            String part = "," + fields[i] + ",";
            assertOnlyInputsRemoved(original, windowsMapping(row.replace(part, ",")), a);
            for (String edit : List.of(row.replace(part, "," + first + ":b11" + part),
                    row.replace(part, "," + first + ":a4" + part), row.replace(part, ",") + fields[i] + ",")) {
                GamepadMapRuntime changed = windowsMapping(edit);
                assertEquals(edit, original.getLayout(), changed.getLayout());
                assertEquals(edit, original.getMapCount(), changed.getMapCount());
                assertEquals(edit, original.getDirectInputButtonsList(), changed.getDirectInputButtonsList());
                for (GamepadMapEntry entry : original.getMapList()) {
                    assertEquals(edit, entry, find(changed, entry.getInput()));
                }
            }
            for (int j = i + 1; j < fields.length; ++j) {
                String second = fields[j].split(":")[0];
                Gamepad b = Gamepad.valueOf(GamepadConverter.getDefoldInput(second));
                String edited = swapControls(row, first, second);
                GamepadMapRuntime actual = windowsMapping(edited);
                assertEquals(edited, original.getLayout(), actual.getLayout());
                assertEquals(edited, original.getMapCount(), actual.getMapCount());
                for (GamepadMapEntry entry : original.getMapList()) {
                    Gamepad input = entry.getInput();
                    Gamepad moved = input == a ? b : input == b ? a : input;
                    assertEquals(edited, entry.toBuilder().setInput(moved).build(), find(actual, moved));
                }
            }
        }
    }

    // A single pair in HID order can also be the result of remapping both shoulders in an SDL row.
    @Test
    public void testXInputShoulderPairSwaps() throws Exception {
        for (String pad : new String[] {
            "030000005e0400008e02000000000000,Xbox 360,lefttrigger:+a2,righttrigger:-a2,",
            "030000005e040000fd02000000000000,Xbox One,lefttrigger:a2,righttrigger:a5,"
        }) {
            String row = pad + "back:b6,start:b7,leftstick:b8,rightstick:b9,leftshoulder:b4,rightshoulder:b5,"
                    + "leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,";
            GamepadMapRuntime menu = windowsMapping(swapControls(swapControls(row, "back", "leftshoulder"), "start", "rightshoulder"));
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, menu.getLayout());
            assertEquals(4, find(menu, Gamepad.GAMEPAD_BACK).getIndex());
            assertEquals(7, find(menu, Gamepad.GAMEPAD_RSHOULDER).getIndex());
            GamepadMapRuntime clicks = windowsMapping(swapControls(swapControls(row, "leftstick", "leftshoulder"), "rightstick", "rightshoulder"));
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, clicks.getLayout());
            assertEquals(4, find(clicks, Gamepad.GAMEPAD_LSTICK_CLICK).getIndex());
            assertEquals(9, find(clicks, Gamepad.GAMEPAD_RSHOULDER).getIndex());
        }
    }

    // Rotating Y, LT and RT must not duplicate LT, and unbinding a trigger must keep the other assignments.
    @Test
    public void testIndependentTriggerSources() throws Exception {
        for (String guid : new String[] { "030000006d0400001dc2000000000000", "030000005e040000fd02000000000000" }) {
            String row = guid + ",Pad,leftx:a0,lefty:a1,rightx:a3,righty:a4,y:a5,lefttrigger:a2,righttrigger:b3,platform:Windows,";
            GamepadMapRuntime swapped = windowsMapping(row);
            GamepadMapRuntime cycle = windowsMapping(swapControls(row, "lefttrigger", "y"));
            assertEquals(swapped.getLayout(), cycle.getLayout());
            int leftAxis = guid.startsWith("030000006d04") ? 2 : 4;
            assertXInputTriggerAxis(cycle, Gamepad.GAMEPAD_RPAD_UP, leftAxis);
            assertXInputTriggerAxis(cycle, Gamepad.GAMEPAD_LTRIGGER, 5);
            assertEquals(3, find(cycle, Gamepad.GAMEPAD_RTRIGGER).getIndex());
            assertOnlyInputsRemoved(swapped, windowsMapping(row.replace("lefttrigger:a2,", "")), Gamepad.GAMEPAD_LTRIGGER);
            assertOnlyInputsRemoved(cycle, windowsMapping(cycle.getRawMapping().replace("lefttrigger:a5,", "")), Gamepad.GAMEPAD_LTRIGGER);
        }
    }

    // Whole stick bindings follow the physical axis, including its inversion, even with shared-Z triggers.
    @Test
    public void testXInputStickPermutations() throws Exception {
        String row = "030000005e0400008e02000000000000,Xbox 360,lefttrigger:+a2,righttrigger:-a2,"
                + "leftx:a3,lefty:a4~,rightx:a0,righty:a1,platform:Windows,";
        GamepadMapRuntime swapped = windowsMapping(row);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, swapped.getLayout());
        assertEquals(2, find(swapped, Gamepad.GAMEPAD_LSTICK_RIGHT).getIndex());
        assertEquals(3, find(swapped, Gamepad.GAMEPAD_LSTICK_UP).getIndex());
        assertHasModifier(find(swapped, Gamepad.GAMEPAD_LSTICK_DOWN), GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertEquals(0, find(swapped, Gamepad.GAMEPAD_RSTICK_LEFT).getIndex());
        assertEquals(1, find(swapped, Gamepad.GAMEPAD_RSTICK_DOWN).getIndex());
        assertXInputTriggerAxis(swapped, Gamepad.GAMEPAD_LTRIGGER, 4);
        assertXInputTriggerAxis(swapped, Gamepad.GAMEPAD_RTRIGGER, 5);
    }

    // The same buttons can describe an old HID recording or an SDL remap. A marker resolves that ambiguity.
    @Test
    public void testExplicitWindowsLayout() throws Exception {
        String row = "030000005e040000fd02000000000000,Pad,back:b4,start:b5,leftstick:b6,rightstick:b7,"
                + "leftshoulder:b8,rightshoulder:b9,rightx:a3,righty:a4,lefttrigger:a2,righttrigger:a5,";
        GamepadMapRuntime untagged = windowsMapping(row + "platform:Windows,");
        GamepadMapRuntime recorded = windowsMapping(row + "defold:hid,platform:Windows,");
        GamepadMapRuntime remapped = windowsMapping(row + "defold:xinput,platform:Windows,");
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_SDL_HID, untagged.getLayout());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, recorded.getLayout());
        assertEquals(untagged.getMapList(), recorded.getMapList());
        assertEquals(3, find(recorded, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, remapped.getLayout());
        assertEquals(2, find(remapped, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(4, find(remapped, Gamepad.GAMEPAD_BACK).getIndex());
        assertXInputTriggerAxis(remapped, Gamepad.GAMEPAD_LTRIGGER, 4);
    }

    // Swapping a stick direction with a shared trigger must preserve both halves of each axis.
    @Test
    public void testSharedTriggerStickDirectionSwap() throws Exception {
        String row = "030000005e0400008e02000000000000,Pad,-lefty:-a1,+lefty:+a1,rightx:a3,righty:a4,"
                + "lefttrigger:+a2,righttrigger:-a2,platform:Windows,";
        GamepadMapRuntime swapped = windowsMapping(swapControls(row, "lefttrigger", "-lefty"));
        assertXInputTriggerAxis(swapped, Gamepad.GAMEPAD_LSTICK_UP, 4);
        assertXInputTriggerAxis(swapped, Gamepad.GAMEPAD_RTRIGGER, 5);
        GamepadMapEntry left = find(swapped, Gamepad.GAMEPAD_LTRIGGER);
        assertEquals(1, left.getIndex());
        assertHasModifier(left, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertHasModifier(left, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
        assertEquals(1, find(swapped, Gamepad.GAMEPAD_LSTICK_DOWN).getIndex());
    }

    // Moving both shared triggers to either stick leaves the physical axes unchanged.
    @Test
    public void testBothSharedTriggersOnStick() throws Exception {
        String row = "030000005e0400008e02000000000000,Shared trigger swap,a:b1,b:b0,back:b6,start:b7,"
                + "leftx:a0,lefty:a1,rightx:a3,righty:a4,lefttrigger:+a2,righttrigger:-a2,platform:Windows,";
        for (String axis : List.of("leftx:a0", "lefty:a1", "rightx:a3", "righty:a4")) {
            String[] parts = axis.split(":");
            String stick = parts[0];
            String split = row.replace(axis, "-" + stick + ":-" + parts[1] + ",+" + stick + ":+" + parts[1]);
            String swapped = swapControls(swapControls(split, "lefttrigger", "-" + stick), "righttrigger", "+" + stick);
            GamepadMapRuntime map = windowsMapping(swapped);
            assertEquals(swapped, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, map.getLayout());
            assertXInputTriggerAxis(map, Gamepad.valueOf(GamepadConverter.getDefoldInput("-" + stick)), 4);
            assertXInputTriggerAxis(map, Gamepad.valueOf(GamepadConverter.getDefoldInput("+" + stick)), 5);
            assertEquals(0, find(map, Gamepad.GAMEPAD_RPAD_RIGHT).getIndex());
        }
    }

    // A button, hat or skipped direction must preserve the SDL stick after swapping both shared triggers with left X.
    @Test
    public void testSharedTriggersWithPartialRightY() throws Exception {
        String pad = "030000005e0400008e02000000000000,Shared trigger swap,back:b6,start:b7,"
                + "-leftx:+a2,+leftx:-a2,lefty:a1,lefttrigger:-a0,righttrigger:+a0,";
        for (String x : List.of("rightx:a3", "+rightx:+a3", "-rightx:b1,+rightx:+a3", "+rightx:h0.2,-rightx:-a3")) {
            for (String y : List.of("+righty:+a4", "-righty:-a4", "+righty:+a4,-righty:b2", "-righty:h0.1,+righty:+a4",
                    "-righty:-a4,+righty:b2", "+righty:h0.4,-righty:-a4")) {
                String row = pad + x + "," + y + ",platform:Windows,";
                GamepadMapRuntime map = windowsMapping(row);
                assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, map.getLayout());
                assertXInputTriggerAxis(map, Gamepad.GAMEPAD_LSTICK_LEFT, 4);
                assertXInputTriggerAxis(map, Gamepad.GAMEPAD_LSTICK_RIGHT, 5);
                assertEquals(0, find(map, Gamepad.GAMEPAD_LTRIGGER).getIndex());
                assertEquals(0, find(map, Gamepad.GAMEPAD_RTRIGGER).getIndex());
                assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_SHARED_Z,
                        windowsMapping(row + "defold:directinput,").getLayout());
            }
        }
        // A second analog source on either axis contradicts the SDL stick.
        for (String conflict : List.of("-rightx:-a1", "-righty:-a1")) {
            String row = pad + "+rightx:+a3,+righty:+a4," + conflict + ",platform:Windows,";
            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, windowsMapping(row).getLayout());
        }
    }

    // Old and explicitly tagged gdc recordings keep a Back/Start swap, even for the generic XInput GUID.
    @Test
    public void testRecordedWindowsButtonAssignments() throws Exception {
        String buttons = "back:b5,start:b4,leftstick:b6,rightstick:b7,leftshoulder:b8,rightshoulder:b9,";
        String sdl = "030000005e0400008e02000000000000,Old recording," + buttons + "platform:Windows,\n"
                + "78696e70757401000000000000000000,Generic recording," + buttons + "platform:Windows,\n"
                + "030000005e040000d102000000000000,Recording," + buttons
                + "a:b0,b:b1,leftx:a0,lefty:a1,rightx:a3,righty:a4,defold:hid,platform:Windows,\n";
        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-win32"));
        assertEquals(3, maps.getMappingsCount());
        for (GamepadMapRuntime driver : maps.getMappingsList()) {
            assertNotEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
            assertEquals(5, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
            assertEquals(4, find(driver, Gamepad.GAMEPAD_START).getIndex());
            assertEquals(8, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        }
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, maps.getMappings(2).getLayout());
        assertEquals(3, find(maps.getMappings(2), Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
    }

    // A lone RT on a5 cannot distinguish SDL axes from a GDC recording that skipped RX and LT.
    @Test
    public void testPartialXboxRecording() throws Exception {
        String row = "030000005e0400008e02000000000000,Xbox,back:b4,start:b5,leftstick:b6,rightstick:b7,"
                + "leftshoulder:b8,rightshoulder:b9,leftx:a0,lefty:a1,righty:a3,righttrigger:a5,platform:Windows,";
        GamepadMapRuntime map = windowsMapping(row);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, map.getLayout());
        assertEquals(3, find(map, Gamepad.GAMEPAD_RSTICK_DOWN).getIndex());
        assertXInputTriggerAxis(map, Gamepad.GAMEPAD_RTRIGGER, 5);
        String axes = "030000005e0400008e02000000000000,Xbox,righty:a3,righttrigger:a5,platform:Windows,";
        for (String stick : List.of("righty:a3", "+righty:+a3", "-righty:-a3", "righty:+a3", "righty:-a3")) {
            GamepadMapRuntime partial = windowsMapping(axes.replace("righty:a3", stick));
            assertEquals(stick, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, partial.getLayout());
            assertEquals(stick, 3, find(partial, stick.contains("-") ? Gamepad.GAMEPAD_RSTICK_UP : Gamepad.GAMEPAD_RSTICK_DOWN).getIndex());
        }
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_SDL_HID,
                windowsMapping(row.replace("righty:a3", "rightx:a3,righty:a4,lefttrigger:a2")).getLayout());
    }

    // A partial HID recording still identifies right Y if RT was skipped and its opposite direction is digital.
    @Test
    public void testPartialRightYWithoutTrigger() throws Exception {
        String pad = "030000005e040000dd02000000000000,Recording,back:b5,start:b4,+righty:+a3,";
        for (String opposite : List.of("", "-righty:b2,", "-righty:h0.1,")) {
            String row = pad + opposite + "platform:Windows,";
            GamepadMapRuntime mapping = windowsMapping(row);
            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, mapping.getLayout());
            assertEquals(row, windowsMapping(row + "defold:xinput-hid,").getMapList(), mapping.getMapList());
        }
        assertNotEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT,
                windowsMapping(pad + "-righty:-a1,platform:Windows,").getLayout());
    }

    // Swapping buttons in a partial GDC recording must leave the stick and every other action in HID order.
    @Test
    public void testPartialXboxButtonSwaps() throws Exception {
        String[] buttons = { "back", "start", "leftstick", "rightstick", "leftshoulder", "rightshoulder" };
        String pad = "030000005e0400008e02000000000000,Xbox,back:b4,start:b5,leftstick:b6,rightstick:b7,"
                + "leftshoulder:b8,rightshoulder:b9,leftx:a0,lefty:a1,";
        for (String stick : List.of("righty:a3", "+righty:+a3", "-righty:-a3", "rightx:a2", "+rightx:+a2", "-rightx:-a2")) {
            for (int i = 0; i < buttons.length; ++i) {
                for (int j = i + 1; j < buttons.length; ++j) {
                    String row = swapControls(pad, buttons[i], buttons[j]) + stick + ",righttrigger:a5,platform:Windows,";
                    GamepadMapRuntime recorded = windowsMapping(row + "defold:xinput-hid,");
                    GamepadMapRuntime inferred = windowsMapping(row);
                    GamepadMapLayout expected = stick.contains("rightx") ? GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID
                            : GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT;
                    assertEquals(row, expected, inferred.getLayout());
                    assertEquals(row, recorded.getMapList(), inferred.getMapList());
                    assertEquals(row, recorded.getDirectInputButtonsList(), inferred.getDirectInputButtonsList());
                }
            }
        }
    }

    // Omitting the last stick axis must preserve all six recorded button indices, including untouched actions.
    @Test
    public void testXboxButtonOrderWithoutRightStick() throws Exception {
        String[] buttons = { "back", "start", "leftstick", "rightstick", "leftshoulder", "rightshoulder" };
        String pad = "030000005e0400008e02000000000000,Xbox,back:b4,start:b5,leftstick:b6,rightstick:b7,"
                + "leftshoulder:b8,rightshoulder:b9,leftx:a0,lefty:a1,righttrigger:a5,platform:Windows,";
        for (int i = 0; i < buttons.length; ++i) {
            for (int j = i + 1; j < buttons.length; ++j) {
                String swap = swapControls(pad, buttons[i], buttons[j]);
                for (String row : List.of(swap, swap.replace("5e0400008e02", "341200007856"))) {
                    GamepadMapRuntime withY = windowsMapping(row + "righty:a3,");
                    GamepadMapRuntime withoutY = windowsMapping(row);
                    assertOnlyInputsRemoved(withY, withoutY, Gamepad.GAMEPAD_RSTICK_UP, Gamepad.GAMEPAD_RSTICK_DOWN);
                    assertEquals(row, withY.getDirectInputButtonsList(), withoutY.getDirectInputButtonsList());
                    assertEquals(row, windowsMapping(row + "defold:xinput-hid,").getMapList(), withoutY.getMapList());
                }
            }
        }
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, windowsMapping(pad + "defold:xinput,").getLayout());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, windowsMapping(pad + "defold:directinput,").getLayout());
        assertNotEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, windowsMapping("xinput" + pad.substring(32)).getLayout());
    }

    // A six-axis recording describes the same physical sticks after either pair is reassigned or inverted.
    @Test
    public void testUnlistedStickReassignment() throws Exception {
        String pad = "03000000341200007856000000000000,Unlisted,a:b0,b:b1,x:b2,y:b3,back:b4,start:b5,"
                + "leftstick:b6,rightstick:b7,leftshoulder:b8,rightshoulder:b9,";
        for (String sticks : List.of("leftx:a2,lefty:a3,rightx:a0,righty:a1",
                "righty:a1,rightx:a0,lefty:a2~,leftx:a3", "leftx:a3,lefty:a2,rightx:a1,righty:a0",
                "rightx:a0,righty:a1,lefty:a3,+leftx:+a2,-leftx:-a2")) {
            for (String triggers : List.of("lefttrigger:a4,righttrigger:a5", "lefttrigger:a5,righttrigger:a4")) {
                String row = pad + sticks + "," + triggers + ",platform:Windows,";
                GamepadMapRuntime map = windowsMapping(row);
                assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, map.getLayout());
                assertEquals(row, windowsMapping(row + "defold:xinput-hid,").getMapList(), map.getMapList());
                assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, windowsMapping(row + "defold:directinput,").getLayout());
                assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT,
                        windowsMapping(row.replaceAll("(left|right)trigger:a5,", "")).getLayout());
            }
        }
    }

    // Pre-marker GDC recordings can exchange sticks and skip LT. The physical Z axis stays centered.
    @Test
    public void testRecordedStickReassignment() throws Exception {
        for (String product : List.of("8e02", "dd02")) {
            String pad = "030000005e040000" + product + "000000000000,Xbox,back:b4,start:b5,";
            for (String sticks : List.of("leftx:a2,lefty:a3,rightx:a0,righty:a1",
                    "lefty:a2~,leftx:a3,righty:a1,rightx:a0", "leftx:a4,leftx:a2,rightx:a0,righty:a1,lefty:a3",
                    "righty:a1,rightx:a0,lefty:a3,+leftx:+a2,-leftx:-a2")) {
                for (String trigger : List.of("righttrigger:a5", "lefttrigger:a5")) {
                    String row = pad + sticks + "," + trigger + ",platform:Windows,";
                    GamepadMapRuntime map = windowsMapping(row);
                    assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, map.getLayout());
                    assertEquals(row, windowsMapping(row + "defold:xinput-hid,").getMapList(), map.getMapList());
                    assertEquals(row, 0, find(map, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
                }
            }
        }
    }

    // A trigger on a button or hat is a digital action, even when the analog trigger was skipped.
    @Test
    public void testRecordedDigitalTrigger() throws Exception {
        String pad = "030000005e040000dd02000000000000,Xbox,back:b4,start:b5,leftx:a0,lefty:a1,rightx:a2,righty:a3,";
        for (String trigger : List.of("lefttrigger", "righttrigger")) {
            for (String source : List.of("b6", "h0.1")) {
                String row = pad + trigger + ":" + source + ",platform:Windows,";
                GamepadMapRuntime map = windowsMapping(row);
                assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DEVICE, map.getLayout());
                Gamepad input = trigger.equals("lefttrigger") ? Gamepad.GAMEPAD_LTRIGGER : Gamepad.GAMEPAD_RTRIGGER;
                GamepadMapEntry entry = find(map, input);
                assertEquals(row, source.equals("b6") ? GamepadType.GAMEPAD_TYPE_BUTTON : GamepadType.GAMEPAD_TYPE_HAT, entry.getType());
                assertEquals(row, source.equals("b6") ? 6 : 0, entry.getIndex());
                assertEquals(row, map.getMapList(), windowsMapping(pad + trigger + ":a2," + trigger + ":" + source + ",platform:Windows,").getMapList());
            }
        }
    }

    // An older GDC recording can put a trigger on half the left stick and skip the other trigger.
    @Test
    public void testRecordedStickHalfWithSkippedTrigger() throws Exception {
        String pad = "030000005e040000dd02000000000000,Xbox,back:b4,start:b5,rightx:a2,righty:a3,";
        for (String trigger : List.of("lefttrigger", "righttrigger")) {
            for (String binding : List.of("-leftx:-a0,lefty:a1,%s:+a0,", "+lefty:+a1,leftx:a0,%s:-a1,")) {
                String row = pad + binding.formatted(trigger) + "platform:Windows,";
                GamepadMapRuntime map = windowsMapping(row);
                assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DEVICE, map.getLayout());
                assertEquals(row, windowsMapping(row + "defold:xinput-hid,").getMapList(), map.getMapList());
                assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, windowsMapping(row + "defold:directinput,").getLayout());
            }
        }
    }

    // A complete recorded axis remains a stick when triggers are skipped or the two axes trade places.
    @Test
    public void testRecordedWholeAxisWithSkippedTriggers() throws Exception {
        for (String product : List.of("8e02", "dd02")) {
            String pad = "030000005e040000" + product + "000000000000,Xbox,";
            for (String stick : List.of("rightx:a2", "rightx:a2~", "rightx:a3,righty:a2", "righty:a2,rightx:a3")) {
                for (String trigger : List.of("", "righttrigger:a5,")) {
                    String row = pad + "back:b6,start:b5,leftstick:b4,rightstick:b7,leftshoulder:b8,rightshoulder:b9,"
                            + "leftx:a0,lefty:a1," + stick + "," + trigger + "platform:Windows,";
                    GamepadMapRuntime recorded = windowsMapping(row + "defold:xinput-hid,");
                    GamepadMapRuntime inferred = windowsMapping(row);
                    assertEquals(row, trigger.isEmpty() ? GamepadMapLayout.GAMEPAD_LAYOUT_DEVICE
                            : GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, inferred.getLayout());
                    assertEquals(row, recorded.getMapList(), inferred.getMapList());
                    assertEquals(row, recorded.getDirectInputButtonsList(), inferred.getDirectInputButtonsList());
                }
            }
        }
    }

    // A partial recording still addresses the HID packet, including the alternate twelve-button order.
    @Test
    public void testPartialRecordingButtonOrder() throws Exception {
        for (String product : List.of("0202", "8702", "8902")) {
            String row = "030000005e040000" + product + "000000000000,Xbox,back:b5,start:b4,"
                    + "leftshoulder:b8,+righty:+a3,y:a5,righttrigger:b3,platform:Windows,";
            GamepadMapRuntime recorded = windowsMapping(row + "defold:xinput-hid,");
            GamepadMapRuntime inferred = windowsMapping(row);
            assertEquals(row, recorded.getMapList(), inferred.getMapList());
            assertEquals(row, recorded.getDirectInputButtonsList(), inferred.getDirectInputButtonsList());
            assertNotEquals(row, recorded.getLayout(), inferred.getLayout());
        }
    }

    // A stick direction uses the same axis whether recorded separately or as part of a pair.
    @Test
    public void testRecordedRightStickDirections() throws Exception {
        String row = "030000005e040000fd02000000000000,Xbox,rightx:a2,righty:a3,righttrigger:a5,platform:Windows,";
        GamepadMapRuntime full = windowsMapping(row);
        for (String axis : List.of("rightx:a2", "righty:a3")) {
            String[] parts = axis.split(":");
            String positive = "+" + parts[0] + ":+" + parts[1];
            String negative = "-" + parts[0] + ":-" + parts[1];
            Gamepad negativeInput = Gamepad.valueOf(GamepadConverter.getDefoldInput("-" + parts[0]));
            Gamepad positiveInput = Gamepad.valueOf(GamepadConverter.getDefoldInput("+" + parts[0]));
            assertOnlyInputsRemoved(full, windowsMapping(row.replace(axis, positive)), negativeInput);
            assertOnlyInputsRemoved(full, windowsMapping(row.replace(axis, negative)), positiveInput);
            assertOnlyInputsRemoved(full, windowsMapping(row.replace(axis, negative + "," + positive)));
        }
    }

    // Skipping Y and one side of X must not move the remaining stick direction to LT.
    @Test
    public void testRecordedRightXWithoutY() throws Exception {
        String row = "030000005e040000fd02000000000000,Xbox,rightx:a2,righttrigger:a5,platform:Windows,";
        GamepadMapRuntime full = windowsMapping(row);
        for (String x : List.of("rightx:+a2", "+rightx:+a2", "-rightx:-a2")) {
            Gamepad removed = x.startsWith("-") ? Gamepad.GAMEPAD_RSTICK_RIGHT : Gamepad.GAMEPAD_RSTICK_LEFT;
            assertOnlyInputsRemoved(full, windowsMapping(row.replace("rightx:a2", x)), removed);
        }
    }

    // GDC can bind a stick half to a face button and skip or reassign the opposite action.
    @Test
    public void testRecordedStickHalfAsButton() throws Exception {
        for (String pad : List.of("030000005e040000e302000000000000,Swapped half,",
                "030000005e0400008e02000000000000,Swapped half,back:b6,start:b7,leftshoulder:b4,rightshoulder:b5,")) {
            for (String swap : List.of("a:-a2,+rightx:+a2,", "a:+a2,-rightx:-a2,+rightx:b0,")) {
                String row = pad + swap + "righty:a3,righttrigger:a5,platform:Windows,";
                assertOnlyInputsRemoved(windowsMapping(row + "defold:xinput-hid,"), windowsMapping(row));
            }
        }
    }

    // One remapped direction on the shared trigger axis does not make the other direction a GDC stick.
    @Test
    public void testSharedTriggerOnStickDirection() throws Exception {
        String row = "030000005e0400008e02000000000000,Xbox,a:b1,b:b0,back:b6,start:b7,leftstick:b8,rightstick:b9,"
                + "leftshoulder:b4,rightshoulder:b5,leftx:a0,lefty:a1,-rightx:-a4,+rightx:+a2,righty:a3,"
                + "lefttrigger:+a4,righttrigger:-a2,platform:Windows,";
        for (String edit : List.of(row, row.replace("-rightx:-a4,+rightx:+a2", "+rightx:+a2,-rightx:-a4"),
                row.replace("-rightx:-a4,", ""))) {
            GamepadMapRuntime map = windowsMapping(edit);
            assertEquals(edit, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, map.getLayout());
            assertEquals(1, find(map, Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
            assertXInputTriggerAxis(map, Gamepad.GAMEPAD_RSTICK_RIGHT, 4);
            assertXInputTriggerAxis(map, Gamepad.GAMEPAD_RTRIGGER, 5);
            assertOnlyInputsRemoved(map, windowsMapping(edit.replace("righttrigger:-a2,", "")), Gamepad.GAMEPAD_RTRIGGER);
        }
    }

    // A physical button above the ten XInput buttons must survive a partial stick recording.
    @Test
    public void testRecordedStickWithExtraButton() throws Exception {
        String prefix = "030000006d0400001dc2000000000000,Physical,";
        String axes = "leftx:a0,lefty:a1,rightx:+a2,righty:a3,righttrigger:a5,";
        for (String controls : List.of("a:b11," + axes, axes + "a:b11,")) {
            GamepadMapRuntime map = windowsMapping(prefix + controls + "platform:Windows,");
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, map.getLayout());
            assertEquals(11, find(map, Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
        }
    }

    // A cross-group button swap on an exact six-axis recording must not enable an ambiguous fallback.
    @Test
    public void testUnlistedRecordingWithSwappedClick() throws Exception {
        String row = "03000000341200007856000000000000,Unlisted,back:b6,start:b5,leftstick:b4,rightstick:b7,"
                + "leftshoulder:b8,rightshoulder:b9,leftx:a0,lefty:a1,rightx:a2,righty:a3,lefttrigger:a4,righttrigger:a5,platform:Windows,";
        GamepadMapRuntime map = windowsMapping(row);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, map.getLayout());
        assertEquals(6, find(map, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(4, find(map, Gamepad.GAMEPAD_LSTICK_CLICK).getIndex());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT,
                windowsMapping(row.replace("platform:", "defold:directinput,platform:")).getLayout());
    }

    // A partial stick cannot change the range of an independently remapped trigger.
    @Test
    public void testPartialXboxTriggerRange() throws Exception {
        String row = "030000005e0400008e02000000000000,Xbox,back:b4,start:b5,righty:a3,righttrigger:b3,y:a5,platform:Windows,";
        GamepadMapRuntime map = windowsMapping(row);
        assertXInputTriggerAxis(map, Gamepad.GAMEPAD_RPAD_UP, 5);
        assertEquals(3, find(map, Gamepad.GAMEPAD_RSTICK_DOWN).getIndex());
    }

    // The old Xbox b10/b11 aliases still describe trigger axes if the right stick is incomplete.
    @Test
    public void testPartialXboxTriggerAliases() throws Exception {
        String row = "030000005e0400008e02000000000000,Xbox,back:b4,start:b5,righty:a3,"
                + "lefttrigger:b10,righttrigger:b11,platform:Windows,";
        GamepadMapRuntime map = windowsMapping(row);
        assertXInputTriggerAxis(map, Gamepad.GAMEPAD_LTRIGGER, 2);
        assertXInputTriggerAxis(map, Gamepad.GAMEPAD_RTRIGGER, 5);
    }

    // The five-axis driver needs HID conversion even when a recording skipped left-stick axes.
    @Test
    public void testUnlistedRecording() throws Exception {
        String pad = "03000000341200007856000000000000,Unlisted,back:b5,start:b4,leftstick:b6,rightstick:b7,"
                + "leftshoulder:b8,rightshoulder:b9,";
        for (String left : List.of("leftx:a0,lefty:a1,", "lefty:a1,", "leftx:a0,", "", "-lefty:-a1,")) {
            String row = pad + left + "rightx:a2,righty:a3,lefttrigger:a4,righttrigger:a5,platform:Windows,";
            GamepadMapRuntime map = windowsMapping(row);
            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, map.getLayout());
            assertEquals(row, 5, find(map, Gamepad.GAMEPAD_BACK).getIndex());
            assertEquals(row, 4, find(map, Gamepad.GAMEPAD_START).getIndex());
            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT,
                    windowsMapping(row.replace("platform:", "defold:directinput,platform:")).getLayout());
            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT,
                    windowsMapping(row.replace("righttrigger:a5,", "")).getLayout());
        }
    }

    // The right stick and a full sixth axis identify the HID packet even if GDC skipped LT.
    @Test
    public void testUnlistedRecordingTriggerSources() throws Exception {
        String pad = "03000000341200007856000000000000,Unlisted,back:b5,start:b4,rightx:a2,righty:a3,";
        for (String triggers : List.of("righttrigger:a5", "lefttrigger:a5", "righttrigger:a4,lefttrigger:a5", "lefttrigger:a4,righttrigger:a5")) {
            String row = pad + triggers + ",platform:Windows,";
            for (String recording : List.of(row, row.replace("righty:a3,", ""), row.replace("rightx:a2,", ""))) {
                GamepadMapRuntime inferred = windowsMapping(recording);
                assertEquals(recording, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, inferred.getLayout());
                assertEquals(recording, windowsMapping(recording + "defold:xinput-hid,").getMapList(), inferred.getMapList());
            }
            // The Cyber Gadget GameCube profile uses those same axes on a DirectInput device.
            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT,
                    windowsMapping(row.replace("341200007856", "260900008888")).getLayout());
        }
        for (String triggers : List.of("righttrigger:a4", "righttrigger:-a5", "lefttrigger:+a2,righttrigger:a5",
                "righttrigger:a5,y:b12")) {
            String row = pad + triggers + ",platform:Windows,";
            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, windowsMapping(row).getLayout());
        }
    }

    // Before driver markers GDC could skip either right-stick axis or move LT to a stick direction.
    @Test
    public void testUnlistedPartialHidRecording() throws Exception {
        String pad = "03000000341200007856000000000000,Unlisted,back:b5,start:b4,";
        for (String stick : List.of("rightx:a2", "+rightx:+a2", "-rightx:-a2", "righty:a3", "+righty:+a3", "-righty:-a3",
                "-lefty:+a4,+lefty:+a1,rightx:a2,righty:a3,lefttrigger:-a1")) {
            String row = pad + stick + ",righttrigger:a5,platform:Windows,";
            GamepadMapRuntime inferred = windowsMapping(row);
            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, inferred.getLayout());
            assertEquals(row, windowsMapping(row + "defold:xinput-hid,").getMapList(), inferred.getMapList());
            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT,
                    windowsMapping(row + "defold:directinput,").getLayout());
        }
        for (String conflict : List.of("rightx:a3,righty:a3", "rightx:a2,righty:a4", "rightx:a2,lefttrigger:-a2",
                "rightx:a2,y:b12", "righty:a3,leftx:a2", "righty:a3,lefty:a4", "righty:a3,lefttrigger:-a4")) {
            String row = pad + conflict + ",righttrigger:a5,platform:Windows,";
            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, windowsMapping(row).getLayout());
        }
    }

    // A positive trigger endpoint on one stick direction keeps the recorded layout, independent of order.
    @Test
    public void testRecordedEndpointDirection() throws Exception {
        for (String id : List.of("030000005e040000dd02000000000000", "03000000341200009556000000000000")) {
            for (String source : List.of("+a4", "a4", "+a5")) {
                for (String axes : List.of("-rightx:" + source + ",+rightx:+a2", "+rightx:+a2,-rightx:" + source)) {
                    String row = id + ",Endpoint,back:b5,start:b4," + axes + ",righty:a3,righttrigger:a5,platform:Windows,";
                    GamepadMapRuntime expected = windowsMapping(row + "defold:xinput-hid,");
                    assertEquals(row, expected.getMapList(), windowsMapping(row).getMapList());
                    assertEquals(row, windowsMapping(row).getMapList(), windowsMapping(row.replace("+a4", "-a4~").replace("+a5", "-a5~")).getMapList());
                }
            }
        }
    }

    // Neutral digital halves cannot hide the complete surviving right stick when selecting a hardware fallback.
    @Test
    public void testRecordedDigitalDirectionFallback() throws Exception {
        for (String binding : List.of("b2", "h0.1")) {
            for (String axes : List.of("-rightx:" + binding + ",+rightx:+a2", "+rightx:+a2,-rightx:" + binding,
                    "-rightx:-a2,+rightx:" + binding)) {
                String row = "030000005e040000130b000000000000,Digital,back:b5,start:b4," + axes + ",righty:a3,platform:Windows,";
                GamepadMapRuntime actual = windowsMapping(row);
                assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DEVICE_FALLBACK, actual.getLayout());
                assertEquals(row, windowsMapping(row + "defold:xinput-hid,").getMapList(), actual.getMapList());
            }
        }
    }

    private static void checkSplitStickRecording(String row, boolean rightX) throws Exception {
        GamepadMapRuntime inferred = windowsMapping(row);
        assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, inferred.getLayout());
        assertEquals(row, windowsMapping(row + "defold:xinput-hid,").getMapList(), inferred.getMapList());
        for (String product : List.of("5e0400008e02", "5e040000dd02")) {
            String xbox = row.replace("341200007856", product);
            GamepadMapRuntime listed = windowsMapping(xbox);
            GamepadMapLayout layout = rightX ? GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID
                    : GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT;
            assertEquals(xbox, layout, listed.getLayout());
            assertEquals(xbox, windowsMapping(xbox + "defold:xinput-hid,").getMapList(), listed.getMapList());
        }
    }

    // Only another axis can contradict the surviving stick half. Buttons and hats can replace either direction.
    @Test
    public void testSplitStickRecording() throws Exception {
        String pad = "03000000341200007856000000000000,Unlisted,back:b5,start:b4,";
        for (String axis : List.of("rightx", "righty")) {
            int index = axis.equals("rightx") ? 2 : 3;
            for (String sign : List.of("-", "+")) {
                String opposite = sign.equals("-") ? "+" : "-";
                String stick = sign + axis + ":" + sign + "a" + index;
                checkSplitStickRecording(pad + stick + ",righttrigger:a5,platform:Windows,", axis.equals("rightx"));
                for (String binding : List.of("b2", "h0.1", "a1")) {
                    String other = opposite + axis + ":" + binding;
                    String action = binding.equals("h0.1") ? "dpup" : "x";
                    for (String pair : List.of(stick + "," + other, other + "," + stick)) {
                        String row = pad + action + ":" + opposite + "a" + index + "," + pair + ",righttrigger:a5,platform:Windows,";
                        if (binding.equals("a1")) {
                            assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, windowsMapping(row).getLayout());
                        } else {
                            boolean rightX = axis.equals("rightx");
                            String otherAxis = rightX ? "righty" : "rightx";
                            checkSplitStickRecording(row, rightX);
                            checkSplitStickRecording(row + "-" + otherAxis + ":b1,", rightX);
                            checkSplitStickRecording(row + "+" + otherAxis + ":h0.2,", rightX);
                            String conflict = row + "-" + otherAxis + ":-a1,";
                            assertEquals(conflict, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, windowsMapping(conflict).getLayout());
                        }
                    }
                }
            }
        }
    }

    // A complete six-axis capture still identifies the packet if only face buttons were recorded.
    @Test
    public void testUnlistedRecordingWithFaceButtons() throws Exception {
        String row = "03000000341200007856000000000000,Unlisted,a:b1,b:b0,"
                + "leftx:a0,lefty:a1,rightx:a2,righty:a3,lefttrigger:a4,righttrigger:a5,platform:Windows,";
        GamepadMapRuntime map = windowsMapping(row);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, map.getLayout());
        assertEquals(1, find(map, Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
        assertEquals(0, find(map, Gamepad.GAMEPAD_RPAD_RIGHT).getIndex());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID_EXACT, windowsMapping(row.replace("righty:a3", "+righty:+a3")).getLayout());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT,
                windowsMapping(row.replace("platform:", "defold:directinput,platform:")).getLayout());
    }

    // A complete HID pair permits fallback only if every other supplied button group agrees.
    @Test
    public void testUnlistedButtonFallback() throws Exception {
        String row = "03000000341200007856000000000000,Unlisted,back:b4,start:b5,";
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DEVICE_FALLBACK, windowsMapping(row + "leftstick:b6,platform:Windows,").getLayout());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DEVICE, windowsMapping(row + "leftstick:b8,platform:Windows,").getLayout());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DEVICE,
                windowsMapping(row + "leftstick:b8,rightstick:b9,leftshoulder:b6,rightshoulder:b7,platform:Windows,").getLayout());
    }

    // An untagged gdc recording can combine SDL stick axes with the HID button order.
    @Test
    public void testRecordedXboxWithSdlAxes() throws Exception {
        String sdl = "030000005e040000ea02000000000000,Custom Xbox axes,a:b1,b:b0,back:b5,start:b4,"
                + "leftstick:b6,rightstick:b7,leftshoulder:b8,rightshoulder:b9,"
                + "leftx:a0,lefty:a1,rightx:a3,righty:a4,lefttrigger:a2,righttrigger:a5,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_SDL_HID, driver.getLayout());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(8, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());

        assertOnlyInputsRemoved(driver, windowsMapping(sdl.replace("rightstick:b7,", "").replace("rightshoulder:b9,", "")),
                Gamepad.GAMEPAD_RSTICK_CLICK, Gamepad.GAMEPAD_RSHOULDER);

        // Skipping one button in gdc must not change any other binding.
        for (String omitted : new String[] { "back:b5,", "start:b4,", "leftstick:b6,", "rightstick:b7,", "leftshoulder:b8,", "rightshoulder:b9," }) {
            GamepadMapRuntime partial = parse(GamepadConverter.convertToRuntimeFormat(sdl.replace(omitted, ""), "windows")).getMappings(0);
            Gamepad missing = Gamepad.valueOf(GamepadConverter.getDefoldInput(omitted.split(":")[0]));
            assertOnlyInputsRemoved(driver, partial, missing);
        }
    }

    // Converting an SDL XInput row normalizes its axes and retains user-selected physical button indices.
    @Test
    public void testCustomNativeXInputButtons() throws Exception {
        String sdl = "xinput,XInput Controller,back:b7,start:b6,leftshoulder:b4,rightx:a3,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-win32")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
        assertEquals(7, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(6, find(driver, Gamepad.GAMEPAD_START).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
    }

    // Swapping A and D-pad Up must keep the physical button and hat as independent sources.
    @Test
    public void testXInputDpadSwap() throws Exception {
        String sdl = "xinput,XInput Controller,a:h0.1,dpup:b0,dpleft:-a3,dpright:h0.8,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-win32")).getMappings(0);
        GamepadMapEntry a = find(driver, Gamepad.GAMEPAD_RPAD_DOWN);
        assertEquals(GamepadType.GAMEPAD_TYPE_HAT, a.getType());
        assertEquals(0, a.getIndex());
        assertEquals(1, a.getHatMask());
        GamepadMapEntry up = find(driver, Gamepad.GAMEPAD_LPAD_UP);
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, up.getType());
        assertEquals(0, up.getIndex());
        GamepadMapEntry left = find(driver, Gamepad.GAMEPAD_LPAD_LEFT);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, left.getType());
        assertEquals(2, left.getIndex());
        assertHasModifier(left, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertEquals(8, find(driver, Gamepad.GAMEPAD_LPAD_RIGHT).getHatMask());
    }

    // A stick direction bound to a hat must not follow the D-pad action moved onto that stick.
    @Test
    public void testXInputStickDpadSwap() throws Exception {
        String sdl = "xinput,Pad,-lefty:h0.1,dpup:-a1,+rightx:b3,y:+a3,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        GamepadMapEntry up = find(driver, Gamepad.GAMEPAD_LSTICK_UP);
        assertEquals(GamepadType.GAMEPAD_TYPE_HAT, up.getType());
        assertEquals(1, up.getHatMask());
        GamepadMapEntry dpad = find(driver, Gamepad.GAMEPAD_LPAD_UP);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, dpad.getType());
        assertEquals(1, dpad.getIndex());
        assertHasModifier(dpad, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(driver, Gamepad.GAMEPAD_RSTICK_RIGHT).getType());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_RPAD_UP).getIndex());
    }

    // The original Xbox row uses b10 and b11, which XInput reports as independent axes.
    @Test
    public void testXInputTriggerButtonFallback() throws Exception {
        String sdl = "xinput,Pad,lefttrigger:b10,righttrigger:b11,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        GamepadMapEntry left = find(driver, Gamepad.GAMEPAD_LTRIGGER);
        GamepadMapEntry right = find(driver, Gamepad.GAMEPAD_RTRIGGER);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, left.getType());
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, right.getType());
        assertEquals(4, left.getIndex());
        assertEquals(5, right.getIndex());
        assertHasModifier(left, GamepadModifier.GAMEPAD_MODIFIER_SCALE);
        assertHasModifier(right, GamepadModifier.GAMEPAD_MODIFIER_SCALE);
    }

    // Legacy button numbers identify physical triggers even if the destination or button order changes.
    @Test
    public void testXInputTriggerButtonSources() throws Exception {
        for (String id : List.of("xinput", "78696e70757401000000000000000000", "030000005e040000fd02000000000000")) {
            for (String order : List.of("back:b6,start:b7,leftshoulder:b4,", "back:b4,start:b5,leftshoulder:b8,")) {
                String row = id + ",Pad," + order + "y:b3,lefttrigger:b10,righttrigger:b11,platform:Windows,";
                int leftAxis = order.startsWith("back:b4") ? 2 : 4;
                GamepadMapRuntime full = windowsMapping(row);
                assertXInputTriggerAxis(full, Gamepad.GAMEPAD_LTRIGGER, leftAxis);
                assertXInputTriggerAxis(full, Gamepad.GAMEPAD_RTRIGGER, 5);
                GamepadMapRuntime reversed = windowsMapping(swapControls(row, "lefttrigger", "righttrigger"));
                assertXInputTriggerAxis(reversed, Gamepad.GAMEPAD_RTRIGGER, leftAxis);
                assertXInputTriggerAxis(reversed, Gamepad.GAMEPAD_LTRIGGER, 5);
                String swap = swapControls(row, "y", "righttrigger");
                GamepadMapRuntime moved = windowsMapping(swap);
                assertXInputTriggerAxis(moved, Gamepad.GAMEPAD_RPAD_UP, 5);
                assertEquals(3, find(moved, Gamepad.GAMEPAD_RTRIGGER).getIndex());
                assertOnlyInputsRemoved(moved, windowsMapping(swap.replace("lefttrigger:b10,", "")), Gamepad.GAMEPAD_LTRIGGER);
            }
        }
    }

    // A D-pad swap in the signed Xbox 360 row must not switch the compiler to the five-axis layout.
    @Test
    public void testXbox360DpadSwap() throws Exception {
        String sdl = "030000005e0400008e02000000000000,Xbox 360 Controller,a:h0.1,b:b1,dpup:b0,"
                + "leftx:a0,lefty:a1,rightx:a3,righty:a4,lefttrigger:+a2,righttrigger:-a2,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
        assertEquals(GamepadType.GAMEPAD_TYPE_HAT, find(driver, Gamepad.GAMEPAD_RPAD_DOWN).getType());
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(driver, Gamepad.GAMEPAD_LPAD_UP).getType());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
    }

    // Rebuilding a sparse SDL mapping with the numeric XInput GUID must not turn a resting trigger into stick input.
    @Test
    public void testNumericXInputAxes() throws Exception {
        String controls = "back:b6,start:b7,leftshoulder:b4,rightx:a3,righty:a4,lefttrigger:a2,righttrigger:a5,platform:Windows,\n";
        for (String buttons : new String[] { "", "a:b1,b:b0,leftx:a0,lefty:a1," }) {
            String sdl = "78696e70757401000000000000000000,Pad," + buttons + controls
                    + "xinput,Pad," + buttons + controls;
            GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-win32"));
            GamepadMapRuntime numeric = maps.getMappings(0);
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, numeric.getLayout());
            assertEquals(maps.getMappings(1), numeric);
            assertXInputAxes(numeric, new float[] { 0, 0, 0, 0, -1, -1 }, 0, 0, 0);
            assertXInputAxes(numeric, new float[] { 0, 0, 1, 0, -1, -1 }, 0, 1, 0);
        }
    }

    // Older Bob treated the numeric fallback as XInput even if only buttons or signed stick directions were present.
    @Test
    public void testSparseNumericXInputAlias() throws Exception {
        for (String controls : new String[] {
            "back:b6,leftshoulder:b4",
            "+rightx:+a3,-rightx:-a3,+righty:+a4,-righty:-a4",
            "rightx:a3~,righty:a4~"
        }) {
            String sdl = "78696e70757401000000000000000000,Pad," + controls + ",platform:Windows,\n"
                    + "xinput,Pad," + controls + ",platform:Windows,\n";
            GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows"));
            assertEquals(controls, maps.getMappings(1), maps.getMappings(0));
        }
    }

    // Untagged GDC recordings use the same GUID but already refer to the HID packet's stick and trigger axes.
    @Test
    public void testNumericXInputRecording() throws Exception {
        String sdl = "78696e70757401000000000000000000,Pad,back:b5,start:b4,leftshoulder:b8,"
                + "rightx:a2,righty:a3,lefttrigger:a4,righttrigger:a5,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, driver.getLayout());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(8, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertXInputAxes(driver, new float[] { 0, 0, 0, 0, -1, -1 }, 0, 0, 0);
    }

    // A user swapping the stick axes in GDC can put right X on SDL's usual axis without changing the button layout.
    @Test
    public void testNumericXInputRecordingSwappedAxes() throws Exception {
        String sdl = "78696e70757401000000000000000000,Pad,back:b4,start:b5,leftstick:b6,rightstick:b7,"
                + "leftshoulder:b8,rightshoulder:b9,rightx:a3,righty:a2,lefttrigger:a4,righttrigger:a5,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, driver.getLayout());
        assertEquals(8, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_RSTICK_UP).getIndex());
    }

    // A partial GDC recording may contain just the two swapped menu buttons.
    @Test
    public void testNumericXInputRecordingSwappedButtons() throws Exception {
        String sdl = "78696e70757401000000000000000000,Pad,back:b5,start:b4,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_SDL_HID, driver.getLayout());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_START).getIndex());
    }

    // A button bound to a half-axis must follow the same physical XInput axis as the stick, including inversion.
    @Test
    public void testXInputButtonsBoundToAxes() throws Exception {
        String sdl = "xinput,Pad,leftshoulder:+a3,rightshoulder:-a4,back:+a2~,start:b6,"
                + "rightx:a3,righty:a4,lefttrigger:a2,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        GamepadMapEntry left = find(driver, Gamepad.GAMEPAD_LSHOULDER);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, left.getType());
        assertEquals(find(driver, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex(), left.getIndex());
        assertHasModifier(left, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
        assertMissingModifier(left, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        GamepadMapEntry right = find(driver, Gamepad.GAMEPAD_RSHOULDER);
        assertEquals(find(driver, Gamepad.GAMEPAD_RSTICK_UP).getIndex(), right.getIndex());
        assertHasModifier(right, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        GamepadMapEntry back = find(driver, Gamepad.GAMEPAD_BACK);
        assertEquals(find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex(), back.getIndex());
        assertHasModifier(back, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertEquals(6, find(driver, Gamepad.GAMEPAD_START).getIndex());
    }

    // A button sharing a trigger half on the Xbox 360 must be released at rest and respond to that trigger only.
    @Test
    public void testXInputButtonsOnCombinedTriggers() throws Exception {
        for (String triggers : new String[] {
            "lefttrigger:+a2,righttrigger:-a2,leftshoulder:-a2,rightshoulder:+a2",
            "lefttrigger:-a2,righttrigger:+a2,leftshoulder:+a2,rightshoulder:-a2",
            "lefttrigger:+a2~,righttrigger:-a2~,leftshoulder:+a2,rightshoulder:-a2"
        }) {
            String sdl = "030000005e0400008e02000000000000,Pad,a:b0,b:b1,leftx:a0,lefty:a1,rightx:a3,righty:a4,"
                    + triggers + ",platform:Windows,\n";
            GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
            GamepadMapEntry left = find(driver, Gamepad.GAMEPAD_LSHOULDER);
            GamepadMapEntry right = find(driver, Gamepad.GAMEPAD_RSHOULDER);
            assertEquals(triggers, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex(), left.getIndex());
            assertEquals(triggers, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex(), right.getIndex());
            for (GamepadMapEntry entry : new GamepadMapEntry[] { left, right }) {
                assertHasModifier(entry, GamepadModifier.GAMEPAD_MODIFIER_SCALE);
                assertMissingModifier(entry, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
                assertMissingModifier(entry, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
            }
        }
    }

    // Swapping a button with either half of the Xbox 360 Z axis must leave it released when both triggers rest.
    @Test
    public void testXbox360TriggerButtonSwap() throws Exception {
        String pad = "030000005e0400008e02000000000000,Xbox 360 Controller,leftx:a0,lefty:a1,rightx:a3,righty:a4,";
        String sdl = pad + "a:b0,b:b1,y:-a2,lefttrigger:+a2,righttrigger:b3,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
        assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RPAD_UP, 5);
        assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_LTRIGGER, 4);
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(driver, Gamepad.GAMEPAD_RTRIGGER).getType());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());

        // Moving A also removes the standard a:b0 binding used to identify an XInput row.
        sdl = pad + "a:+a2,b:b1,y:b3,lefttrigger:b0,righttrigger:-a2,platform:Windows,\n";
        driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
        assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RPAD_DOWN, 4);
        assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RTRIGGER, 5);
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(driver, Gamepad.GAMEPAD_LTRIGGER).getType());
        assertEquals(0, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
    }

    // With both triggers moved to buttons, each signed Z binding must still read its own resting trigger.
    @Test
    public void testXboxBothTriggerButtonSwaps() throws Exception {
        for (String product : new String[] { "8e02", "a102", "0a0b", "ea02" }) {
            String pad = "030000005e040000" + product + "000000000000,Pad,leftx:a0,lefty:a1,rightx:a3,righty:a4,";
            String sdl = pad + "a:b0,b:b1,x:+a2,y:-a2,lefttrigger:b2,righttrigger:b3,platform:Windows,\n";
            GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RPAD_LEFT, 4);
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RPAD_UP, 5);
            assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(driver, Gamepad.GAMEPAD_LTRIGGER).getType());
            assertEquals(2, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
            assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(driver, Gamepad.GAMEPAD_RTRIGGER).getType());
            assertEquals(3, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());

            // Moving A also removes the standard face-button signature used to select the packet layout.
            sdl = pad + "a:+a2,b:b1,x:b2,y:-a2,lefttrigger:b0,righttrigger:b3,platform:Windows,\n";
            driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RPAD_DOWN, 4);
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RPAD_UP, 5);
        }
    }

    // Unbinding LT must not make Y read the negated resting value of LT after swapping Y and RT.
    @Test
    public void testXboxTriggerSwapWithOtherTriggerUnbound() throws Exception {
        String sdl = "030000005e0400008e02000000000000,Pad,leftx:a0,lefty:a1,rightx:a3,righty:a4,"
                + "a:b0,b:b1,y:-a2,righttrigger:b3,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RPAD_UP, 5);
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(driver, Gamepad.GAMEPAD_RTRIGGER).getType());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
    }

    // A shared Z half keeps its physical polarity even if both actions use it or the other half is omitted.
    @Test
    public void testXboxButtonSharesOnlyTriggerHalf() throws Exception {
        String pad = "030000005e0400008e02000000000000,Pad,a:b0,b:b1,leftx:a0,lefty:a1,rightx:a3,righty:a4,";
        for (String half : new String[] { "+a2", "-a2", "+a2~", "-a2~" }) {
            int index = half.equals("+a2") || half.equals("-a2~") ? 4 : 5;
            String row = pad + "y:" + half + ",lefttrigger:" + half + ",righttrigger:" + half + ",platform:Windows,";
            GamepadMapRuntime driver = windowsMapping(row);
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RPAD_UP, index);
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_LTRIGGER, index);
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RTRIGGER, index);
            assertOnlyInputsRemoved(driver, windowsMapping(row.replace("lefttrigger:" + half + ",", "")), Gamepad.GAMEPAD_LTRIGGER);
            assertOnlyInputsRemoved(driver, windowsMapping(row.replace("righttrigger:" + half + ",", "")), Gamepad.GAMEPAD_RTRIGGER);
        }

        GamepadMapRuntime swapped = windowsMapping(pad + "lefttrigger:-a2,righttrigger:+a2,platform:Windows,");
        assertXInputTriggerAxis(swapped, Gamepad.GAMEPAD_LTRIGGER, 5);
        assertXInputTriggerAxis(swapped, Gamepad.GAMEPAD_RTRIGGER, 4);
        GamepadMapRuntime cycle = windowsMapping(pad + "y:+a2,lefttrigger:-a2,righttrigger:b3,platform:Windows,");
        assertXInputTriggerAxis(cycle, Gamepad.GAMEPAD_RPAD_UP, 4);
        assertXInputTriggerAxis(cycle, Gamepad.GAMEPAD_LTRIGGER, 5);
        assertEquals(3, find(cycle, Gamepad.GAMEPAD_RTRIGGER).getIndex());
    }

    // Skipping both triggers or the right stick must not make unrelated SDL edits disappear.
    @Test
    public void testWindowsSparseProfiles() throws Exception {
        for (String guid : new String[] { "030000006d0400001dc2000000000000", "030000005e040000fd02000000000000" }) {
            String row = guid + ",Custom,a:b1,b:b0,y:b3,lefttrigger:a2,righttrigger:a5,"
                    + "leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,";
            GamepadMapRuntime full = windowsMapping(row);
            assertEquals(guid.startsWith("030000006d04") ? GamepadMapLayout.GAMEPAD_LAYOUT_SDL
                    : GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, full.getLayout());
            assertOnlyInputsRemoved(full, windowsMapping(row.replace("lefttrigger:a2,righttrigger:a5,", "")),
                    Gamepad.GAMEPAD_LTRIGGER, Gamepad.GAMEPAD_RTRIGGER);

            String swapped = swapControls(row, "y", "righttrigger");
            String sparse = swapped.replace("lefttrigger:a2,", "").replace("rightx:a3,righty:a4,", "");
            assertOnlyInputsRemoved(windowsMapping(swapped), windowsMapping(sparse), Gamepad.GAMEPAD_LTRIGGER,
                    Gamepad.GAMEPAD_RSTICK_LEFT, Gamepad.GAMEPAD_RSTICK_RIGHT, Gamepad.GAMEPAD_RSTICK_UP, Gamepad.GAMEPAD_RSTICK_DOWN);
            assertXInputTriggerAxis(windowsMapping(sparse), Gamepad.GAMEPAD_RPAD_UP, 5);
        }
    }

    // Captured XInput axes retain their ranges and buttons across swaps, even when no original trigger action remains.
    @Test
    public void testWindowsRecordedPacket() throws Exception {
        String pad = "030000005e040000fd02000000000000,Recorded Xbox,a:b1,b:b0,back:b4,rightx:a2,";
        for (String tag : new String[] { "hid", "xinput-hid" }) {
            String suffix = ",defold:" + tag + ",platform:Windows,";
            GamepadMapRuntime driver = windowsMapping(pad + "y:a5,righttrigger:b3,-lefty:a4,+lefty:+a1,lefttrigger:-a1" + suffix);
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, driver.getLayout());
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RPAD_UP, 5);
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_LSTICK_UP, 4);
            assertHasModifier(find(driver, Gamepad.GAMEPAD_LTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
            assertEquals(1, find(driver, Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
            assertEquals(4, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        }

        // A Raw Input GUID contains a device-specific CRC and version.
        String raw = pad.replace("030000005e040000fd02000000000000", "030034125e040000fd02000001007200");
        GamepadMapRuntime old = windowsMapping(raw + "y:a5,righttrigger:b3,defold:hid,platform:Windows,");
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, old.getLayout());
        assertXInputTriggerAxis(old, Gamepad.GAMEPAD_RPAD_UP, 5);

        GamepadMapRuntime sparse = windowsMapping(pad + "-lefty:a4,defold:xinput-hid,platform:Windows,");
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, sparse.getLayout());
        assertXInputTriggerAxis(sparse, Gamepad.GAMEPAD_LSTICK_UP, 4);
        GamepadMapRuntime direct = windowsMapping(pad + "-lefty:+a4,lefttrigger:-a2,defold:directinput,platform:Windows,");
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, direct.getLayout());
        assertHasModifier(find(direct, Gamepad.GAMEPAD_LSTICK_UP), GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
        assertHasModifier(find(direct, Gamepad.GAMEPAD_LTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
    }

    // Filtering depends on physical stick sources, even when they are inverted, exchanged or assigned to the left stick.
    @Test
    public void testRecordedDirectInputStickPairs() throws Exception {
        String prefix = "03000000341200007856000000000000,Stick pairs,";
        String suffix = "defold:directinput,platform:Windows,";
        for (String sticks : List.of("rightx:a3,righty:a4,", "rightx:a4~,righty:a3,", "leftx:a3,lefty:a4~,")) {
            for (String half : List.of("lefttrigger:+a2,", "righttrigger:-a2,", "y:-a2,", "guide:+a2,")) {
                assertEquals(sticks + half, GamepadMapLayout.GAMEPAD_LAYOUT_SHARED_Z,
                        windowsMapping(prefix + sticks + half + suffix).getLayout());
            }
        }
        for (String axes : List.of("rightx:a3,righty:a2,lefttrigger:-a4,righttrigger:+a4,",
                "rightx:a2,righty:a3,lefttrigger:a4,", "rightx:a3,righty:a4,lefttrigger:a2,")) {
            assertEquals(axes, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, windowsMapping(prefix + axes + suffix).getLayout());
        }
    }

    // Splitting a physical stick or skipping one side must leave Z outside both stick dead zones.
    @Test
    public void testSharedZStickDirections() throws Exception {
        for (String driver : List.of("directinput", "hid")) {
            String row = "030000005e0400001a07000000000000,Up swap,leftx:a0,-lefty:+a2,+lefty:+a1,"
                    + "lefttrigger:-a1,righttrigger:-a2,rightx:a3,righty:a4,defold:" + driver + ",platform:Windows,";
            GamepadMapRuntime full = windowsMapping(row);
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_SHARED_Z, full.getLayout());
            for (String axis : List.of("rightx:a3", "righty:a4")) {
                String[] parts = axis.split(":");
                String negative = "-" + parts[0] + ":-" + parts[1];
                String positive = "+" + parts[0] + ":+" + parts[1];
                Gamepad negativeInput = Gamepad.valueOf(GamepadConverter.getDefoldInput("-" + parts[0]));
                Gamepad positiveInput = Gamepad.valueOf(GamepadConverter.getDefoldInput("+" + parts[0]));
                assertOnlyInputsRemoved(full, windowsMapping(row.replace(axis, negative + "," + positive)));
                assertOnlyInputsRemoved(full, windowsMapping(row.replace(axis, negative)), positiveInput);
                assertOnlyInputsRemoved(full, windowsMapping(row.replace(axis, positive)), negativeInput);
                assertOnlyInputsRemoved(full, windowsMapping(row.replace(axis, positive.substring(1))), negativeInput);
                assertOnlyInputsRemoved(full, windowsMapping(row.replace(axis, parts[0] + ":a5," + negative + "," + positive)));
            }
        }
    }

    // A fifth-axis stick on an unlisted device must stay physical even if only one direction was recorded.
    @Test
    public void testUnlistedPhysicalStickDirections() throws Exception {
        String row = "03000000341200007856000000000000,Physical,rightx:a3,righty:a4,platform:Windows,";
        GamepadMapRuntime full = windowsMapping(row);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, full.getLayout());
        assertOnlyInputsRemoved(full, windowsMapping(row.replace("righty:a4", "+righty:+a4")), Gamepad.GAMEPAD_RSTICK_UP);
        assertOnlyInputsRemoved(full, windowsMapping(row.replace("righty:a4", "-righty:-a4,+righty:+a4")));
    }

    // Older GDC could record a light press of LT as a signed half when it was assigned to a stick direction.
    @Test
    public void testRecordedSignedTriggerOnStick() throws Exception {
        String prefix = "030000005e040000dd02000000000000,Xbox,a:b1,b:b0,leftx:a0,";
        String suffix = "rightx:a2,righty:a3,lefttrigger:-a1,righttrigger:a5,platform:Windows,";
        for (String up : List.of("-lefty:+a4,+lefty:+a1,", "+lefty:+a1,-lefty:+a4,", "-lefty:+a4,")) {
            String row = prefix + up + suffix;
            GamepadMapRuntime recorded = windowsMapping(row + "defold:xinput-hid,");
            assertOnlyInputsRemoved(recorded, windowsMapping(row));
            assertOnlyInputsRemoved(recorded, windowsMapping(row + "defold:hid,"));
            for (String skipped : List.of("rightx:a2,", "righty:a3,", "rightx:a2,righty:a3,")) {
                String partial = row.replace(skipped, "");
                assertOnlyInputsRemoved(windowsMapping(partial + "defold:xinput-hid,"), windowsMapping(partial + "defold:hid,"));
            }
        }
    }

    // Signed endpoint triggers can also move to other actions on an unlisted six-axis recording.
    @Test
    public void testUnlistedSignedTriggerOnStick() throws Exception {
        String row = "03000000341200007d56000000000000,Xbox,y:+a5,back:b6,start:b5,leftstick:b4,rightstick:b7,"
                + "leftx:a0,-lefty:+a4,+lefty:+a1,rightx:a2,righty:a3,platform:Windows,";
        for (String edit : List.of(row, row.replace("+lefty:+a1,", ""), row.replace("rightx:a2,", ""),
                row.replace("y:+a5,", "y:+a4,").replace("-lefty:+a4", "-lefty:+a5"))) {
            GamepadMapRuntime map = windowsMapping(edit);
            assertEquals(edit, GamepadMapLayout.GAMEPAD_LAYOUT_DEVICE, map.getLayout());
            assertEquals(6, find(map, Gamepad.GAMEPAD_BACK).getIndex());
            assertEquals(4, find(map, Gamepad.GAMEPAD_LSTICK_CLICK).getIndex());
        }
    }

    // On Speedlink the right stick uses Z and Rx. Swapping one half of Ry with Down must not move its triggers onto Z.
    @Test
    public void testDirectInputTriggerSwapOnRy() throws Exception {
        for (String id : List.of("03000000341a00000208000000000000", "03000000341200007e56000000000000")) {
            String prefix = id + ",Ry swap,leftx:a0,-lefty:-a1,+lefty:-a4,rightx:a3,";
            String suffix = "lefttrigger:+a1,righttrigger:+a4,defold:directinput,platform:Windows,";
            for (String y : List.of("righty:a2,", "+righty:+a2,", "-righty:-a2,+righty:+a2,")) {
                String row = prefix + y + suffix;
                GamepadMapRuntime map = windowsMapping(row);
                assertEquals(row, GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, map.getLayout());
                assertEquals(4, find(map, Gamepad.GAMEPAD_RTRIGGER).getIndex());
                assertEquals(2, find(map, Gamepad.GAMEPAD_RSTICK_DOWN).getIndex());
                assertOnlyInputsRemoved(map, windowsMapping(row.replace("-lefty:-a1,", "")), Gamepad.GAMEPAD_LSTICK_UP);
            }
        }
    }

    // A surviving negative half on a4 or a5 would be held at rest on XInput, even when a button replaces its opposite.
    @Test
    public void testPhysicalStickDirectionOverride() throws Exception {
        String prefix = "03000000341200007f56000000000000,Physical,rightx:a3,";
        for (String axis : List.of("a4", "a5")) {
            for (String marker : List.of("", "defold:hid,")) {
                String suffix = ",+righty:b0," + marker + "platform:Windows,";
                GamepadMapRuntime full = windowsMapping(prefix + "righty:" + axis + suffix);
                assertEquals(full.getRawMapping(), GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, full.getLayout());
                assertOnlyInputsRemoved(full, windowsMapping(prefix + "-righty:-" + axis + suffix));
                assertOnlyInputsRemoved(full, windowsMapping(prefix + "-righty:+" + axis + "~" + suffix));
            }
        }
    }

    // Only the effective stick directions count. An endpoint bound to one direction can be an XInput trigger.
    @Test
    public void testSharedZStickOverrides() throws Exception {
        String row = "030000005e040000dd02000000000000,Xbox,rightx:a3,-righty:-a4,+righty:+a4,"
                + "lefttrigger:+a2,righttrigger:-a2,defold:directinput,platform:Windows,";
        String replaced = row.replace("lefttrigger:", "-righty:b0,+righty:b1,lefttrigger:");
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, windowsMapping(replaced).getLayout());
        String recording = "030000005e040000dd02000000000000,Xbox,rightx:a2,righty:a3,-lefty:a4,"
                + "lefttrigger:-a1,righttrigger:a5,defold:hid,platform:Windows,";
        GamepadMapRuntime map = windowsMapping(recording);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT_HID, map.getLayout());
        assertXInputTriggerAxis(map, Gamepad.GAMEPAD_LSTICK_UP, 4);
    }

    // The trigger source convention must survive alias expansion, button order changes and action swaps.
    @Test
    public void testSharedZPacketLayouts() throws Exception {
        String axes = "leftx:a0,lefty:a1,rightx:a3,righty:a4,lefttrigger:+a2,righttrigger:-a2,platform:Windows,";
        String buttons = "back:b6,start:b7,leftstick:b8,rightstick:b9,leftshoulder:b4,rightshoulder:b5,";
        String recorded = "back:b4,start:b5,leftstick:b6,rightstick:b7,leftshoulder:b8,rightshoulder:b9,";
        // The same hardware can record a combined DirectInput Z axis even
        // when the shipped XInput profile has independent trigger axes.
        for (String id : List.of("xinput", "78696e70757401000000000000000000", "030000005e0400008e02000000000000",
                "030000005e040000fd02000000000000", "030000005e0400009102000000000000")) {
            for (String order : List.of(buttons, recorded)) {
                String row = id + ",Controller,y:b3," + order + axes;
                boolean hid = order.equals(recorded);
                int leftAxis = hid ? 2 : 4;
                GamepadMapRuntime full = windowsMapping(row);
                assertEquals(row, hid ? GamepadMapLayout.GAMEPAD_LAYOUT_SDL_HID : GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, full.getLayout());
                assertXInputTriggerAxis(full, Gamepad.GAMEPAD_LTRIGGER, leftAxis);
                assertXInputTriggerAxis(full, Gamepad.GAMEPAD_RTRIGGER, 5);
                assertEquals(hid ? 4 : 6, find(full, Gamepad.GAMEPAD_BACK).getIndex());
                assertOnlyInputsRemoved(full, windowsMapping(row.replace("lefttrigger:+a2,", "")), Gamepad.GAMEPAD_LTRIGGER);
                assertOnlyInputsRemoved(full, windowsMapping(row.replace("righttrigger:-a2,", "")), Gamepad.GAMEPAD_RTRIGGER);
                GamepadMapRuntime edited = windowsMapping(swapControls(swapControls(row, "y", "righttrigger"), "y", "lefttrigger"));
                assertXInputTriggerAxis(edited, Gamepad.GAMEPAD_RPAD_UP, leftAxis);
                assertXInputTriggerAxis(edited, Gamepad.GAMEPAD_LTRIGGER, 5);
                assertEquals(3, find(edited, Gamepad.GAMEPAD_RTRIGGER).getIndex());
            }
        }
    }

    // A reference alias remains valid when another action directly names one of the normalized trigger axes.
    @Test
    public void testSharedZSourceAliases() throws Exception {
        String row = "030000005e0400008e02000000000000,Xbox 360,lefttrigger:+a2,righttrigger:-a2,";
        for (String source : List.of("a2", "a5")) {
            GamepadMapRuntime map = windowsMapping(row + "-lefty:" + source + ",+lefty:+a1,platform:Windows,");
            assertXInputTriggerAxis(map, Gamepad.GAMEPAD_LTRIGGER, 4);
            assertXInputTriggerAxis(map, Gamepad.GAMEPAD_RTRIGGER, 5);
            assertXInputTriggerAxis(map, Gamepad.GAMEPAD_LSTICK_UP, source.equals("a2") ? 4 : 5);
        }
    }

    // The source notation controls the range for both Microsoft and third-party XInput packets.
    @Test
    public void testOldDirectInputTriggerRecordings() throws Exception {
        for (String id : List.of("030000005e0400009102000000000000", "030000006d0400001dc2000000000000")) {
            String sparse = id + ",Old recording,lefttrigger:+a2,righttrigger:-a2,rightx:a3,righty:a4,platform:Windows,";
            GamepadMapRuntime row = windowsMapping(sparse);
            int leftAxis = row.getLayout() == GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT ? 4 : 2;
            assertXInputTriggerAxis(row, Gamepad.GAMEPAD_LTRIGGER, leftAxis);
            assertXInputTriggerAxis(row, Gamepad.GAMEPAD_RTRIGGER, 5);
            GamepadMapRuntime explicit = windowsMapping(sparse.replace("platform:", "defold:directinput,platform:"));
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_SHARED_Z, explicit.getLayout());
            assertEquals(2, find(explicit, Gamepad.GAMEPAD_RTRIGGER).getIndex());
            assertHasModifier(find(explicit, Gamepad.GAMEPAD_RTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
        }
    }

    // Moving a face button to an independent trigger keeps its original packet layout and full range.
    @Test
    public void testXboxIndependentTriggerButtonSwaps() throws Exception {
        String database;
        try (InputStream stream = GamepadConverterTest.class.getResourceAsStream("/builtins/input/gamecontrollerdb.txt")) {
            database = new String(stream.readAllBytes(), StandardCharsets.UTF_8);
        }
        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(database, "windows"));
        String[] devices = {
            "5e0400001907", "5e0400009102", "5e0400000c0b", "5e040000d102", "5e040000dd02", // Xbox
            "5e040000e002", "5e040000e302", "5e040000fd02", "5e040000ff02", "5e040000130b",
            "381000003014", "381000003114", // Stratus Duo
            "6d0400001dc2" // Logitech F310
        };
        for (String device : devices) {
            GamepadMapRuntime row = findByGuid(maps, "03000000" + device + "000000000000");
            for (String button : new String[] { "a", "b", "x", "y" }) {
                for (String trigger : new String[] { "lefttrigger", "righttrigger" }) {
                    String edited = swapControls(row.getRawMapping(), button, trigger);
                    GamepadMapRuntime driver = windowsMapping(edited);
                    assertEquals(edited, row.getLayout(), driver.getLayout());
                    Gamepad face = Gamepad.valueOf(GamepadConverter.getDefoldInput(button));
                    Gamepad triggerInput = Gamepad.valueOf(GamepadConverter.getDefoldInput(trigger));
                    assertXInputTriggerAxis(driver, face, find(row, triggerInput).getIndex());
                    GamepadMapEntry moved = find(driver, triggerInput);
                    assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, moved.getType());
                    assertEquals(find(row, face).getIndex(), moved.getIndex());
                }
            }
        }
    }

    // DirectInput buttons outside the XInput range must stay physical even with the same six SDL axes.
    @Test
    public void testDirectInputWithRemappedTrigger() throws Exception {
        String sdl = "03000000110100003114000000000000,DirectInput,back:b10,start:b11,y:a5,righttrigger:b4,"
                + "leftx:a0,lefty:a1,rightx:a3,righty:a4,lefttrigger:a2,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_DIRECTINPUT, driver.getLayout());
        assertEquals(10, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
    }

    // Swapping or clearing face buttons must not discard a Y/RT swap on an Xbox with independent triggers.
    @Test
    public void testXboxCombinedRemaps() throws Exception {
        String pad = "030000005e040000fd02000000000000,Xbox One Controller,leftx:a0,lefty:a1,rightx:a3,righty:a4,"
                + "lefttrigger:a2,y:a5,righttrigger:b3,";
        String sdl = pad + "a:b1,b:b0,platform:Windows,\n"
                + pad + "b:b1,platform:Windows,\n"
                + pad + "a:,b:,platform:Windows,\n";
        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-win32"));
        for (GamepadMapRuntime driver : maps.getMappingsList()) {
            assertEquals(driver.getRawMapping(), GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_LTRIGGER, 4);
            assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RPAD_UP, 5);
            GamepadMapEntry rt = find(driver, Gamepad.GAMEPAD_RTRIGGER);
            assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, rt.getType());
            assertEquals(3, rt.getIndex());
        }
        assertEquals(1, find(maps.getMappings(0), Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
        assertEquals(0, find(maps.getMappings(0), Gamepad.GAMEPAD_RPAD_RIGHT).getIndex());
        assertMissingInput(maps.getMappings(1), Gamepad.GAMEPAD_RPAD_DOWN);
        assertEquals(1, find(maps.getMappings(1), Gamepad.GAMEPAD_RPAD_RIGHT).getIndex());
        assertMissingInput(maps.getMappings(2), Gamepad.GAMEPAD_RPAD_DOWN);
        assertMissingInput(maps.getMappings(2), Gamepad.GAMEPAD_RPAD_RIGHT);
    }

    // An independent RT on axis 5 rules out a shared Z axis even when a button uses the other half of LT.
    @Test
    public void testXInputIndependentTriggerHalf() throws Exception {
        String sdl = "xinput,Pad,lefttrigger:-a2,righttrigger:a5,y:+a2,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        GamepadMapEntry y = find(driver, Gamepad.GAMEPAD_RPAD_UP);
        assertEquals(4, y.getIndex());
        assertHasModifier(y, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
        assertXInputTriggerAxis(driver, Gamepad.GAMEPAD_RTRIGGER, 5);

        String sparse = "xinput,Pad,y:-a2,defold:xinput,platform:Windows,";
        GamepadMapRuntime explicit = windowsMapping(sparse);
        GamepadMapEntry half = find(explicit, Gamepad.GAMEPAD_RPAD_UP);
        assertEquals(4, half.getIndex());
        assertHasModifier(half, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
        assertHasModifier(half, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertXInputTriggerAxis(windowsMapping(sparse.replace("defold:xinput,", "")), Gamepad.GAMEPAD_RPAD_UP, 5);
    }

    // A recorded DirectInput Z axis is neutral at its midpoint and has one trigger on each side.
    @Test
    public void testRecordedWindowsCombinedTriggers() throws Exception {
        String sdl = "030000005e0400008e02000000000000,Recorded Xbox,lefttrigger:+a2,righttrigger:-a2,"
                + "rightx:a3,righty:a4,defold:hid,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-win32")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_SHARED_Z, driver.getLayout());
        for (Gamepad trigger : new Gamepad[] { Gamepad.GAMEPAD_LTRIGGER, Gamepad.GAMEPAD_RTRIGGER }) {
            GamepadMapEntry entry = find(driver, trigger);
            assertEquals(2, entry.getIndex());
            assertHasModifier(entry, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
            assertMissingModifier(entry, GamepadModifier.GAMEPAD_MODIFIER_SCALE);
        }
        assertHasModifier(find(driver, Gamepad.GAMEPAD_RTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertMissingModifier(find(driver, Gamepad.GAMEPAD_LTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_RSTICK_DOWN).getIndex());
    }

    // The Windows SDL database uses the same signed Z binding for the Steam Virtual Gamepad.
    @Test
    public void testSteamVirtualGamepadTriggers() throws Exception {
        byte[] source;
        try (InputStream stream = GamepadConverterTest.class.getResourceAsStream("/builtins/input/gamecontrollerdb.txt")) {
            source = stream.readAllBytes();
        }

        byte[] binary = GamepadBuilder.compile(null, null, "/builtins/input/gamecontrollerdb.txt", source, "x86_64-win32");
        GamepadMapRuntime driver = findByGuid(GamepadMapsRuntime.parseFrom(binary), "03000000de280000ff11000000000000");
        for (Gamepad trigger : new Gamepad[] { Gamepad.GAMEPAD_LTRIGGER, Gamepad.GAMEPAD_RTRIGGER }) {
            GamepadMapEntry entry = find(driver, trigger);
            assertEquals(2, entry.getIndex());
            assertHasModifier(entry, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
            assertMissingModifier(entry, GamepadModifier.GAMEPAD_MODIFIER_SCALE);
        }
        assertHasModifier(find(driver, Gamepad.GAMEPAD_RTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
    }

    // A project copy compiles identically to the built-in database, regardless of the path.
    @Test
    public void testPhysicalDatabaseLayout() throws Exception {
        byte[] source;
        try (InputStream stream = GamepadConverterTest.class.getResourceAsStream("/builtins/input/gamecontrollerdb.txt")) {
            source = stream.readAllBytes();
        }

        byte[] builtin = GamepadBuilder.compile(null, null, "/builtins/input/gamecontrollerdb.txt", source, "x86_64-win32");
        byte[] project = GamepadBuilder.compile(null, null, "/copy.txt", source, "x86_64-win32");
        assertArrayEquals(builtin, project);
        GamepadMapsRuntime maps = GamepadMapsRuntime.parseFrom(builtin);
        GamepadMapRuntime driver = findByGuid(maps, "030000006d0400001dc2000000000000");
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_SDL, driver.getLayout());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, findByGuid(maps, "030000005e0400008e02000000000000").getLayout());
    }

    // Each shipped XInput layout must address Defold's actual buttons and separate analog triggers.
    @Test
    public void testShippedWindowsXInputControls() throws Exception {
        byte[] source;
        try (InputStream stream = GamepadConverterTest.class.getResourceAsStream("/builtins/input/gamecontrollerdb.txt")) {
            source = stream.readAllBytes();
        }

        byte[] binary = GamepadBuilder.compile(null, null, "/builtins/input/gamecontrollerdb.txt", source, "x86_64-win32");
        GamepadMapsRuntime maps = GamepadMapsRuntime.parseFrom(binary);
        for (String product : new String[] { "0202", "8702", "8902" }) {
            GamepadMapRuntime driver = findByGuid(maps, "030000005e040000" + product + "000000000000");
            assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
        }

        for (GamepadMapRuntime driver : maps.getMappingsList()) {
            if (driver.getLayout() != GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT) {
                continue;
            }

            String mapping = driver.getRawMapping();
            assertEquals(mapping, 6, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
            assertEquals(mapping, 7, find(driver, Gamepad.GAMEPAD_START).getIndex());
            assertEquals(mapping, 4, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
            assertEquals(mapping, 5, find(driver, Gamepad.GAMEPAD_RSHOULDER).getIndex());
            for (GamepadMapEntry entry : driver.getMapList()) {
                if (entry.getInput() == Gamepad.GAMEPAD_LTRIGGER || entry.getInput() == Gamepad.GAMEPAD_RTRIGGER) {
                    assertEquals(mapping, GamepadType.GAMEPAD_TYPE_AXIS, entry.getType());
                    assertEquals(mapping, entry.getInput() == Gamepad.GAMEPAD_LTRIGGER ? 4 : 5, entry.getIndex());
                    assertHasModifier(entry, GamepadModifier.GAMEPAD_MODIFIER_SCALE);
                }
            }
        }
    }

    // Swapping X with a menu or shoulder button must move both sources without colliding with its neighbor.
    @Test
    public void testLegacyXboxButtonSwaps() throws Exception {
        String axes = "leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,\n";
        String sdl = "030000005e0400000202000000000000,X Back,a:b0,b:b1,x:b7,back:b2,start:b6,"
                + "leftshoulder:b5,rightshoulder:b4,lefttrigger:b10,righttrigger:b11," + axes
                + "030000005e0400008702000000000000,X Shoulder,a:b0,b:b1,x:b5,back:b7,start:b6,"
                + "leftshoulder:b2,rightshoulder:b4,lefttrigger:b10,righttrigger:b7," + axes
                + "030000005e0400008902000000000000,X Shoulder,a:b0,b:b1,x:b10,back:b7,start:b6,"
                + "leftshoulder:b2,rightshoulder:b11,lefttrigger:b5,righttrigger:b4," + axes;
        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-win32"));
        assertEquals(3, maps.getMappingsCount());
        GamepadMapRuntime back = findByGuid(maps, "030000005e0400000202000000000000");
        assertEquals(6, find(back, Gamepad.GAMEPAD_RPAD_LEFT).getIndex());
        assertEquals(2, find(back, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(7, find(back, Gamepad.GAMEPAD_START).getIndex());
        assertTrue(back.getRawMapping().contains("x:b7,back:b2,start:b6,"));
        for (String product : new String[] { "8702", "8902" }) {
            GamepadMapRuntime shoulder = findByGuid(maps, "030000005e040000" + product + "000000000000");
            assertEquals(4, find(shoulder, Gamepad.GAMEPAD_RPAD_LEFT).getIndex());
            assertEquals(2, find(shoulder, Gamepad.GAMEPAD_LSHOULDER).getIndex());
            assertEquals(5, find(shoulder, Gamepad.GAMEPAD_RSHOULDER).getIndex());
        }
    }

    // Intentional button triggers on the same hardware must survive conversion.
    @Test
    public void testCustomXboxTriggerButtons() throws Exception {
        String sdl = "030000005e0400008902000000000000,Custom Pad,a:b0,b:b1,back:b7,start:b6,"
                + "leftshoulder:a2,rightshoulder:a5,lefttrigger:b5,righttrigger:b4,"
                + "leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(driver, Gamepad.GAMEPAD_LTRIGGER).getType());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(driver, Gamepad.GAMEPAD_RTRIGGER).getType());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
        assertEquals(7, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(6, find(driver, Gamepad.GAMEPAD_START).getIndex());
    }

    // The Guide button alone does not identify a physical Xbox layout. Keep a custom button trigger.
    @Test
    public void testCustomXboxWithGuide() throws Exception {
        String sdl = "030000005e0400000202000000000000,Custom Pad,a:b0,b:b1,guide:b10,back:b7,start:b6,"
                + "lefttrigger:b5,righttrigger:b4,leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(driver, Gamepad.GAMEPAD_LTRIGGER).getType());
        assertEquals(7, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
    }

    // The old button layout remains recognizable after a face button and D-pad swap.
    @Test
    public void testLegacyXboxDpadSwap() throws Exception {
        String sdl = "030000005e0400008702000000000000,Custom Pad,a:h0.1,b:b1,dpup:b0,back:b7,start:b6,"
                + "leftshoulder:b5,rightshoulder:b4,lefttrigger:b10,righttrigger:b7,"
                + "leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
        assertEquals(GamepadType.GAMEPAD_TYPE_HAT, find(driver, Gamepad.GAMEPAD_RPAD_DOWN).getType());
        assertEquals(0, find(driver, Gamepad.GAMEPAD_LPAD_UP).getIndex());
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, find(driver, Gamepad.GAMEPAD_RTRIGGER).getType());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
    }

    // Editing a shoulder on the original Xbox must not move either analog trigger back to a button.
    @Test
    public void testEditedLegacyXboxShoulders() throws Exception {
        String axes = "leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,\n";
        String sdl = "030000005e0400008702000000000000,Edited,a:b0,b:b1,back:b7,start:b6,"
                + "leftshoulder:b4,rightshoulder:b5,lefttrigger:b10,righttrigger:b7," + axes
                + "030000005e0400008902000000000000,Partial,a:b0,b:b1,back:b7,start:b6,"
                + "rightshoulder:b11,lefttrigger:b5,righttrigger:b4," + axes;
        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows"));
        assertEquals(2, maps.getMappingsCount());
        for (GamepadMapRuntime driver : maps.getMappingsList()) {
            assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, find(driver, Gamepad.GAMEPAD_LTRIGGER).getType());
            assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, find(driver, Gamepad.GAMEPAD_RTRIGGER).getType());
            assertEquals(4, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
            assertEquals(5, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
            assertEquals(5, find(driver, Gamepad.GAMEPAD_RSHOULDER).getIndex());
        }
        assertMissingInput(maps.getMappings(1), Gamepad.GAMEPAD_LSHOULDER);
    }

    // Moving one shoulder to XInput order must leave the other shoulder reachable.
    @Test
    public void testPartiallyConvertedXboxShoulders() throws Exception {
        String[] edits = {
            "leftshoulder:b4,rightshoulder:b11,lefttrigger:b5,righttrigger:a5,",
            "leftshoulder:b10,rightshoulder:b5,lefttrigger:a2,righttrigger:b4,",
            "leftshoulder:b4,rightshoulder:b11,lefttrigger:b5,righttrigger:b4,",
            "leftshoulder:b10,rightshoulder:b5,lefttrigger:b5,righttrigger:b4,",
        };
        for (String edit : edits) {
            String sdl = "030000005e0400008902000000000000,Partial,a:b0,b:b1,back:b7,start:b6,"
                    + edit + "leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,\n";
            GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
            assertEquals(edit, 4, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
            assertEquals(edit, 5, find(driver, Gamepad.GAMEPAD_RSHOULDER).getIndex());
            assertEquals(edit, GamepadType.GAMEPAD_TYPE_AXIS, find(driver, Gamepad.GAMEPAD_LTRIGGER).getType());
            assertEquals(edit, GamepadType.GAMEPAD_TYPE_AXIS, find(driver, Gamepad.GAMEPAD_RTRIGGER).getType());
        }
    }

    // A blank duplicate cannot erase the physical source of an earlier valid binding.
    @Test
    public void testRepeatedLegacyXboxButton() throws Exception {
        String sdl = "030000005e0400008902000000000000,Edited,a:b0,b:b1,x:b7,x:,back:b2,start:b6,"
                + "leftshoulder:b10,rightshoulder:b11,lefttrigger:b5,righttrigger:b4,"
                + "leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(6, find(driver, Gamepad.GAMEPAD_RPAD_LEFT).getIndex());
    }

    // An already-corrected control and a third action can occupy both sources of a pair.
    @Test
    public void testLegacyXboxButtonRotation() throws Exception {
        String sdl = "030000005e0400000202000000000000,Rotated,a:b0,b:b1,x:b7,back:b6,start:b2,"
                + "y:b5,leftshoulder:b4,rightshoulder:b3,lefttrigger:b10,righttrigger:b11,"
                + "leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(6, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(7, find(driver, Gamepad.GAMEPAD_RPAD_LEFT).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_RPAD_UP).getIndex());

        sdl = "030000005e0400008702000000000000,Rotated,a:b0,b:b1,x:b10,back:b7,start:b6,"
                + "lefttrigger:b7,righttrigger:b2,leftx:a0,lefty:a1,rightx:a3,righty:a4,platform:Windows,\n";
        driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(6, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_RPAD_LEFT).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
    }

    // Dropping any subset of controls must not change the source of a surviving control.
    @Test
    public void testLegacyXboxControlOmissions() throws Exception {
        String[] controls = { "back", "start", "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger" };
        String database;
        try (InputStream stream = GamepadConverterTest.class.getResourceAsStream("/builtins/input/gamecontrollerdb.txt")) {
            database = new String(stream.readAllBytes(), StandardCharsets.UTF_8);
        }
        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(database, "windows"));
        for (String product : List.of("0202", "8702", "8902")) {
            GamepadMapRuntime stock = findByGuid(maps, "030000005e040000" + product + "000000000000");
            GamepadMapRuntime swapped = windowsMapping(swapControls(stock.getRawMapping(), "y", "lefttrigger"));
            assertXInputTriggerAxis(swapped, Gamepad.GAMEPAD_RPAD_UP, 4);
            for (GamepadMapRuntime full : List.of(stock, swapped)) {
                for (int mask = 1; mask < (1 << controls.length); ++mask) {
                    String row = full.getRawMapping();
                    List<Gamepad> removed = new ArrayList<>();
                    for (int i = 0; i < controls.length; ++i) {
                        if ((mask & (1 << i)) != 0) {
                            row = row.replaceAll("," + controls[i] + ":[^,]*,", ",");
                            removed.add(Gamepad.valueOf(GamepadConverter.getDefoldInput(controls[i])));
                        }
                    }
                    assertOnlyInputsRemoved(full, windowsMapping(row), removed.toArray(Gamepad[]::new));
                }
            }
        }
    }

    // An explicit SDL packet overrides the device's historical button numbering.
    @Test
    public void testLegacyXboxExplicitLayout() throws Exception {
        String row = "030000005e0400008902000000000000,Custom,y:b4,back:b7,start:b6,platform:Windows,";
        GamepadMapRuntime legacy = windowsMapping(row);
        assertXInputTriggerAxis(legacy, Gamepad.GAMEPAD_RPAD_UP, 5);
        assertEquals(6, find(legacy, Gamepad.GAMEPAD_BACK).getIndex());
        GamepadMapRuntime sdl = windowsMapping(row + "defold:xinput,");
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(sdl, Gamepad.GAMEPAD_RPAD_UP).getType());
        assertEquals(4, find(sdl, Gamepad.GAMEPAD_RPAD_UP).getIndex());
        assertEquals(7, find(sdl, Gamepad.GAMEPAD_BACK).getIndex());
    }

    // The alternate packet comes from the hardware profile and survives explicit layout overrides and swaps.
    @Test
    public void testDirectInputButtonOrder() throws Exception {
        for (String product : List.of("0202", "8702", "8902")) {
            int lb = product.equals("8902") ? 10 : 5;
            int rb = product.equals("8902") ? 11 : 4;
            String prefix = "030000005e040000" + product + "000000000000,Pad,";
            String suffix = "platform:Windows,";
            String sdl = prefix + "y:b4,back:b7,start:b6,defold:xinput," + suffix;
            String hid = prefix + "y:b8,back:b5,start:b4,defold:xinput-hid," + suffix;
            assertEquals(List.of(0, 1, 2, 3, lb, rb, 7, 6, 8, 9), windowsMapping(sdl).getDirectInputButtonsList());
            assertEquals(List.of(0, 1, 2, 3, 7, 6, 8, 9, lb, rb), windowsMapping(hid).getDirectInputButtonsList());
            assertEquals(windowsMapping(sdl).getDirectInputButtonsList(),
                    windowsMapping(sdl.replace("back:b7,start:b6,", "")).getDirectInputButtonsList());
            assertEquals(0, windowsMapping(prefix + "y:b4,defold:directinput," + suffix).getDirectInputButtonsCount());
        }
    }

    // Every two-button edit of a shipped Xbox row must leave ten distinct buttons and two independent triggers.
    @Test
    public void testLegacyXboxButtonEdits() throws Exception {
        String[] controls = { "a", "b", "x", "y", "leftshoulder", "rightshoulder", "back", "start", "leftstick", "rightstick", "lefttrigger", "righttrigger" };
        String database;
        try (InputStream stream = GamepadConverterTest.class.getResourceAsStream("/builtins/input/gamecontrollerdb.txt")) {
            database = new String(stream.readAllBytes(), StandardCharsets.UTF_8);
        }
        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(database, "windows"));
        for (String product : new String[] { "0202", "8702", "8902" }) {
            GamepadMapRuntime row = findByGuid(maps, "030000005e040000" + product + "000000000000");
            for (int i = 0; i < controls.length; ++i) {
                for (int j = i + 1; j < controls.length; ++j) {
                    String edited = row.getRawMapping().replace("," + controls[i] + ":", ",swap:")
                                .replace("," + controls[j] + ":", "," + controls[i] + ":")
                                .replace(",swap:", "," + controls[j] + ":");
                    GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(edited, "windows")).getMappings(0);
                    String edit = product + " " + controls[i] + " / " + controls[j];
                    assertEquals(edit, GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, driver.getLayout());
                    boolean[] used = new boolean[controls.length];
                    for (String control : controls) {
                        GamepadMapEntry entry = find(driver, Gamepad.valueOf(GamepadConverter.getDefoldInput(control)));
                        int index = entry.getIndex();
                        if (entry.getType() == GamepadType.GAMEPAD_TYPE_AXIS) {
                            assertTrue(edit, index == 4 || index == 5);
                            assertHasModifier(entry, GamepadModifier.GAMEPAD_MODIFIER_SCALE);
                            index += 6;
                        } else {
                            assertEquals(edit, GamepadType.GAMEPAD_TYPE_BUTTON, entry.getType());
                            assertTrue(edit, index < 10);
                        }
                        assertFalse(edit + " duplicates " + control, used[index]);
                        used[index] = true;
                    }
                }
            }
        }
    }

    // An extended Xbox button describes the same physical source even when its partner is skipped.
    @Test
    public void testSparseLegacyTriggerSwap() throws Exception {
        String row = "030000005e0400000202000000000000,Xbox Controller,y:b3,lefttrigger:b10,righttrigger:b11,platform:Windows,";
        String left = swapControls(row, "y", "lefttrigger");
        String right = swapControls(row, "y", "righttrigger");
        assertOnlyInputsRemoved(windowsMapping(left), windowsMapping(left.replace("righttrigger:b11,", "")), Gamepad.GAMEPAD_RTRIGGER);
        assertOnlyInputsRemoved(windowsMapping(right), windowsMapping(right.replace("lefttrigger:b10,", "")), Gamepad.GAMEPAD_LTRIGGER);
    }

    // A generic XInput mapping may deliberately reverse both button pairs while using legacy trigger notation.
    @Test
    public void testCustomXInputWithButtonTriggers() throws Exception {
        String sdl = "xinput,Custom,leftshoulder:b5,rightshoulder:b4,back:b7,start:b6,"
                + "lefttrigger:b10,righttrigger:b11,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(7, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(6, find(driver, Gamepad.GAMEPAD_START).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_RSHOULDER).getIndex());
    }

    // Clearing a button binding must not synthesize a default action.
    @Test
    public void testUnboundXInputButtons() throws Exception {
        String sdl = "xinput,Custom,a:b0,back:,leftshoulder:,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertMissingInput(driver, Gamepad.GAMEPAD_BACK);
        assertMissingInput(driver, Gamepad.GAMEPAD_LSHOULDER);
    }

    // Exercise both Stratus Duo XInput GUIDs from the shipped database and the separate DirectInput model.
    @Test
    public void testWindowsStratusDuoPacketLayouts() throws Exception {
        String database;
        try (InputStream stream = GamepadConverterTest.class.getResourceAsStream("/builtins/input/gamecontrollerdb.txt")) {
            database = new String(stream.readAllBytes(), StandardCharsets.UTF_8);
        }

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(database, "x86_64-win32"));
        for (String guid : new String[] { "03000000381000003014000000000000", "03000000381000003114000000000000" }) {
            GamepadMapRuntime driver = findByGuid(maps, guid);
            assertHasModifier(find(driver, Gamepad.GAMEPAD_LTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_SCALE);
            assertHasModifier(find(driver, Gamepad.GAMEPAD_RSTICK_UP), GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
            assertEquals(5, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());

            // DecodeWin32XInput emits LX, LY, RX, RY, LT, RT. Move one control at a time.
            assertXInputAxes(driver, new float[] { 0, 0, 0, 0, -1, -1 }, 0, 0, 0);
            assertXInputAxes(driver, new float[] { 0, 0, 0, 0, 1, -1 }, 1, 0, 0);
            assertXInputAxes(driver, new float[] { 0, 0, 1, 0, -1, -1 }, 0, 1, 0);
            assertXInputAxes(driver, new float[] { 0, 0, 0, -1, -1, -1 }, 0, 0, 1);
            assertMissingInput(driver, Gamepad.GAMEPAD_GUIDE);
        }

        GamepadMapRuntime direct = findByGuid(maps, "03000000110100003114000000000000");
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(direct, Gamepad.GAMEPAD_LTRIGGER).getType());
        assertEquals(8, find(direct, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, find(direct, Gamepad.GAMEPAD_RTRIGGER).getType());
        assertEquals(9, find(direct, Gamepad.GAMEPAD_RTRIGGER).getIndex());
        assertEquals(3, find(direct, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(4, find(direct, Gamepad.GAMEPAD_RSTICK_UP).getIndex());
    }

    @Test
    public void testConvertXboxMappingToGameInputPacketLayout() throws Exception {
        String sdl = "030000005e040000fd02000000000000,Xbox One Controller,a:b3,b:b4,x:b5,y:b6,back:b2,start:b1,leftstick:b13,rightstick:b14,leftshoulder:b11,rightshoulder:b12,dpup:b7,dpdown:b8,dpleft:b9,dpright:b10,leftx:a0,lefty:a1,rightx:a2,righty:a3,lefttrigger:a4,righttrigger:a5,platform:Xbox,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-xbone"));
        GamepadMapRuntime driver = maps.getMappings(0);

        assertEquals("Xbox One Controller", driver.getDevice());
        assertMappingGuid(driver, "030000005e040000fd02000000000000");
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_RPAD_RIGHT).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_RPAD_LEFT).getIndex());
        assertEquals(6, find(driver, Gamepad.GAMEPAD_RPAD_UP).getIndex());
        assertEquals(1, find(driver, Gamepad.GAMEPAD_START).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(13, find(driver, Gamepad.GAMEPAD_LSTICK_CLICK).getIndex());
        assertEquals(14, find(driver, Gamepad.GAMEPAD_RSTICK_CLICK).getIndex());

        GamepadMapEntry dpadUp = find(driver, Gamepad.GAMEPAD_LPAD_UP);
        assertEquals(GamepadType.GAMEPAD_TYPE_BUTTON, dpadUp.getType());
        assertEquals(7, dpadUp.getIndex());

        assertEquals(4, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
    }

    @Test
    public void testConvertSignedAxisBindings() throws Exception {
        String sdl = "03000000000000000000000000000000,Axis Dpad,dpdown:+a1,dpleft:-a0,dpright:+a0,dpup:-a1,platform:Linux,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "arm64-linux"));
        GamepadMapRuntime driver = maps.getMappings(0);

        GamepadMapEntry left = find(driver, Gamepad.GAMEPAD_LPAD_LEFT);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, left.getType());
        assertEquals(0, left.getIndex());
        assertHasModifier(left, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertHasModifier(left, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);

        GamepadMapEntry right = find(driver, Gamepad.GAMEPAD_LPAD_RIGHT);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, right.getType());
        assertEquals(0, right.getIndex());
        assertHasModifier(right, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
    }

    @Test
    public void testConvertSignedStickAxisBindings() throws Exception {
        String sdl = "030000005e0400008e02000014010000,Xbox 360 Controller,leftx:-a0,leftx:+a0,lefty:+a1,lefty:-a1,platform:Linux,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "arm64-linux"));
        GamepadMapRuntime driver = maps.getMappings(0);

        assertEquals(4, driver.getMapCount());

        GamepadMapEntry left = find(driver, Gamepad.GAMEPAD_LSTICK_LEFT);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, left.getType());
        assertEquals(0, left.getIndex());
        assertHasModifier(left, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertHasModifier(left, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);

        GamepadMapEntry right = find(driver, Gamepad.GAMEPAD_LSTICK_RIGHT);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, right.getType());
        assertEquals(0, right.getIndex());
        assertHasModifier(right, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
        assertMissingModifier(right, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);

        GamepadMapEntry down = find(driver, Gamepad.GAMEPAD_LSTICK_DOWN);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, down.getType());
        assertEquals(1, down.getIndex());
        assertHasModifier(down, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
        assertMissingModifier(down, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);

        GamepadMapEntry up = find(driver, Gamepad.GAMEPAD_LSTICK_UP);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, up.getType());
        assertEquals(1, up.getIndex());
        assertHasModifier(up, GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertHasModifier(up, GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
    }

    @Test
    public void testConvertSdlMappingKeepsRawPacketLayoutOnLinux() throws Exception {
        String sdl = "03000000000000000000000000000001,Test Pad,a:b1,lefttrigger:a2,platform:Linux,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "arm64-linux"));
        GamepadMapRuntime driver = maps.getMappings(0);

        assertEquals("Test Pad", driver.getDevice());
        assertEquals(1, find(driver, Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
    }

    @Test
    public void testConvertSdlMacosMappingKeepsPhysicalPacketLayout() throws Exception {
        String sdl = "03000000000000000000000000000001,Simple Pad,a:b1,leftshoulder:b4,rightshoulder:b5,lefttrigger:a2,platform:Mac OS X,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-macos"));
        GamepadMapRuntime driver = maps.getMappings(0);

        assertEquals("Simple Pad", driver.getDevice());
        assertEquals(1, find(driver, Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_RSHOULDER).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
    }

    @Test
    public void testConvertSdlMacosIOHIDMappingKeepsPhysicalPacketLayout() throws Exception {
        String sdl = "0300a769c82d00001b30000001000000,8BitDo Ultimate 2C,a:b0,b:b1,back:b10,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b12,leftshoulder:b6,leftstick:b13,lefttrigger:a5,leftx:a0,lefty:a1,paddle1:b5,paddle2:b2,rightshoulder:b7,rightstick:b14,righttrigger:a4,rightx:a2,righty:a3,start:b11,x:b3,y:b4,platform:Mac OS X,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "arm64-macos"));
        GamepadMapRuntime driver = maps.getMappings(0);

        assertMappingGuid(driver, "0300a769c82d00001b30000001000000");
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RPAD_LEFT).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_RPAD_UP).getIndex());
        assertEquals(6, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(7, find(driver, Gamepad.GAMEPAD_RSHOULDER).getIndex());
        assertEquals(13, find(driver, Gamepad.GAMEPAD_LSTICK_CLICK).getIndex());
        assertEquals(14, find(driver, Gamepad.GAMEPAD_RSTICK_CLICK).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
    }

    @Test
    public void testConvertUpstreamSdl8BitDoUltimate2CMacosMappingKeepsPhysicalPacketLayout() throws Exception {
        String sdl = "03000000c82d00001b30000001000000,8BitDo Ultimate 2C,a:b0,b:b1,back:b10,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b12,leftshoulder:b6,leftstick:b13,lefttrigger:a5,leftx:a0,lefty:a1,paddle1:b5,paddle2:b2,rightshoulder:b7,rightstick:b14,righttrigger:a4,rightx:a2,righty:a3,start:b11,x:b3,y:b4,platform:Mac OS X,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "arm64-macos"));
        GamepadMapRuntime driver = maps.getMappings(0);

        assertMappingGuid(driver, "03000000c82d00001b30000001000000");
        assertEquals(sdl.trim(), driver.getRawMapping());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RPAD_LEFT).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_RPAD_UP).getIndex());
        assertEquals(10, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(11, find(driver, Gamepad.GAMEPAD_START).getIndex());
        assertEquals(13, find(driver, Gamepad.GAMEPAD_LSTICK_CLICK).getIndex());
        assertEquals(14, find(driver, Gamepad.GAMEPAD_RSTICK_CLICK).getIndex());
        assertEquals(6, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(7, find(driver, Gamepad.GAMEPAD_RSHOULDER).getIndex());
        assertEquals(12, find(driver, Gamepad.GAMEPAD_GUIDE).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());
    }

    @Test
    public void testConvertCanonicalSdlXbox360MacosMapping() throws Exception {
        String sdl = "030000005e0400008e02000014010000,Xbox 360 Controller,a:b0,b:b1,x:b2,y:b3,back:b4,guide:b10,start:b5,leftstick:b6,rightstick:b7,leftshoulder:b8,rightshoulder:b9,dpup:h0.1,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,leftx:a0,lefty:a1,rightx:a2,righty:a3,lefttrigger:a4,righttrigger:a5,platform:Mac OS X,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-macos"));
        GamepadMapRuntime driver = maps.getMappings(0);

        assertEquals("Xbox 360 Controller", driver.getDevice());
        assertMappingGuid(driver, "030000005e0400008e02000014010000");

        assertEquals(4, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_START).getIndex());
        assertEquals(8, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(9, find(driver, Gamepad.GAMEPAD_RSHOULDER).getIndex());
        assertEquals(10, find(driver, Gamepad.GAMEPAD_GUIDE).getIndex());

        GamepadMapEntry dpadUp = find(driver, Gamepad.GAMEPAD_LPAD_UP);
        assertEquals(GamepadType.GAMEPAD_TYPE_HAT, dpadUp.getType());
        assertEquals(0, dpadUp.getIndex());
        assertEquals(1, dpadUp.getHatMask());

        assertEquals(2, find(driver, Gamepad.GAMEPAD_RSTICK_LEFT).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());

        assertHasModifier(find(driver, Gamepad.GAMEPAD_LSTICK_UP), GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertHasModifier(find(driver, Gamepad.GAMEPAD_RSTICK_UP), GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertHasModifier(find(driver, Gamepad.GAMEPAD_LTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_SCALE);
        assertHasModifier(find(driver, Gamepad.GAMEPAD_RTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_SCALE);
    }

    @Test
    public void testConvertUpstreamSdlDualSenseBluetoothMacosMappingKeepsPhysicalPacketLayout() throws Exception {
        String sdl = "050000004c050000e60c000000010000,PS5 Controller,a:b1,b:b2,back:b8,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b12,leftshoulder:b4,leftstick:b10,lefttrigger:a3,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b11,righttrigger:a4,rightx:a2,righty:a5,start:b9,touchpad:b13,x:b0,y:b3,platform:Mac OS X,\n";

        GamepadMapsRuntime maps = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-macos"));
        GamepadMapRuntime driver = maps.getMappings(0);

        assertEquals("PS5 Controller", driver.getDevice());
        assertMappingGuid(driver, "050000004c050000e60c000000010000");

        assertEquals(1, find(driver, Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_RPAD_RIGHT).getIndex());
        assertEquals(0, find(driver, Gamepad.GAMEPAD_RPAD_LEFT).getIndex());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RPAD_UP).getIndex());
        assertEquals(8, find(driver, Gamepad.GAMEPAD_BACK).getIndex());
        assertEquals(9, find(driver, Gamepad.GAMEPAD_START).getIndex());
        assertEquals(10, find(driver, Gamepad.GAMEPAD_LSTICK_CLICK).getIndex());
        assertEquals(11, find(driver, Gamepad.GAMEPAD_RSTICK_CLICK).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(5, find(driver, Gamepad.GAMEPAD_RSHOULDER).getIndex());
        assertEquals(12, find(driver, Gamepad.GAMEPAD_GUIDE).getIndex());

        GamepadMapEntry dpadUp = find(driver, Gamepad.GAMEPAD_LPAD_UP);
        assertEquals(GamepadType.GAMEPAD_TYPE_HAT, dpadUp.getType());
        assertEquals(0, dpadUp.getIndex());
        assertEquals(1, dpadUp.getHatMask());

        assertEquals(2, find(driver, Gamepad.GAMEPAD_RSTICK_LEFT).getIndex());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_RTRIGGER).getIndex());

        assertHasModifier(find(driver, Gamepad.GAMEPAD_LSTICK_UP), GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertHasModifier(find(driver, Gamepad.GAMEPAD_RSTICK_UP), GamepadModifier.GAMEPAD_MODIFIER_NEGATE);
        assertHasModifier(find(driver, Gamepad.GAMEPAD_LTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_SCALE);
        assertHasModifier(find(driver, Gamepad.GAMEPAD_RTRIGGER), GamepadModifier.GAMEPAD_MODIFIER_SCALE);
    }

    @Test
    public void testGamepadBuilderCombinesGamepadsAndGamepadDb() throws Exception {
        String gamepads = "driver {\n"
                + "  device: \"Manual Pad\"\n"
                + "  platform: \"osx\"\n"
                + "  dead_zone: 0.2\n"
                + "  map { input: GAMEPAD_RPAD_DOWN type: GAMEPAD_TYPE_BUTTON index: 0 }\n"
                + "}\n"
                + "driver {\n"
                + "  device: \"Ignored Manual Pad\"\n"
                + "  platform: \"windows\"\n"
                + "  dead_zone: 0.2\n"
                + "  map { input: GAMEPAD_RPAD_DOWN type: GAMEPAD_TYPE_BUTTON index: 0 }\n"
                + "}\n";
        String gamepadDb = "03000000000000000000000000000001,SDL Pad,a:b1,platform:Mac OS X,\n"
                + "03000000000000000000000000000002,Ignored SDL Pad,a:b2,platform:Linux,\n";

        addFile("/pad.gamepads", gamepads);
        addFile("/gamecontrollerdb.txt", gamepadDb);
        getProject().setOption("platform", "x86_64-macos");

        Project project = getProject();
        project.getProjectProperties().putStringValue("input", "gamepad_deadzone", "0.35");
        Task task = project.createGamepadTask(getFileSystem().get("/gamecontrollerdb.txt"), getFileSystem().get("/pad.gamepads"));
        assertEquals(2, task.getInputs().size());
        assertEquals("gamecontrollerdb.txt", task.input(0).getPath());
        assertEquals("pad.gamepads", task.input(1).getPath());

        task.getBuilder().build(task);
        GamepadMapsRuntime maps = GamepadMapsRuntime.parseFrom(task.output(0).getContent());

        assertEquals(2, maps.getMappingsCount());
        assertEquals("SDL Pad", maps.getMappings(0).getDevice());
        assertEquals("Manual Pad", maps.getMappings(1).getDevice());
        assertEquals(1, find(maps.getMappings(0), Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
        assertFalse(maps.getMappings(0).hasDeadZone());
        assertTrue(maps.getMappings(0).hasRawMapping());
        assertFalse(maps.getMappings(1).hasRawMapping());
        assertEquals(0.2f, maps.getMappings(1).getDeadZone(), 0.0f);
    }

    @Test
    public void testGamepadBuilderWithOnlyGamepadDb() throws Exception {
        String gamepadDb = "03000000000000000000000000000001,SDL Pad,a:b1,platform:Mac OS X,\n"
                + "03000000000000000000000000000002,Ignored SDL Pad,a:b2,platform:Linux,\n";

        addFile("/gamecontrollerdb.txt", gamepadDb);
        getProject().setOption("platform", "x86_64-macos");

        Project project = getProject();
        Task task = project.createGamepadTask(getFileSystem().get("/gamecontrollerdb.txt"), null);
        assertEquals(1, task.getInputs().size());
        assertEquals("gamecontrollerdb.txt", task.input(0).getPath());
        assertEquals("build/gamecontrollerdb.gamepadsc", task.output(0).getPath());

        task.getBuilder().build(task);
        GamepadMapsRuntime maps = GamepadMapsRuntime.parseFrom(task.output(0).getContent());

        assertEquals(1, maps.getMappingsCount());
        assertEquals("SDL Pad", maps.getMappings(0).getDevice());
        assertEquals(1, find(maps.getMappings(0), Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
        assertFalse(maps.getMappings(0).hasDeadZone());
        assertTrue(maps.getMappings(0).hasRawMapping());
    }

    @Test
    public void testGamepadBuilderWithOnlyGamepads() throws Exception {
        String gamepads = "driver {\n"
                + "  device: \"Manual Pad\"\n"
                + "  platform: \"osx\"\n"
                + "  dead_zone: 0.2\n"
                + "  map { input: GAMEPAD_RPAD_DOWN type: GAMEPAD_TYPE_BUTTON index: 0 }\n"
                + "}\n"
                + "driver {\n"
                + "  device: \"Ignored Manual Pad\"\n"
                + "  platform: \"windows\"\n"
                + "  dead_zone: 0.2\n"
                + "  map { input: GAMEPAD_RPAD_DOWN type: GAMEPAD_TYPE_BUTTON index: 0 }\n"
                + "}\n";

        addFile("/pad.gamepads", gamepads);
        getProject().setOption("platform", "x86_64-macos");

        Project project = getProject();
        Task task = project.createGamepadTask(null, getFileSystem().get("/pad.gamepads"));
        assertEquals(1, task.getInputs().size());
        assertEquals("pad.gamepads", task.input(0).getPath());
        assertEquals("build/pad.gamepadsc", task.output(0).getPath());

        task.getBuilder().build(task);
        GamepadMapsRuntime maps = GamepadMapsRuntime.parseFrom(task.output(0).getContent());

        assertEquals(1, maps.getMappingsCount());
        assertEquals("Manual Pad", maps.getMappings(0).getDevice());
        assertEquals(0, find(maps.getMappings(0), Gamepad.GAMEPAD_RPAD_DOWN).getIndex());
        assertFalse(maps.getMappings(0).hasRawMapping());
        assertEquals(0.2f, maps.getMappings(0).getDeadZone(), 0.0f);
    }

    private static GamepadMapsRuntime parse(String textFormat) throws Exception {
        GamepadMapsRuntime.Builder builder = GamepadMapsRuntime.newBuilder();
        com.google.protobuf.TextFormat.merge(textFormat, builder);
        return builder.build();
    }

    private static void assertXInputTriggerAxis(GamepadMapRuntime driver, Gamepad input, int index) {
        GamepadMapEntry entry = find(driver, input);
        assertEquals(GamepadType.GAMEPAD_TYPE_AXIS, entry.getType());
        assertEquals(index, entry.getIndex());
        assertEquals(1, entry.getModCount());
        assertHasModifier(entry, GamepadModifier.GAMEPAD_MODIFIER_SCALE);
    }

    private static void assertXInputAxes(GamepadMapRuntime driver, float[] axes, float trigger, float right, float up) {
        String mapping = driver.getRawMapping();
        assertEquals(mapping, trigger, (axes[find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex()] + 1) / 2, 0.0f);
        assertEquals(mapping, right, axes[find(driver, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex()], 0.0f);
        assertEquals(mapping, up, -axes[find(driver, Gamepad.GAMEPAD_RSTICK_UP).getIndex()], 0.0f);
    }

    private static GamepadMapRuntime findByGuid(GamepadMapsRuntime maps, String guid) {
        for (GamepadMapRuntime driver : maps.getMappingsList()) {
            if (driver.getRawMapping().startsWith(guid + ",")) {
                return driver;
            }
        }
        throw new AssertionError("Missing gamepad GUID: " + guid);
    }

    private static GamepadMapEntry find(GamepadMapRuntime map, Gamepad input) {
        for (GamepadMapEntry entry : map.getMapList()) {
            if (entry.getInput() == input) {
                return entry;
            }
        }
        throw new AssertionError("Missing gamepad input: " + input);
    }

    private static void assertOnlyInputsRemoved(GamepadMapRuntime full, GamepadMapRuntime partial, Gamepad... missing) {
        List<GamepadMapEntry> expected = new ArrayList<>(full.getMapList());
        for (Gamepad input : missing) {
            expected.remove(find(full, input));
        }
        assertEquals(partial.getRawMapping(), full.getLayout(), partial.getLayout());
        assertEquals(partial.getRawMapping(), expected, partial.getMapList());
    }

    private static void assertMissingInput(GamepadMapRuntime map, Gamepad input) {
        for (GamepadMapEntry entry : map.getMapList()) {
            assertNotSame("Unexpected gamepad input: " + input, entry.getInput(), input);
        }
    }

    private static void assertHasModifier(GamepadMapEntry entry, GamepadModifier modifier) {
        for (int i = 0; i < entry.getModCount(); i++) {
            if (entry.getMod(i).getMod() == modifier) {
                return;
            }
        }
        fail("Missing modifier " + modifier + " for " + entry.getInput());
    }

    private static void assertMissingModifier(GamepadMapEntry entry, GamepadModifier modifier) {
        for (int i = 0; i < entry.getModCount(); i++) {
            assertNotSame("Unexpected modifier " + modifier + " for " + entry.getInput(), entry.getMod(i).getMod(), modifier);
        }
    }

    private static void assertMappingGuid(GamepadMapRuntime map, String guid) {
        assertTrue(map.hasRawMapping());
        assertTrue(map.getRawMapping().startsWith(guid + ","));
    }
}
