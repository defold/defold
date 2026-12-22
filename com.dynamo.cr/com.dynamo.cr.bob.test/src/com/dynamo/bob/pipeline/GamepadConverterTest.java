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
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_HID, maps.getMappings(2).getLayout());
        assertEquals(3, find(maps.getMappings(2), Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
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
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_PHYSICAL, driver.getLayout());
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
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_PHYSICAL, driver.getLayout());
        assertEquals(8, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_RSTICK_UP).getIndex());
    }

    // A partial GDC recording may contain just the two swapped menu buttons.
    @Test
    public void testNumericXInputRecordingSwappedButtons() throws Exception {
        String sdl = "78696e70757401000000000000000000,Pad,back:b5,start:b4,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "windows")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_PHYSICAL, driver.getLayout());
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

    // A recorded DirectInput Z axis is neutral at its midpoint and has one trigger on each side.
    @Test
    public void testRecordedWindowsCombinedTriggers() throws Exception {
        String sdl = "030000005e0400008e02000000000000,Recorded Xbox,lefttrigger:+a2,righttrigger:-a2,"
                + "rightx:a3,righty:a4,defold:hid,platform:Windows,\n";
        GamepadMapRuntime driver = parse(GamepadConverter.convertToRuntimeFormat(sdl, "x86_64-win32")).getMappings(0);
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_HID, driver.getLayout());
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
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_PHYSICAL, driver.getLayout());
        assertEquals(2, find(driver, Gamepad.GAMEPAD_LTRIGGER).getIndex());
        assertEquals(3, find(driver, Gamepad.GAMEPAD_RSTICK_RIGHT).getIndex());
        assertEquals(4, find(driver, Gamepad.GAMEPAD_LSHOULDER).getIndex());
        assertEquals(GamepadMapLayout.GAMEPAD_LAYOUT_XINPUT, findByGuid(maps, "030000005e0400008e02000000000000").getLayout());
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
