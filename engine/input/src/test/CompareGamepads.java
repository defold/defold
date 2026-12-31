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

import com.dynamo.bob.pipeline.GamepadBuilder;
import com.dynamo.input.proto.Input.Gamepad;
import com.dynamo.input.proto.Input.GamepadMapEntry;
import com.dynamo.input.proto.Input.GamepadMapRuntime;
import com.dynamo.input.proto.Input.GamepadMapsRuntime;
import com.dynamo.input.proto.Input.GamepadModifier;
import com.dynamo.input.proto.Input.GamepadType;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

// Run with the candidate Bob on the classpath. Compare the effective entries
// from two builds of the same database, including order and unbound controls.
class CompareGamepads {
    private static List<GamepadMapEntry> expectedControls(GamepadMapRuntime old) {
        String row = old.getRawMapping();
        boolean stratus = row.startsWith("03000000381000003014000000000000,")
                || row.startsWith("03000000381000003114000000000000,");
        List<GamepadMapEntry> entries = new ArrayList<>();
        for (GamepadMapEntry entry : old.getMapList()) {
            var expected = entry.toBuilder();
            if (stratus) {
                // Both Stratus Duo XInput profiles used SDL axis order on GLFW.
                if (entry.getInput() == Gamepad.GAMEPAD_GUIDE) {
                    continue;
                }
                if (entry.getType() == GamepadType.GAMEPAD_TYPE_AXIS) {
                    expected.setIndex(switch (entry.getIndex()) {
                        case 2 -> 4;
                        case 3 -> 2;
                        case 4 -> 3;
                        default -> entry.getIndex();
                    });
                }
            }
            String trigger = switch (entry.getInput()) {
                case GAMEPAD_LTRIGGER -> ",lefttrigger:";
                case GAMEPAD_RTRIGGER -> ",righttrigger:";
                default -> null;
            };
            // A physical half-axis starts at zero. Scaling gives a false
            // half press at rest. Xbox aliases already address separate axes.
            if (trigger != null && !row.startsWith("030000005e040000")
                    && (row.contains(trigger + "+a") || row.contains(trigger + "-a"))) {
                for (int i = 0; i < entry.getModCount(); ++i) {
                    if (entry.getMod(i).getMod() == GamepadModifier.GAMEPAD_MODIFIER_SCALE) {
                        expected.getModBuilder(i).setMod(GamepadModifier.GAMEPAD_MODIFIER_CLAMP);
                    }
                }
            }
            entries.add(expected.build());
        }
        return entries;
    }

    // Build each row in isolation. Several inputs deliberately have the same GUID.
    private static void buildFixtures(Path cases, Path output) throws Exception {
        Files.createDirectories(output);
        int count = 0;
        for (String line : Files.readAllLines(cases)) {
            String[] parts = line.split("\t", 2);
            if (parts.length != 2 || !parts[0].matches("[a-z0-9_]+")) {
                throw new IllegalArgumentException("Invalid fixture " + line);
            }
            byte[] row = (parts[1] + "\n").getBytes(StandardCharsets.UTF_8);
            byte[] data = GamepadBuilder.compile(null, null, parts[0] + ".txt", row, "x86_64-win32");
            if (GamepadMapsRuntime.parseFrom(data).getMappingsCount() != 1) {
                throw new AssertionError("Expected one mapping for " + parts[0]);
            }
            Files.write(output.resolve(parts[0] + ".gamepadsc"), data);
            ++count;
        }
        System.out.printf("Wrote %d fixtures to %s%n", count, output);
    }

    public static void main(String[] args) throws Exception {
        if (args.length == 3 && args[0].equals("--fixtures")) {
            buildFixtures(Path.of(args[1]), Path.of(args[2]));
            return;
        }
        if (args.length != 2) {
            throw new IllegalArgumentException("Supply two .gamepadsc files or --fixtures cases.tsv output-directory");
        }
        var baseline = GamepadMapsRuntime.parseFrom(Files.readAllBytes(Path.of(args[0])));
        var candidate = GamepadMapsRuntime.parseFrom(Files.readAllBytes(Path.of(args[1])));
        int count = baseline.getMappingsCount();
        if (count == 0 || count != candidate.getMappingsCount()) {
            throw new AssertionError("Expected the same nonempty database in both builds");
        }
        int corrected = 0;
        int unexpected = 0;
        for (int i = 0; i < count; ++i) {
            var old = baseline.getMappings(i);
            var current = candidate.getMappings(i);
            var expected = expectedControls(old);
            if (!old.getDevice().equals(current.getDevice()) || !old.getRawMapping().equals(current.getRawMapping())
                    || old.getDeadZone() != current.getDeadZone() || !expected.equals(current.getMapList())) {
                System.err.println("Unexpected change at row " + i + " " + old.getDevice() + " " + old.getRawMapping());
                ++unexpected;
            } else if (!old.getMapList().equals(expected)) {
                ++corrected;
            }
        }
        System.out.printf("%d mappings, %d intended corrections, %d unexpected differences%n", count, corrected, unexpected);
        if (unexpected != 0) {
            throw new AssertionError("Unclassified Windows mapping changes");
        }
    }
}
