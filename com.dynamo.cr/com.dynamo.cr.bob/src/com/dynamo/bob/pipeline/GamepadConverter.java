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

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.StringReader;
import java.io.UncheckedIOException;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Shared utility for converting SDL gamecontrollerdb.txt format to Defold gamepad TextFormat.
 */
public final class GamepadConverter {

    private static final String SDL_TYPE_AXIS = "a";
    private static final String SDL_TYPE_BUTTON = "b";
    private static final String SDL_TYPE_HAT = "h";

    public static final String TYPE_AXIS_DDF = "GAMEPAD_TYPE_AXIS";
    public static final String TYPE_BUTTON_DDF = "GAMEPAD_TYPE_BUTTON";
    public static final String TYPE_HAT_DDF = "GAMEPAD_TYPE_HAT";

    // SDL logical button names to Defold input names.
    public static final Map<String, String> SDL_BUTTON_TO_INPUT = new HashMap<>();
    static {
        SDL_BUTTON_TO_INPUT.put("a", "GAMEPAD_RPAD_DOWN");
        SDL_BUTTON_TO_INPUT.put("b", "GAMEPAD_RPAD_RIGHT");
        SDL_BUTTON_TO_INPUT.put("x", "GAMEPAD_RPAD_LEFT");
        SDL_BUTTON_TO_INPUT.put("y", "GAMEPAD_RPAD_UP");
        SDL_BUTTON_TO_INPUT.put("back", "GAMEPAD_BACK");
        SDL_BUTTON_TO_INPUT.put("start", "GAMEPAD_START");
        SDL_BUTTON_TO_INPUT.put("guide", "GAMEPAD_GUIDE");
        SDL_BUTTON_TO_INPUT.put("leftshoulder", "GAMEPAD_LSHOULDER");
        SDL_BUTTON_TO_INPUT.put("rightshoulder", "GAMEPAD_RSHOULDER");
        SDL_BUTTON_TO_INPUT.put("leftstick", "GAMEPAD_LSTICK_CLICK");
        SDL_BUTTON_TO_INPUT.put("rightstick", "GAMEPAD_RSTICK_CLICK");
    }

    // SDL logical axis names to Defold negative/positive input names.
    public static final Map<String, String> SDL_AXIS_TO_INPUT = new HashMap<>();
    static {
        SDL_AXIS_TO_INPUT.put("-leftx", "GAMEPAD_LSTICK_LEFT");
        SDL_AXIS_TO_INPUT.put("+leftx", "GAMEPAD_LSTICK_RIGHT");
        SDL_AXIS_TO_INPUT.put("-lefty", "GAMEPAD_LSTICK_UP");
        SDL_AXIS_TO_INPUT.put("+lefty", "GAMEPAD_LSTICK_DOWN");
        SDL_AXIS_TO_INPUT.put("-rightx", "GAMEPAD_RSTICK_LEFT");
        SDL_AXIS_TO_INPUT.put("+rightx", "GAMEPAD_RSTICK_RIGHT");
        SDL_AXIS_TO_INPUT.put("-righty", "GAMEPAD_RSTICK_UP");
        SDL_AXIS_TO_INPUT.put("+righty", "GAMEPAD_RSTICK_DOWN");
        SDL_AXIS_TO_INPUT.put("lefttrigger", "GAMEPAD_LTRIGGER");
        SDL_AXIS_TO_INPUT.put("righttrigger", "GAMEPAD_RTRIGGER");
    }

    // SDL logical dpad names and physical hat bindings to Defold input names.
    public static final Map<String, String> SDL_HAT_TO_INPUT = new HashMap<>();
    static {
        SDL_HAT_TO_INPUT.put("dpup", "GAMEPAD_LPAD_UP");
        SDL_HAT_TO_INPUT.put("dpright", "GAMEPAD_LPAD_RIGHT");
        SDL_HAT_TO_INPUT.put("dpdown", "GAMEPAD_LPAD_DOWN");
        SDL_HAT_TO_INPUT.put("dpleft", "GAMEPAD_LPAD_LEFT");
        SDL_HAT_TO_INPUT.put("h0.1", "GAMEPAD_LPAD_UP");
        SDL_HAT_TO_INPUT.put("h0.2", "GAMEPAD_LPAD_RIGHT");
        SDL_HAT_TO_INPUT.put("h0.4", "GAMEPAD_LPAD_DOWN");
        SDL_HAT_TO_INPUT.put("h0.8", "GAMEPAD_LPAD_LEFT");
        SDL_HAT_TO_INPUT.put("h1.1", "GAMEPAD_RPAD_UP");
        SDL_HAT_TO_INPUT.put("h1.2", "GAMEPAD_RPAD_RIGHT");
        SDL_HAT_TO_INPUT.put("h1.4", "GAMEPAD_RPAD_DOWN");
        SDL_HAT_TO_INPUT.put("h1.8", "GAMEPAD_RPAD_LEFT");
    }

    private static final Map<String, String> CANONICAL_SDL_PACKET_BINDINGS = new HashMap<>();
    static {
        CANONICAL_SDL_PACKET_BINDINGS.put("a", "b0");
        CANONICAL_SDL_PACKET_BINDINGS.put("b", "b1");
        CANONICAL_SDL_PACKET_BINDINGS.put("x", "b2");
        CANONICAL_SDL_PACKET_BINDINGS.put("y", "b3");
        CANONICAL_SDL_PACKET_BINDINGS.put("back", "b4");
        CANONICAL_SDL_PACKET_BINDINGS.put("start", "b5");
        CANONICAL_SDL_PACKET_BINDINGS.put("leftstick", "b6");
        CANONICAL_SDL_PACKET_BINDINGS.put("rightstick", "b7");
        CANONICAL_SDL_PACKET_BINDINGS.put("leftshoulder", "b8");
        CANONICAL_SDL_PACKET_BINDINGS.put("rightshoulder", "b9");
        CANONICAL_SDL_PACKET_BINDINGS.put("guide", "b10");
        CANONICAL_SDL_PACKET_BINDINGS.put("misc1", "b11");
        CANONICAL_SDL_PACKET_BINDINGS.put("dpup", "h0.1");
        CANONICAL_SDL_PACKET_BINDINGS.put("dpright", "h0.2");
        CANONICAL_SDL_PACKET_BINDINGS.put("dpdown", "h0.4");
        CANONICAL_SDL_PACKET_BINDINGS.put("dpleft", "h0.8");
        CANONICAL_SDL_PACKET_BINDINGS.put("leftx", "a0");
        CANONICAL_SDL_PACKET_BINDINGS.put("+leftx", "+a0");
        CANONICAL_SDL_PACKET_BINDINGS.put("-leftx", "-a0");
        CANONICAL_SDL_PACKET_BINDINGS.put("lefty", "a1");
        CANONICAL_SDL_PACKET_BINDINGS.put("+lefty", "+a1");
        CANONICAL_SDL_PACKET_BINDINGS.put("-lefty", "-a1");
        CANONICAL_SDL_PACKET_BINDINGS.put("rightx", "a2");
        CANONICAL_SDL_PACKET_BINDINGS.put("+rightx", "+a2");
        CANONICAL_SDL_PACKET_BINDINGS.put("-rightx", "-a2");
        CANONICAL_SDL_PACKET_BINDINGS.put("righty", "a3");
        CANONICAL_SDL_PACKET_BINDINGS.put("+righty", "+a3");
        CANONICAL_SDL_PACKET_BINDINGS.put("-righty", "-a3");
        CANONICAL_SDL_PACKET_BINDINGS.put("lefttrigger", "a4");
        CANONICAL_SDL_PACKET_BINDINGS.put("righttrigger", "a5");
    }

    private static final String HEX_GUID_PATTERN = "^[0-9a-fA-F]{32}";
    private static final String XINPUT_GUID_PREFIX = "78696e707574"; // "xinput"
    private static final Map<String, String> SDL_GUID_ALIASES = new HashMap<>();
    static {
        SDL_GUID_ALIASES.put("xinput", XINPUT_GUID_PREFIX + "01000000000000000000");
    }

    private GamepadConverter() {}

    // Each control owns one destination, even when it came from a whole
    // stick. Keep the original SDL name for compatibility with old recordings.
    private record Control(String logical, String input, Binding source, boolean invert) {}

    private static final class SdlMapping {
        final String guid;
        final String name;
        final String mappings;
        final List<Control> controls;
        final String marker;

        SdlMapping(String guid, String name, String mappings, String platform) {
            this.guid = guid;
            this.name = name;
            this.mappings = mappings;

            // iOS supplies a canonical GameController packet. Other platforms
            // use the physical sources in the row, including signed halves.
            List<Control> parsed = new ArrayList<>();
            boolean canonical = "ios".equals(platform);
            String marker = null;
            String[] fields = mappings.split(",");
            for (String part : fields) {
                int colon = part.indexOf(':');
                if (colon >= 0 && "defold".equalsIgnoreCase(part.substring(0, colon).trim())) {
                    marker = part.substring(colon + 1).trim();
                }
            }

            for (String part : fields) {
                int colon = part.indexOf(':');
                if (colon < 0) {
                    continue;
                }

                String logical = part.substring(0, colon).trim().toLowerCase();
                if ("defold".equals(logical)) {
                    continue;
                }
                if (!isBidirectionalAxis(logical) && getDefoldInput(logical) == null) {
                    continue;
                }

                String source = canonical ? CANONICAL_SDL_PACKET_BINDINGS.get(logical) : part.substring(colon + 1).trim();
                Binding binding = source == null ? null : parseBinding(source);
                if (binding == null) {
                    continue;
                }

                if (!isBidirectionalAxis(logical)) {
                    parsed.add(new Control(logical, getDefoldInput(logical), binding, false));
                } else if (binding.signedDirection) {
                    // Tagged Windows recordings retain the source half.
                    // Pre-marker Bob selected compact destinations after inversion.
                    boolean windows = "windows".equals(platform);
                    boolean negative = windows && marker != null ? source.startsWith("-") : binding.negative;
                    String direction = (negative ? "-" : "+") + logical;
                    parsed.add(new Control(windows ? direction : logical, SDL_AXIS_TO_INPUT.get(direction), binding, false));
                } else {
                    parsed.add(new Control(logical, SDL_AXIS_TO_INPUT.get("-" + logical), binding, true));
                    parsed.add(new Control(logical, SDL_AXIS_TO_INPUT.get("+" + logical), binding, false));
                }
            }
            // Resolve overrides before choosing the source format. Otherwise a
            // discarded axis can affect both the range and the packet layout.
            if ("windows".equals(platform)) {
                Map<String, Control> byInput = new LinkedHashMap<>();
                for (Control control : parsed) {
                    byInput.put(control.input, control);
                }
                controls = List.copyOf(byInput.values());
            } else {
                controls = parsed;
            }
            this.marker = marker == null ? null : marker.toLowerCase(Locale.ROOT);
        }
    }

    /**
     * Get the SDL axis type identifier.
     */
    public static String getSDL_TYPE_AXIS() { return SDL_TYPE_AXIS; }

    /**
     * Get the SDL button type identifier.
     */
    public static String getSDL_TYPE_BUTTON() { return SDL_TYPE_BUTTON; }

    /**
     * Get the SDL hat type identifier.
     */
    public static String getSDL_TYPE_HAT() { return SDL_TYPE_HAT; }

    /**
     * Detect whether the given text content is in SDL gamecontrollerdb.txt format.
     */
    public static boolean isSdlFormat(String content) {
        if (content == null || content.isEmpty()) {
            return false;
        }

        try (BufferedReader reader = new BufferedReader(new StringReader(content))) {
            String line;
            while ((line = reader.readLine()) != null) {
                line = line.trim();
                if (line.isEmpty() || line.startsWith("#")) {
                    continue;
                }
                if (line.matches(HEX_GUID_PATTERN + ".*")) {
                    return true;
                }
            }
        } catch (IOException e) {
            return false;
        }

        return content.contains("platform:");
    }

    /**
     * Convert SDL gamecontrollerdb.txt content to Defold's editor .gamepads TextFormat.
     */
    public static String convertToDefoldFormat(String sdlContent, String platform) {
        String defoldPlatform = normalizePlatform(platform);
        List<SdlMapping> mappings = parseSdlMappings(sdlContent, defoldPlatform);

        StringBuilder sb = new StringBuilder();
        for (SdlMapping mapping : mappings) {
            sb.append("driver\n");
            sb.append("{\n");
            sb.append("    device: \"").append(escapeDefoldString(mapping.name)).append("\"\n");
            sb.append("    platform: \"").append(escapeDefoldString(defoldPlatform)).append("\"\n");
            sb.append("    dead_zone: 0\n");
            appendControls(sb, mapping, defoldPlatform, false);
            sb.append("}\n\n");
        }

        return sb.toString();
    }

    /**
     * Convert SDL gamecontrollerdb.txt content to Defold's runtime .gamepadsc TextFormat.
     */
    public static String convertToRuntimeFormat(String sdlContent, String platform) {
        String defoldPlatform = normalizePlatform(platform);
        List<SdlMapping> mappings = parseSdlMappings(sdlContent, defoldPlatform);

        StringBuilder sb = new StringBuilder();
        for (SdlMapping mapping : mappings) {
            sb.append("mappings\n");
            sb.append("{\n");
            sb.append("    device: \"").append(escapeDefoldString(mapping.name)).append("\"\n");
            String guid = resolveGuidAlias(mapping.guid);
            if (guid != null) {
                String rawMapping = guid + "," + mapping.name + "," + mapping.mappings;
                sb.append("    raw_mapping: \"").append(escapeDefoldString(rawMapping)).append("\"\n");
            }

            appendControls(sb, mapping, defoldPlatform, true);
            sb.append("}\n\n");
        }

        return sb.toString();
    }

    private static List<SdlMapping> parseSdlMappings(String content, String platform) {
        List<SdlMapping> result = new ArrayList<>();

        try (BufferedReader reader = new BufferedReader(new StringReader(content))) {
            String line;
            while ((line = reader.readLine()) != null) {
                line = line.trim();
                if (line.isEmpty() || line.startsWith("#")) {
                    continue;
                }

                SdlMapping parsed = parseSdlLine(line, platform);
                if (parsed != null) {
                    result.add(parsed);
                }
            }
        } catch (IOException e) {
            // silently skip parse errors for individual lines
        }

        return result;
    }

    private static SdlMapping parseSdlLine(String line, String platform) {
        int firstComma = line.indexOf(',');
        if (firstComma == -1) {
            return null;
        }

        String guid = line.substring(0, firstComma).trim();
        if (!isValidGuid(guid)) {
            return null;
        }

        String rest = line.substring(firstComma + 1);

        int secondComma = rest.indexOf(',');
        if (secondComma == -1) {
            return null;
        }

        String name = rest.substring(0, secondComma).trim();
        String mappings = rest.substring(secondComma + 1);

        return platformMatches(extractPlatform(mappings), platform) ? new SdlMapping(guid, name, mappings, platform) : null;
    }

    private static String extractPlatform(String mappings) {
        String[] parts = mappings.split(",");
        for (String part : parts) {
            part = part.trim();
            if (part.startsWith("platform:")) {
                return part.substring("platform:".length()).trim().replaceAll(",$", "");
            }
        }
        return "Windows"; // Default per SDL spec
    }

    static boolean platformMatches(String mappingPlatform, String targetPlatform) {
        if (targetPlatform == null) {
            return false;
        }

        String normalizedTarget = normalizePlatform(targetPlatform);
        String normalizedMapping = normalizePlatform(mappingPlatform);

        return normalizedTarget.equals(normalizedMapping);
    }

    static String normalizePlatform(String platform) {
        if (platform == null) {
            return "";
        }

        String normalized = platform.toLowerCase().trim();
        switch (normalized) {
            case "windows":
            case "win32":
                return "windows";
            case "mac os x":
            case "osx":
            case "macos":
                return "macos";
            case "linux":
                return "linux";
            case "ios":
                return "ios";
            case "android":
                return "android";
            case "web":
                return "web";
            case "switch":
                return "switch";
            case "playstation":
                return "playstation";
            case "xbox":
            case "xbone":
                return "xbox";
            default:
                if (normalized.endsWith("-win32")) {
                    return "windows";
                }
                if (normalized.endsWith("-macos")) {
                    return "macos";
                }
                if (normalized.endsWith("-linux")) {
                    return "linux";
                }
                if (normalized.endsWith("-ios")) {
                    return "ios";
                }
                if (normalized.endsWith("-android")) {
                    return "android";
                }
                if (normalized.endsWith("-web")) {
                    return "web";
                }
                if (normalized.endsWith("-nx64")) {
                    return "switch";
                }
                if (normalized.endsWith("-ps4") || normalized.endsWith("-ps5")) {
                    return "playstation";
                }
                if (normalized.endsWith("-xbone")) {
                    return "xbox";
                }
                return normalized;
        }
    }

    private static boolean isValidGuid(String guid) {
        return resolveGuidAlias(guid) != null;
    }

    private static String resolveGuidAlias(String guid) {
        if (guid == null) {
            return null;
        }

        if (guid.matches("[0-9a-fA-F]{32}")) {
            return guid;
        }

        return SDL_GUID_ALIASES.get(guid.toLowerCase());
    }

    private static void appendControls(StringBuilder sb, SdlMapping mapping, String platform, boolean runtime) {
        WindowsMapping windows = "windows".equals(platform) ? new WindowsMapping(mapping) : null;
        if (runtime && windows != null) {
            sb.append("    layout: GAMEPAD_LAYOUT_").append(windows.layout).append("\n");
            for (int button : windows.directInputButtons) {
                sb.append("    direct_input_buttons: ").append(button).append("\n");
            }
        }

        for (Control control : mapping.controls) {
            Binding source = control.source;
            if (windows != null) {
                source = windows.resolve(control);
                if (source == null) {
                    continue;
                }
            }

            boolean fullRange = !isBidirectionalAxis(control.logical) && (windows == null
                    ? isTrigger(control.logical) : windows.fullRange(control.logical, source));
            sb.append("    ").append(formatMapEntry(control.input, source, source.negative ^ control.invert, fullRange)).append("\n");
        }
    }

    // The DDF layout describes the packet the engine will deliver. The trigger
    // notation in the source file is independent of that packet's button order.
    private enum WindowsLayout {
        DEVICE_FALLBACK(null), DEVICE(null), DIRECTINPUT(null), SHARED_Z(null),
        XINPUT("4"), XINPUT_HID("4"), XINPUT_HID_EXACT("4"), SDL("2"), SDL_HID("2");

        final String leftTrigger;

        WindowsLayout(String leftTrigger) {
            this.leftTrigger = leftTrigger;
        }
    }

    // Source notation belongs to the recording. The same device can produce
    // both five-axis DirectInput and six-axis XInput mappings.
    private enum WindowsAxes {
        PHYSICAL, SDL_INDEPENDENT, SDL_SHARED_Z;

        static WindowsAxes decode(String marker, WindowsSources recording, WindowsLayout packet, WindowsProfile profile) {
            // SDL Raw Input puts both sticks before the triggers, just like GDC.
            if ("rawinput".equals(marker)) {
                return PHYSICAL;
            }
            if (packet != WindowsLayout.XINPUT && packet != WindowsLayout.SDL && packet != WindowsLayout.SDL_HID) {
                return PHYSICAL;
            }
            if ("xinput".equals(marker)) {
                return SDL_INDEPENDENT;
            }
            // A profile can define +a2 and -a2 as aliases for LT and RT.
            // Adding a whole-axis binding does not remove either alias.
            if (profile.sharedZ()) {
                return SDL_SHARED_Z;
            }
            // Other unmarked recordings support both SDL formats. A whole
            // Z or a sixth axis selects independent triggers.
            for (Binding source : recording.sources.values()) {
                if (axis(source, "5") || (axis(source, "2") && !source.signedDirection)) {
                    return SDL_INDEPENDENT;
                }
            }
            return SDL_SHARED_Z;
        }

        Binding resolve(Binding source, WindowsLayout packet) {
            if (this == SDL_SHARED_Z && source.signedDirection && axis(source, "2")) {
                return new Binding(SDL_TYPE_AXIS, source.negative ? "5" : packet.leftTrigger, false, false);
            }
            if (this == PHYSICAL || packet != WindowsLayout.XINPUT) {
                return source;
            }
            // SDL puts LT before the right stick. The normalized packet
            // puts both triggers after the sticks.
            String index = switch (source.index) {
                case "2" -> "4";
                case "3" -> "2";
                case "4" -> "3";
                default -> source.index;
            };
            return new Binding(SDL_TYPE_AXIS, index, source.negative, source.signedDirection);
        }
    }

    private record WindowsProfile(WindowsLayout layout, String sharedTriggerAxis, boolean guideButton, XboxButtons buttons) {
        boolean sharedZ() {
            return "2".equals(sharedTriggerAxis);
        }

        // This is the original device description, before project assignments.
        // Match physical source ranges even when the database reverses LT/RT.
        static WindowsProfile fromReference(String guid, SdlMapping row) {
            Map<String, Binding> sources = indexControls(row.controls);
            Binding left = sources.get("lefttrigger");
            Binding right = sources.get("righttrigger");
            boolean sticks = matchesStickAxis(sources, "leftx", "0") && matchesStickAxis(sources, "lefty", "1")
                    && sdlRightStick(sources);
            // Some profiles omit the positive sign on one half of a shared axis.
            String shared = left != null && SDL_TYPE_AXIS.equals(left.type) && axis(right, left.index)
                    && left.negative != right.negative && (left.signedDirection || right.signedDirection) ? left.index : null;
            if (sticks && (guid.startsWith("5e04", 8) || guid.equals("03000000381000003014000000000000")
                    || guid.equals("03000000381000003114000000000000"))) {
                boolean guide = row.controls.stream().anyMatch(GamepadConverter::isGuidePlaceholder);
                return new WindowsProfile(WindowsLayout.XINPUT, shared, guide, XboxButtons.fromReference(sources));
            }
            WindowsLayout layout;
            if ("2".equals(shared)) {
                layout = WindowsLayout.SHARED_Z;
            } else if (sources.values().stream().anyMatch(WindowsDatabase::extraButton)) {
                layout = WindowsLayout.DIRECTINPUT;
            } else if ((sticks || (recordedStickAxis(sources, "rightx", "3", false) == RecordedAxis.ABSENT
                    && recordedStickAxis(sources, "righty", "4", false) == RecordedAxis.ABSENT))
                    && independentTriggers(left, right)) {
                layout = WindowsLayout.SDL;
            } else if (hidRightStick(sources) && fullAxis(left, "4") && fullAxis(right, "5")) {
                layout = WindowsLayout.XINPUT_HID;
            } else if (left != null || right != null) {
                // Other trigger layouts in the reference describe DirectInput devices.
                // Only unlisted recordings can infer HID from reassigned triggers.
                layout = WindowsLayout.DIRECTINPUT;
            } else {
                layout = new WindowsSources(sources).physicalLayout();
            }
            return new WindowsProfile(layout, shared, false, XboxButtons.NONE);
        }

        private static boolean sdlRightStick(Map<String, Binding> sources) {
            return matchesStickAxis(sources, "rightx", "3") && matchesStickAxis(sources, "righty", "4");
        }

        private static boolean hidRightStick(Map<String, Binding> sources) {
            return matchesStickAxis(sources, "rightx", "2") && matchesStickAxis(sources, "righty", "3");
        }

        private static boolean independentTriggers(Binding left, Binding right) {
            if (left == null || right == null) {
                Binding trigger = left == null ? right : left;
                return (axis(trigger, "2") || axis(trigger, "5")) && !trigger.signedDirection;
            }
            return ((axis(left, "2") && axis(right, "5")) || (axis(left, "5") && axis(right, "2")))
                    && !left.signedDirection && !right.signedDirection;
        }
    }

    // Work from the surviving bindings. A whole physical stick can move to
    // either logical stick, while a single half of Z can still be an SDL trigger.
    private static final class WindowsSources {
        final Map<String, Binding> sources;
        final boolean extraButton;
        final boolean triggerOnZ;
        final boolean sixthAxisTrigger;
        final boolean centeredZ;
        final RecordedAxis rightX;
        final RecordedAxis rightY;
        final boolean swappedRightStick;

        WindowsSources(Map<String, Binding> sources) {
            this.sources = sources;
            extraButton = sources.values().stream().anyMatch(WindowsDatabase::extraButton);
            triggerOnZ = triggerAxis(sources, "2");
            sixthAxisTrigger = wholeTrigger("5");
            centeredZ = wholeStickAxis(sources, "2");
            rightX = recordedStickAxis(sources, "rightx", "2", sixthAxisTrigger);
            rightY = recordedStickAxis(sources, "righty", "3", sixthAxisTrigger);
            swappedRightStick = matchesStickAxis(sources, "rightx", "3") && matchesStickAxis(sources, "righty", "2");
        }

        boolean wholeTrigger(String index) {
            return fullAxis(sources.get("lefttrigger"), index) || fullAxis(sources.get("righttrigger"), index);
        }

        boolean usesAxis(String index) {
            return sources.values().stream().anyMatch(source -> axis(source, index));
        }

        boolean matchesRecordedX() {
            return rightX == RecordedAxis.MATCH && rightY != RecordedAxis.CONFLICT;
        }

        // A complete recording describes four centered axes and two endpoints.
        // Which action receives each physical axis is a separate choice.
        private boolean completeHidAxes() {
            return sixthAxisTrigger && wholeTrigger("4") && centeredZ && wholeStickAxis(sources, "3")
                    && wholeStickAxis(sources, "0") && wholeStickAxis(sources, "1");
        }

        // Axes 0, 1 and a whole trigger on 5 have the same indices in both
        // packets. They cannot establish a different order for the buttons.
        boolean commonTriggerAxes() {
            if (!sixthAxisTrigger) {
                return false;
            }
            for (var entry : sources.entrySet()) {
                Binding source = entry.getValue();
                if (isAxis(source) && !axis(source, "0") && !axis(source, "1")
                        && !(isTrigger(entry.getKey()) && fullAxis(source, "5"))) {
                    return false;
                }
            }
            return true;
        }

        // Without a known profile, require an independent trigger endpoint
        // before adapting the recording to a five-axis DirectInput packet.
        private boolean recordedHidAxes() {
            if (!sixthAxisTrigger || triggerOnZ) {
                return false;
            }
            if (matchesRecordedX() || swappedRightStick || completeHidAxes()) {
                return true;
            }
            if (rightX != RecordedAxis.ABSENT || rightY != RecordedAxis.MATCH) {
                return false;
            }
            // With right Y alone, a4 can still be the other whole trigger.
            for (var entry : sources.entrySet()) {
                Binding source = entry.getValue();
                boolean triggerOnAxis4 = isTrigger(entry.getKey()) && fullAxis(source, "4");
                if (axis(source, "2") || (axis(source, "4") && !triggerOnAxis4)) {
                    return false;
                }
            }
            return true;
        }

        private static boolean buttonPair(Binding a, Binding b, String low, String high) {
            return a != null && b != null && SDL_TYPE_BUTTON.equals(a.type) && SDL_TYPE_BUTTON.equals(b.type)
                    && ((low.equals(a.index) && high.equals(b.index)) || (high.equals(a.index) && low.equals(b.index)));
        }

        // Older recordings can have HID buttons and SDL axes. Match the
        // supplied button groups against the HID convention, ignoring holes.
        // A paired SDL swap still has other buttons in SDL order.
        boolean recordedButtons(boolean allowMissing) {
            boolean found = false;
            for (var entry : sources.entrySet()) {
                Binding source = entry.getValue();
                if (!SDL_TYPE_BUTTON.equals(source.type)) {
                    continue;
                }
                boolean match;
                switch (entry.getKey()) {
                    case "back", "start" -> match = "4".equals(source.index) || "5".equals(source.index);
                    case "leftstick", "rightstick" -> match = "6".equals(source.index) || "7".equals(source.index);
                    case "leftshoulder", "rightshoulder" -> match = "8".equals(source.index) || "9".equals(source.index);
                    default -> { continue; }
                }
                if (!match) {
                    return false;
                }
                found = true;
            }
            return found || allowMissing;
        }

        // Older physical rows can match the hardware GUID of a Raw Input
        // device when their sources are common or they establish HID order.
        // Partial groups are ambiguous, so retain only the exact match.
        WindowsLayout physicalLayout() {
            if (extraButton) {
                return WindowsLayout.DIRECTINPUT;
            }
            boolean hidAxes = recordedHidAxes();
            boolean rightStick = (rightX == RecordedAxis.MATCH && rightY == RecordedAxis.MATCH) || swappedRightStick;
            boolean requiresExactDevice = false;
            boolean commonAxes = true;
            boolean commonButtons = true;
            for (var entry : sources.entrySet()) {
                Binding source = entry.getValue();
                if (physicalStickOnTrigger(sources, entry.getKey(), source)) {
                    return WindowsLayout.DIRECTINPUT;
                }
                if (!hidAxes && isTrigger(entry.getKey())) {
                    // With the right stick on Z/Rx, a signed X/Y source is a left stick half.
                    // Like a button or hat it tells us nothing about the physical trigger axes.
                    boolean stickHalf = rightStick && centeredZ && source.signedDirection
                            && (axis(source, "0") || axis(source, "1"));
                    if (isAxis(source) && !stickHalf) {
                        return WindowsLayout.DIRECTINPUT;
                    }
                    requiresExactDevice = true;
                }
                if (SDL_TYPE_BUTTON.equals(source.type)) {
                    commonButtons &= switch (source.index) {
                        case "0", "1", "2", "3" -> true;
                        default -> false;
                    };
                } else if (SDL_TYPE_AXIS.equals(source.type)) {
                    String name = stickName(entry.getKey());
                    boolean right = "rightx".equals(name) || "righty".equals(name);
                    commonAxes &= axis(source, "0") || axis(source, "1")
                            || (rightStick && right && (axis(source, "2") || axis(source, "3")));
                }
            }
            // The recording uses HID indices even if DirectInput supplies a
            // five-axis sample. Only the recorded hardware may use this row.
            if (hidAxes) {
                return WindowsLayout.XINPUT_HID_EXACT;
            }
            boolean hidButtons = buttonPair(sources.get("back"), sources.get("start"), "4", "5")
                    || buttonPair(sources.get("leftstick"), sources.get("rightstick"), "6", "7")
                    || buttonPair(sources.get("leftshoulder"), sources.get("rightshoulder"), "8", "9");
            boolean compatible = !requiresExactDevice && commonAxes && (commonButtons || (hidButtons && recordedButtons(false)));
            return compatible ? WindowsLayout.DEVICE_FALLBACK : WindowsLayout.DEVICE;
        }
    }

    // Only the original database describes the packet before a player moves
    // or removes controls. Use the same reference for project and built-in rows.
    private static final class WindowsDatabase {
        private static final WindowsProfile GDC_XINPUT = new WindowsProfile(WindowsLayout.XINPUT_HID, null, false, XboxButtons.NONE);
        static final WindowsDatabase INSTANCE = new WindowsDatabase();

        final Map<String, WindowsProfile> profiles;
        final byte[] digest;

        private static InputStream openReference() {
            // Bob Light compiles the builtins themselves. Full Bob already bundles the public database.
            InputStream reference = GamepadConverter.class.getResourceAsStream("gamecontrollerdb.txt");
            return reference != null ? reference : GamepadConverter.class.getResourceAsStream("/builtins/input/gamecontrollerdb.txt");
        }

        private WindowsDatabase() {
            Map<String, WindowsProfile> result = new HashMap<>();
            try (var stream = openReference()) {
                if (stream == null) {
                    throw new IllegalStateException("Missing built-in controller database");
                }
                byte[] bytes = stream.readAllBytes();
                digest = MessageDigest.getInstance("SHA-256").digest(bytes);
                String database = new String(bytes, StandardCharsets.UTF_8);
                for (SdlMapping row : parseSdlMappings(database, "windows")) {
                    String guid = resolveGuidAlias(row.guid).toLowerCase(Locale.ROOT);
                    result.put(guid, WindowsProfile.fromReference(guid, row));
                }
            } catch (IOException e) {
                throw new UncheckedIOException(e);
            } catch (NoSuchAlgorithmException e) {
                throw new IllegalStateException(e);
            }
            result.put(SDL_GUID_ALIASES.get("xinput"), new WindowsProfile(WindowsLayout.XINPUT, null, false, XboxButtons.NONE));
            profiles = Map.copyOf(result);
        }

        private static boolean isRawInputGuid(String guid) {
            // Only USB hardware GUIDs have a driver tag. DirectInput can put
            // eleven name bytes and a NUL in the same space, including 'r', 0.
            return guid.startsWith("0300") && guid.endsWith("7200")
                    && !guid.startsWith("0000", 8) && guid.startsWith("0000", 12)
                    && !guid.startsWith("0000", 16) && guid.startsWith("0000", 20);
        }

        // Match GetGamepadConfigFromGuid in input.cpp. Only the lookup key changes.
        // Keep the driver signature and the complete original GUID in the asset.
        WindowsProfile find(String guid) {
            // GDC captured the same HID packet with a Raw Input identity or,
            // without hardware IDs, "xinput" + subtype + nine zero bytes.
            // The generic gamepad (01) already has an SDL profile above.
            if (isRawInputGuid(guid) || (guid.startsWith(XINPUT_GUID_PREFIX) && guid.endsWith("000000000000000000"))) {
                return profiles.getOrDefault(guid, GDC_XINPUT);
            }
            WindowsProfile profile = findWithOptionalCRC(guid);
            if (profile != null || guid.startsWith("6d", 28) || guid.startsWith("0000", 8) || guid.startsWith("0000", 16)) {
                return profile;
            }
            return findWithOptionalCRC(guid.substring(0, 24) + "0000" + guid.substring(28));
        }

        private WindowsProfile findWithOptionalCRC(String guid) {
            WindowsProfile profile = profiles.get(guid);
            return profile != null ? profile : profiles.get(guid.substring(0, 4) + "0000" + guid.substring(8));
        }

        static boolean extraButton(Binding binding) {
            return SDL_TYPE_BUTTON.equals(binding.type) && binding.index.length() > 1;
        }
    }

    // The reference database affects custom controller files as well as the built-in one.
    static byte[] windowsDatabaseDigest() {
        return WindowsDatabase.INSTANCE.digest.clone();
    }

    private static boolean isGuidePlaceholder(Control control) {
        return "guide".equals(control.logical) && SDL_TYPE_BUTTON.equals(control.source.type) && "10".equals(control.source.index);
    }

    private static Map<String, Binding> indexControls(List<Control> controls) {
        Map<String, Binding> sources = new HashMap<>();
        for (Control control : controls) {
            if (isGuidePlaceholder(control)) {
                continue;
            }
            String logical = control.logical;
            Binding source = control.source;
            if (isBidirectionalAxis(logical)) {
                // Both destinations survive independently after full-axis overrides.
                boolean negative = control.input.equals(SDL_AXIS_TO_INPUT.get("-" + logical));
                logical = (negative ? "-" : "+") + logical;
                source = new Binding(source.type, source.index, source.negative ^ control.invert,
                        source.signedDirection, source.hatMask);
            }
            sources.put(logical, source);
        }
        return sources;
    }

    private static boolean isAxis(Binding source) {
        return source != null && SDL_TYPE_AXIS.equals(source.type);
    }

    private static boolean axis(Binding source, String index) {
        return isAxis(source) && index.equals(source.index);
    }

    private static boolean fullAxis(Binding source, String index) {
        return axis(source, index) && !source.signedDirection;
    }

    // A pair and its signed halves describe the same physical stick.
    // An unsigned source on one direction can instead be an endpoint trigger.
    private static String stickName(String logical) {
        if (logical.startsWith("+") || logical.startsWith("-")) {
            logical = logical.substring(1);
        }
        return isBidirectionalAxis(logical) ? logical : null;
    }

    // XInput triggers rest at -1. A whole stick or its negative half on
    // either endpoint would fire at rest, even if a button replaced the
    // opposite direction. Older GDC could record LT as a positive half.
    private static boolean physicalStickOnTrigger(Map<String, Binding> sources, String logical, Binding source) {
        if (!axis(source, "4") && !axis(source, "5")) {
            return false;
        }
        String name = stickName(logical);
        if (name == null) {
            return false;
        }
        return source.negative
                || ("righty".equals(name) && axis(source, "4") && matchesStickAxis(sources, "rightx", "3"));
    }

    private static boolean triggerAxis(Map<String, Binding> sources, String index) {
        return axis(sources.get("lefttrigger"), index) || axis(sources.get("righttrigger"), index);
    }

    // Both signs of the same axis must survive on one destination after overrides.
    private static boolean wholeStickAxis(Map<String, Binding> sources, String index) {
        for (String name : List.of("leftx", "lefty", "rightx", "righty")) {
            Binding negative = sources.get("-" + name);
            Binding positive = sources.get("+" + name);
            if (axis(negative, index) && axis(positive, index) && negative.negative != positive.negative) {
                return true;
            }
        }
        return false;
    }

    private static boolean recordedEndpoint(Binding source) {
        return (axis(source, "4") || axis(source, "5")) && !source.negative;
    }

    private enum RecordedAxis { ABSENT, MATCH, CONFLICT }

    // Match GetRecordedStickAxis in the Windows HID driver. Buttons and hats
    // do not identify the axis order, even if they replace both directions.
    private static RecordedAxis recordedStickAxis(Map<String, Binding> sources, String name, String index, boolean endpoints) {
        Binding negative = sources.get("-" + name);
        Binding positive = sources.get("+" + name);
        boolean hasNegative = isAxis(negative) && !(endpoints && recordedEndpoint(negative));
        boolean hasPositive = isAxis(positive) && !(endpoints && recordedEndpoint(positive));
        if (!hasNegative && !hasPositive) {
            return RecordedAxis.ABSENT;
        }
        if ((hasNegative && !axis(negative, index)) || (hasPositive && !axis(positive, index))) {
            return RecordedAxis.CONFLICT;
        }
        return RecordedAxis.MATCH;
    }

    private static boolean matchesStickAxis(Map<String, Binding> sources, String name, String index) {
        return recordedStickAxis(sources, name, index, false) == RecordedAxis.MATCH;
    }

    private static final class WindowsMapping {
        final WindowsLayout layout;
        final boolean directRecording;
        final WindowsAxes axes;
        final Map<String, String> legacyButtons;
        final List<Integer> directInputButtons;

        WindowsMapping(SdlMapping mapping) {
            String guid = resolveGuidAlias(mapping.guid).toLowerCase(Locale.ROOT);
            directRecording = "directinput".equals(mapping.marker);

            WindowsSources recording = new WindowsSources(indexControls(mapping.controls));
            WindowsProfile profile = WindowsDatabase.INSTANCE.find(guid);
            layout = switch (mapping.marker == null ? "" : mapping.marker) {
                case "xinput", "rawinput" -> WindowsLayout.XINPUT;
                case "xinput-hid" -> WindowsLayout.XINPUT_HID;
                case "directinput" -> directLayout(profile, recording.sources);
                case "hid" -> recordedLayout(profile, recording);
                default -> legacyLayout(guid, profile, recording);
            };
            axes = WindowsAxes.decode(mapping.marker, recording, layout, profile);
            XboxButtons buttons = profile == null ? XboxButtons.NONE : profile.buttons;
            directInputButtons = buttons.directInputOrder(layout);
            legacyButtons = mapping.marker == null && profile != null && profile.layout == WindowsLayout.XINPUT && !profile.guideButton
                    && (layout == WindowsLayout.XINPUT || layout == WindowsLayout.SDL_HID)
                    ? profile.buttons.forProject(recording.sources, mapping.controls, layout) : Map.of();
        }

        boolean fullRange(String logical, Binding source) {
            if (source.signedDirection || !SDL_TYPE_AXIS.equals(source.type)) {
                return false;
            }
            if (layout.leftTrigger != null) {
                return axis(source, layout.leftTrigger) || axis(source, "5");
            }
            // New gdc recordings sign every half axis. Unmarked physical
            // mappings only specify full travel implicitly on trigger actions.
            return directRecording || isTrigger(logical);
        }

        // A DirectInput recording already describes the physical stick axes.
        // Only a centered Z between X/Y and Rx/Ry needs the XUSB convention.
        // The driver separately verifies the available axis usages.
        private static WindowsLayout directLayout(WindowsProfile profile, Map<String, Binding> sources) {
            // Moving a trigger to a stick can put both Z and Rx or Ry on
            // trigger actions. The original shared axis survives the swap.
            if (profile != null && profile.sharedTriggerAxis != null && !profile.sharedZ()) {
                return WindowsLayout.DIRECTINPUT;
            }
            boolean zTrigger = triggerAxis(sources, "2");
            boolean zHalf = false;
            boolean rx = false;
            boolean ry = false;
            for (var entry : sources.entrySet()) {
                Binding source = entry.getValue();
                zHalf |= axis(source, "2") && source.signedDirection;
                if (!axis(source, "3") && !axis(source, "4")) {
                    continue;
                }
                String name = stickName(entry.getKey());
                if (name == null) {
                    continue;
                }
                // Some sticks pair Z with Rx and put both triggers on Ry.
                // A moved trigger half does not make Ry part of the stick.
                if (!zTrigger && source.signedDirection
                        && (triggerAxis(sources, source.index) || !matchesStickAxis(sources, name, source.index))) {
                    continue;
                }
                rx |= axis(source, "3");
                ry |= axis(source, "4");
            }
            return zHalf && rx && ry ? WindowsLayout.SHARED_Z : WindowsLayout.DIRECTINPUT;
        }

        // Compatibility for recordings that predate driver-specific markers.
        // A stick on a trigger endpoint or a signed trigger on Z requires the physical packet.
        private static WindowsLayout recordedLayout(WindowsProfile profile, WindowsSources recording) {
            Map<String, Binding> sources = recording.sources;
            boolean endpoint = false;
            boolean shared = false;
            for (var entry : sources.entrySet()) {
                Binding source = entry.getValue();
                if (physicalStickOnTrigger(sources, entry.getKey(), source)) {
                    return directLayout(profile, sources);
                }
                shared |= isTrigger(entry.getKey()) && axis(source, "2") && source.signedDirection;
                endpoint |= axis(source, "5") || (axis(source, "4") && !source.signedDirection);
            }
            // A sixth axis or a whole endpoint distinguishes a moved stick
            // half from the five-axis format.
            if (endpoint && profile != null && profile.layout.leftTrigger != null) {
                return WindowsLayout.XINPUT_HID;
            }
            WindowsLayout physical = directLayout(profile, sources);
            return shared || physical == WindowsLayout.SHARED_Z ? physical : recording.physicalLayout();
        }

        private static WindowsLayout legacyLayout(String guid, WindowsProfile profile, WindowsSources recording) {
            // Preserve explicit database formats and the old generic XInput conversion.
            if (profile != null && profile.layout != WindowsLayout.XINPUT && profile.layout != WindowsLayout.SDL) {
                return profile.layout;
            }
            if (profile == null && guid.startsWith(XINPUT_GUID_PREFIX)) {
                return WindowsLayout.DIRECTINPUT;
            }
            boolean generic = guid.equals(SDL_GUID_ALIASES.get("xinput"));
            if (!generic && !recording.extraButton && recording.commonTriggerAxes()) {
                return WindowsLayout.XINPUT_HID_EXACT;
            }
            if (profile == null) {
                return recording.physicalLayout();
            }
            Map<String, Binding> sources = recording.sources;
            if (profile.layout == WindowsLayout.SDL && recording.extraButton) {
                return directLayout(profile, sources);
            }
            // A whole trigger on a4 or a centered stick on a2 distinguishes
            // a physical recording from SDL, regardless of the stick names.
            if (recording.wholeTrigger("4")) {
                return recordedLayout(profile, recording);
            }
            boolean recordedY = recording.rightY == RecordedAxis.MATCH;
            if (!recording.extraButton && !recording.triggerOnZ) {
                boolean sharedZ = profile.sharedZ() && !recording.usesAxis("5");
                // Both halves of shared Z can move to a stick. The SDL right
                // stick still identifies Ry when only its positive half remains.
                // Negative travel on a4 also identifies Ry after a reassignment.
                boolean centeredRy = sharedZ && (WindowsProfile.sdlRightStick(sources)
                        || sources.values().stream().anyMatch(source -> axis(source, "4") && source.negative));
                boolean partialX = recording.matchesRecordedX()
                        && (recording.sixthAxisTrigger || (recordedY && !sharedZ) || recording.recordedButtons(true));
                boolean recordedStick = recording.centeredZ || partialX || (recording.swappedRightStick && recording.sixthAxisTrigger);
                if (recordedStick && !centeredRy) {
                    return recordedLayout(profile, recording);
                }
            }
            // Old Bob normalized the generic XInput fallback, so its buttons still matter.
            boolean partialY = recordedY && recording.rightX == RecordedAxis.ABSENT && !recording.extraButton
                    && !recording.usesAxis("2") && !recording.usesAxis("4");
            if (partialY && (!generic || recording.recordedButtons(true))) {
                return WindowsLayout.XINPUT_HID_EXACT;
            }
            // A row with SDL axes can still use the recorded HID button order.
            return recording.recordedButtons(false) ? WindowsLayout.SDL_HID : profile.layout;
        }

        Binding resolve(Control control) {
            Binding source = control.source;
            if (SDL_TYPE_AXIS.equals(source.type)) {
                return axes.resolve(source, layout);
            }
            if (!SDL_TYPE_BUTTON.equals(source.type)) {
                return source;
            }
            // Guide is an action like any other. Older generic XInput rows
            // also use b10 as LT, except for the stock Guide placeholder.
            if (!legacyButtons.isEmpty() && !isGuidePlaceholder(control)) {
                String button = "b" + source.index;
                String translated = legacyButtons.getOrDefault(control.logical + ":" + button, legacyButtons.get(button));
                if (translated != null) {
                    return parseBinding(translated);
                }
            }
            // The emulated XInput packet has ten buttons. The next bits on
            // DirectInput can be synthesized from hats and are not buttons.
            if (WindowsDatabase.extraButton(source) && (layout == WindowsLayout.XINPUT || layout == WindowsLayout.XINPUT_HID
                    || layout == WindowsLayout.XINPUT_HID_EXACT || layout == WindowsLayout.SDL_HID)) {
                return null;
            }
            return source;
        }
    }

    // Old Xbox rows address shoulders, menu buttons and both triggers by
    // button number. Invert the original row once to translate a source to
    // its XInput address, regardless of which action uses it in a project.
    private record XboxButtons(Map<String, String> stock, Map<String, String> packet) {
        static final XboxButtons NONE = new XboxButtons(Map.of(), Map.of());
        static final Map<String, String> XINPUT = Map.of(
                "leftshoulder", "b4", "rightshoulder", "b5", "back", "b6", "start", "b7",
                "lefttrigger", "a4", "righttrigger", "a5");

        // A hardware profile can supply two packets. Invert the compiled
        // button order against the original device, before any project edits.
        private static final List<String> SDL_ORDER = List.of("a", "b", "x", "y", "leftshoulder",
                "rightshoulder", "back", "start", "leftstick", "rightstick");
        private static final List<String> HID_ORDER = List.of("a", "b", "x", "y", "back",
                "start", "leftstick", "rightstick", "leftshoulder", "rightshoulder");

        List<Integer> directInputOrder(WindowsLayout layout) {
            if (this == NONE) {
                // Older normalized assets omitted this table and require
                // recovery from the SDL row. Emit even the identity order.
                return layout == WindowsLayout.XINPUT ? List.of(0, 1, 2, 3, 4, 5, 6, 7, 8, 9) : List.of();
            }
            List<String> order = switch (layout) {
                case XINPUT, SDL -> SDL_ORDER;
                case XINPUT_HID, XINPUT_HID_EXACT, SDL_HID -> HID_ORDER;
                default -> List.of();
            };
            return order.stream().map(control -> Integer.parseInt(stock.get(control).substring(1))).toList();
        }

        private static Map<String, String> buttonSources(Map<String, Binding> bindings) {
            Map<String, String> buttons = new HashMap<>();
            for (var entry : bindings.entrySet()) {
                Binding binding = entry.getValue();
                if (SDL_TYPE_BUTTON.equals(binding.type)) {
                    buttons.put(entry.getKey(), "b" + binding.index);
                }
            }
            return buttons;
        }

        static XboxButtons fromReference(Map<String, Binding> bindings) {
            Map<String, String> stock = buttonSources(bindings);
            if (!stock.keySet().containsAll(XINPUT.keySet()) || !stock.keySet().containsAll(SDL_ORDER)) {
                return NONE;
            }
            Map<String, String> packet = new HashMap<>();
            for (var entry : XINPUT.entrySet()) {
                packet.put(stock.get(entry.getKey()), entry.getValue());
            }
            // One profile shares a button between Back and RT. Default to
            // Back unless the project disambiguates the two uses below.
            packet.put(stock.get("back"), XINPUT.get("back"));
            return new XboxButtons(Map.copyOf(stock), Map.copyOf(packet));
        }

        Map<String, String> forProject(Map<String, Binding> bindings, List<Control> controls, WindowsLayout layout) {
            // The generic ten-button XInput convention reserves the next two
            // source numbers for LT and RT. Resolve them in packet order,
            // even if the corresponding trigger actions have been removed.
            if (this == NONE || layout == WindowsLayout.SDL_HID) {
                return Map.of("b10", "a" + layout.leftTrigger, "b11", "a5");
            }
            // Independent trigger axes and Guide are outside the original
            // packet. Mixed rows can still use an extended legacy button.
            if (bindings.values().stream().noneMatch(WindowsDatabase::extraButton)
                    && controls.stream().anyMatch(c -> axis(c.source, "2") || axis(c.source, "5") || "guide".equals(c.logical))) {
                return Map.of();
            }

            Map<String, String> sources = buttonSources(bindings);
            Map<String, String> buttons = new HashMap<>(packet);
            keepConvertedPair(buttons, sources, "leftshoulder", "rightshoulder");
            String back = stock.get("back");
            boolean shared = back.equals(stock.get("righttrigger"));
            if (shared && back.equals(sources.get("back")) && !back.equals(sources.get("righttrigger"))) {
                buttons.put("back:" + back, XINPUT.get("back"));
                buttons.put(back, XINPUT.get("righttrigger"));
            } else {
                keepConvertedPair(buttons, sources, "back", "start");
                if (shared) {
                    buttons.put("righttrigger:" + back, XINPUT.get("righttrigger"));
                }
            }
            return buttons;
        }

        // Preserve projects that already converted a pair to XInput order.
        // If a correction overlaps an untouched source, distinguish the two
        // actions locally instead of changing every use of that button.
        private void keepConvertedPair(Map<String, String> buttons, Map<String, String> sources, String first, String second) {
            String low = XINPUT.get(first);
            String high = XINPUT.get(second);
            String a = sources.get(first);
            String b = sources.get(second);
            if (high.equals(stock.get(first)) && low.equals(stock.get(second))) {
                if (low.equals(a) || high.equals(b)) {
                    buttons.remove(low);
                    buttons.remove(high);
                    if (a != null && a.equals(b)) {
                        buttons.put(first + ":" + a, low);
                        buttons.put(second + ":" + b, high);
                    }
                }
            } else {
                if (!sources.containsValue(stock.get(first))) {
                    buttons.put(first + ":" + low, low);
                }
                if (!sources.containsValue(stock.get(second))) {
                    buttons.put(second + ":" + high, high);
                }
            }
        }
    }

    /**
     * Get Defold input name from an SDL logical control name.
     */
    public static String getDefoldInput(String sdlEntry) {
        String lookupKey = sdlEntry.trim().toLowerCase();
        if (lookupKey.startsWith("+") || lookupKey.startsWith("-")) {
            String axisInput = SDL_AXIS_TO_INPUT.get(lookupKey);
            if (axisInput != null) {
                return axisInput;
            }
            lookupKey = lookupKey.substring(1);
        }

        String buttonInput = SDL_BUTTON_TO_INPUT.get(lookupKey);
        if (buttonInput != null) {
            return buttonInput;
        }

        String axisInput = SDL_AXIS_TO_INPUT.get(lookupKey);
        if (axisInput != null) {
            return axisInput;
        }

        String hatInput = SDL_HAT_TO_INPUT.get(lookupKey);
        return hatInput;
    }

    private static boolean isBidirectionalAxis(String logical) {
        return logical.equals("leftx") || logical.equals("lefty") || logical.equals("rightx") || logical.equals("righty");
    }

    private static boolean isTrigger(String logical) {
        return logical.equals("lefttrigger") || logical.equals("righttrigger");
    }

    private static Binding parseBinding(String binding) {
        boolean negative = false;
        boolean invert = false;

        if (binding.endsWith("~")) {
            invert = true;
            binding = binding.substring(0, binding.length() - 1);
        }

        boolean signedDirection = binding.startsWith("+") || binding.startsWith("-");
        if (signedDirection) {
            negative = binding.startsWith("-");
            binding = binding.substring(1);
        }

        if (binding.startsWith(SDL_TYPE_AXIS)) {
            return new Binding(SDL_TYPE_AXIS, binding.substring(SDL_TYPE_AXIS.length()), negative ^ invert, signedDirection);
        }
        if (binding.startsWith(SDL_TYPE_BUTTON)) {
            return new Binding(SDL_TYPE_BUTTON, binding.substring(SDL_TYPE_BUTTON.length()), false, false);
        }
        if (binding.startsWith(SDL_TYPE_HAT)) {
            String[] hatParts = binding.substring(SDL_TYPE_HAT.length()).split("\\.");
            if (hatParts.length != 2) {
                return null;
            }
            return new Binding(SDL_TYPE_HAT, hatParts[0], false, false, hatParts[1]);
        }

        return null;
    }

    private static String formatMapEntry(String input, Binding binding, boolean negate, boolean trigger) {
        StringBuilder sb = new StringBuilder();
        sb.append("map { input: ").append(input);
        sb.append(" type: ").append(binding.getDefoldType());
        sb.append(" index: ").append(binding.index);

        if (negate) {
            sb.append(" mod { mod: GAMEPAD_MODIFIER_NEGATE }");
        }

        if (binding.type.equals(SDL_TYPE_AXIS)) {
            if (!trigger) {
                sb.append(" mod { mod: GAMEPAD_MODIFIER_CLAMP }");
            } else {
                sb.append(" mod { mod: GAMEPAD_MODIFIER_SCALE }");
            }
        }

        if (binding.type.equals(SDL_TYPE_HAT)) {
            sb.append(" hat_mask: ").append(binding.hatMask);
        }

        sb.append(" }");
        return sb.toString();
    }

    private static class Binding {
        public final String type;
        public final String index;
        public final boolean negative;
        public final boolean signedDirection;
        public final String hatMask;

        public Binding(String type, String index, boolean negative, boolean signedDirection) {
            this(type, index, negative, signedDirection, null);
        }

        public Binding(String type, String index, boolean negative, boolean signedDirection, String hatMask) {
            this.type = type;
            this.index = index;
            this.negative = negative;
            this.signedDirection = signedDirection;
            this.hatMask = hatMask;
        }

        public String getDefoldType() {
            if (type.equals(SDL_TYPE_AXIS)) {
                return TYPE_AXIS_DDF;
            }
            if (type.equals(SDL_TYPE_BUTTON)) {
                return TYPE_BUTTON_DDF;
            }
            return TYPE_HAT_DDF;
        }
    }

    private static String escapeDefoldString(String s) {
        return s.replace("\\", "\\\\")
                .replace("\"", "\\\"")
                .replace("\n", "\\n")
                .replace("\r", "\\r")
                .replace("\t", "\\t");
    }
}
