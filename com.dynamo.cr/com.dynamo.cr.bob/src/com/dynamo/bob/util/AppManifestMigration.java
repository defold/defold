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

package com.dynamo.bob.util;

import com.dynamo.bob.Platform;
import java.util.ArrayList;
import java.util.Collection;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Set;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.regex.PatternSyntaxException;

public final class AppManifestMigration {

    // Shared by Bob and the editor. Only known engine libraries lost their lib
    // prefix; external and custom libraries must retain their original names.
    public static final Map<String, String> WINDOWS_LIBRARY_NAMES;

    // GLFW 2 backends are now compiled into the engine platform libraries.
    public static final Map<String, String> NATIVE_PLATFORM_LIBRARY_NAMES = Collections.unmodifiableMap(
            new HashMap<>(Map.of("dmglfw", "platform", "dmglfw_vulkan", "platform_vulkan")));

    private static final Set<String> TREMOLO_LIBRARIES = Set.of("tremolo", "libtremolo", "libtremolo.a", "tremolo.lib", "libtremolo.lib");
    // stb_vorbis was registered in the common SDK context. These families also registered Tremolo.
    private static final Set<String> TREMOLO_FAMILIES = Set.of("osx", "ios", "android");
    private static final String STB = "AudioDecoderStbVorbis";
    private static final String TREMOLO = "AudioDecoderTremolo";
    private static final String VORBIS = "AudioDecoderVorbis";
    private static final String SOUND_DEVICE = "DefaultSoundDevice";
    public static final String SOUND_DEVICE_AND_VORBIS = SOUND_DEVICE + "|" + VORBIS;
    private static final String SCALAR_ARCHIVE = "decoder_ogg_nosimd";
    private static final String SIMD_ARCHIVE = "decoder_ogg";
    private static final Pattern EXTENDER_VARIABLE = Pattern.compile("\\{\\{[\\w.]+}}");

    static {
        Map<String, String> names = new HashMap<>();
        for (String library : List.of(
                "basis_encoder",
                "basis_encoder_noasan",
                "basis_transcoder",
                "basis_transcoder_xuastc",
                "crashext",
                "crashext_null",
                "datastore",
                "datastore_null",
                "ddf",
                "ddf_noasan",
                "decoder_ogg",
                "decoder_ogg_nosimd",
                "decoder_opus",
                "decoder_wav",
                "dlib",
                "dlib_noasan",
                "dmbedtls",
                "dmbedtls_noasan",
                "engine",
                "engine_release",
                "engine_service",
                "engine_service_null",
                "extension",
                "font",
                "font_render",
                "font_richtext",
                "font_richtext_null",
                "font_skribidi",
                "gameobject",
                "gamesys",
                "gamesys_gui",
                "gamesys_model",
                "gamesys_model_null",
                "gamesys_particle",
                "gamesys_rig",
                "gamesys_rig_null",
                "graphics",
                "graphics_dx12",
                "graphics_null",
                "graphics_null_noasan",
                "graphics_opengles",
                "graphics_proto",
                "graphics_proto_noasan",
                "graphics_transcoder_basisu",
                "graphics_transcoder_null",
                "graphics_vulkan",
                "graphics_webgpu",
                "graphics_webgpu_wagyu",
                "gui",
                "gui_null",
                "hid",
                "hid_null",
                "image",
                "image_noasan",
                "image_null",
                "image_null_noasan",
                "input",
                "launcherutil",
                "liveupdate",
                "liveupdate_null",
                "lua",
                "model",
                "particle",
                "particle_null",
                "physics",
                "physics_2d",
                "physics_2d_defold",
                "physics_3d",
                "physics_3d_box3d",
                "physics_null",
                "platform",
                "platform_null",
                "platform_vulkan",
                "profile",
                "profile_noasan",
                "profile_null",
                "profile_null_noasan",
                "profiler_js",
                "profiler_remotery",
                "profilerext",
                "profilerext_null",
                "record",
                // Retained to migrate manifests that selected the removed null backend.
                "record_null",
                "record_script",
                "record_service",
                "render",
                "resource",
                "rig",
                "rig_null",
                "script",
                "script_box2d",
                "script_box2d_defold",
                "script_box3d",
                "script_bullet3d",
                "sound",
                "sound_nosimd",
                "sound_null",
                "sound_openal",
                "zip",
                "zip_noasan")) {
            addWindowsLibraryNames(names, library, library);
        }
        addWindowsLibraryNames(names, "render_font_default", "font_render");
        addWindowsLibraryNames(names, "mbedtls", "dmbedtls");
        addWindowsLibraryNames(names, "mbedtls_noasan", "dmbedtls_noasan");
        // These libraries were introduced after the Windows prefix migration.
        for (String library : List.of("screenshot", "screenshot_script", "screenshot_service")) {
            names.put(library, library);
            names.put(library + ".lib", library);
        }
        WINDOWS_LIBRARY_NAMES = Collections.unmodifiableMap(names);
    }

    // Shared by Bob and the editor: preserve an explicit pre-DX12 Vulkan-only choice.
    public static boolean isLegacyWindowsVulkanSelection(Collection<?> enabled, Collection<?> excluded) {
        Set<String> additions = normalizeGraphicsItems(enabled);
        Set<String> removals = normalizeGraphicsItems(excluded);
        return (additions.contains("graphics_vulkan") || additions.contains("GraphicsAdapterVulkan"))
            && (removals.contains("graphics") || removals.contains("GraphicsAdapterOpenGL"))
            && !additions.contains("graphics_dx12") && !additions.contains("GraphicsAdapterDX12")
            && !removals.contains("graphics_dx12") && !removals.contains("GraphicsAdapterDX12")
            && !removals.contains("graphics_vulkan") && !removals.contains("GraphicsAdapterVulkan");
    }

    private static List<?> replaceVorbisSymbols(List<?> items, boolean addVorbis) {
        addVorbis &= !items.contains(VORBIS);
        if (!items.contains(STB) && !items.contains(TREMOLO) && !addVorbis) {
            return items;
        }
        List<Object> result = new ArrayList<>(items.size());
        for (Object item : items) {
            if (STB.equals(item) || TREMOLO.equals(item)) {
                if (addVorbis) {
                    result.add(VORBIS);
                    addVorbis = false;
                }
            } else {
                result.add(item);
            }
        }
        if (addVorbis) {
            result.add(VORBIS);
        }
        return result;
    }

    private static boolean isPlainListEffective(Map<?, ?> context, String key) {
        String replace = key + "_replace";
        // Extender applies entries in manifest order. A plain list following a replacement appends to it.
        if (context.get(replace) instanceof List<?>) {
            for (Object name : context.keySet()) {
                if (replace.equals(name)) {
                    break;
                }
                if (key.equals(name)) {
                    return false;
                }
            }
        }
        return true;
    }

    private static List<?> items(Map<?, ?> context, String key) {
        List<?> plain = context.get(key) instanceof List<?> list ? list : List.of();
        if (!(context.get(key + "_replace") instanceof List<?> replacement)) {
            return plain;
        }
        if (plain.isEmpty() || !isPlainListEffective(context, key)) {
            return replacement;
        }
        List<Object> merged = new ArrayList<>(replacement);
        merged.addAll(plain);
        return merged;
    }

    private static void putVorbisItems(Map<String, List<?>> changes, Map<?, ?> context, String key, List<?> migrated) {
        String replace = key + "_replace";
        if (context.get(replace) instanceof List<?>) {
            changes.put(replace, migrated);
            if (context.get(key) instanceof List<?>) {
                changes.put(key, List.of());
            }
        } else {
            changes.put(key, migrated);
        }
    }

    private static Pattern compileExtenderFilter(String expression) {
        try {
            if (expression.contains("{{")) {
                // Extender treats template variables as literals when matching filters.
                expression = EXTENDER_VARIABLE.matcher(expression).replaceAll(m -> Matcher.quoteReplacement(Pattern.quote(m.group())));
            }
            return Pattern.compile(expression);
        } catch (PatternSyntaxException ignored) {
            return null;
        }
    }

    private static Set<String> matchVorbisSymbols(String expression) {
        Pattern pattern = compileExtenderFilter(expression);
        Set<String> matches = new HashSet<>();
        if (pattern != null) {
            for (String symbol : List.of(STB, TREMOLO, VORBIS)) {
                if (pattern.matcher(symbol).matches()) {
                    matches.add(symbol);
                }
            }
        }
        return matches;
    }

    private static String exemptVorbisSymbols(String expression, boolean legacy) {
        String guard = legacy ? "(?!AudioDecoder(?:StbVorbis|Tremolo|Vorbis)$)" : "(?!" + VORBIS + "$)";
        String start = guard + "(?:" + expression;
        // Keep alternation and capture numbering intact. A quoted literal or line comment may extend to EOF.
        for (String end : List.of(")", "\\E)")) {
            if (compileExtenderFilter(start + end) != null) {
                return start + end;
            }
        }
        for (int comment = expression.lastIndexOf('#'); comment >= 0; comment = expression.lastIndexOf('#', comment - 1)) {
            String wrapped = guard + "(?:" + expression.substring(0, comment) + ")";
            if (compileExtenderFilter(wrapped) != null) {
                return wrapped;
            }
        }
        return expression;
    }

    private record VorbisFilter(Set<String> matches, boolean targetsNewName) {
        static VorbisFilter from(Map<?, ?> context, String key, Map<String, Set<String>> patterns) {
            Set<String> matches = new HashSet<>();
            boolean targetsNewName = false;
            for (Object item : items(context, key)) {
                if (item instanceof String expression) {
                    Set<String> symbols = patterns.computeIfAbsent(expression, AppManifestMigration::matchVorbisSymbols);
                    // The Sound checkbox has its own filter. Migrate only the independent decoder selection.
                    if ("excludeSymbols".equals(key) && SOUND_DEVICE_AND_VORBIS.equals(expression)) {
                        continue;
                    }
                    matches.addAll(symbols);
                    targetsNewName |= symbols.size() == 1 && symbols.contains(VORBIS);
                }
            }
            return new VorbisFilter(matches, targetsNewName);
        }
    }

    private static boolean hasLegacyVorbis(Set<String> excluded, Set<String> included, boolean hasTremolo) {
        return !excluded.contains(STB) || included.contains(STB)
            || (hasTremolo && (!excluded.contains(TREMOLO) || included.contains(TREMOLO)));
    }

    private static String vorbisFamily(String platform) {
        return platform.substring(platform.indexOf('-') + 1);
    }

    private static List<String> vorbisScopes(String platform) {
        String family = vorbisFamily(platform);
        if ("common".equals(platform)) {
            return List.of("common");
        }
        return platform.equals(family) ? List.of("common", family) : List.of("common", family, platform);
    }

    private static boolean vorbisEnabled(String platform, Map<String, Map<?, ?>> contexts,
            Map<String, VorbisFilter> exclusions, Map<String, VorbisFilter> inclusions) {
        Set<String> excluded = new HashSet<>();
        Set<String> included = new HashSet<>();
        boolean explicitNewFilter = false;
        boolean hasTremolo = TREMOLO_FAMILIES.contains(vorbisFamily(platform));
        for (String scope : vorbisScopes(platform)) {
            if (contexts.containsKey(scope)) {
                VorbisFilter exclude = exclusions.get(scope);
                VorbisFilter include = inclusions.get(scope);
                excluded.addAll(exclude.matches);
                included.addAll(include.matches);
                explicitNewFilter |= exclude.targetsNewName || include.targetsNewName;
                hasTremolo |= items(contexts.get(scope), "symbols").contains(TREMOLO);
            }
        }
        return explicitNewFilter ? !excluded.contains(VORBIS) || included.contains(VORBIS)
            : hasLegacyVorbis(excluded, included, hasTremolo);
    }

    // Extender merges common, family and architecture lists, then applies includeSymbols over excludeSymbols.
    public static Map<String, Map<String, List<?>>> migrateVorbisFilters(Map<String, Map<?, ?>> contexts) {
        Map<String, Set<String>> patterns = new HashMap<>();
        Map<String, VorbisFilter> exclusions = new HashMap<>();
        Map<String, VorbisFilter> inclusions = new HashMap<>();
        for (var entry : contexts.entrySet()) {
            exclusions.put(entry.getKey(), VorbisFilter.from(entry.getValue(), "excludeSymbols", patterns));
            inclusions.put(entry.getKey(), VorbisFilter.from(entry.getValue(), "includeSymbols", patterns));
        }
        // Filters that match all three registrations already have the same effect after the rename.
        if (exclusions.values().stream().noneMatch(filter -> filter.matches.contains(STB) || filter.matches.contains(TREMOLO))
                || patterns.values().stream().noneMatch(matches -> matches.size() < 3 && (matches.contains(STB) || matches.contains(TREMOLO)))) {
            return Map.of();
        }

        Set<String> platforms = new LinkedHashSet<>(contexts.keySet());
        platforms.add("common");
        for (Platform platform : Platform.values()) {
            platforms.add(platform.getExtenderPair());
        }
        for (String platform : List.copyOf(platforms)) {
            platforms.add(vorbisFamily(platform));
        }

        Map<String, Boolean> disabled = new LinkedHashMap<>();
        Set<String> narrowInclusions = new HashSet<>();
        for (String platform : platforms) {
            boolean exclude = !vorbisEnabled(platform, contexts, exclusions, inclusions);
            disabled.put(platform, exclude);
            if (exclude) {
                narrowInclusions.addAll(vorbisScopes(platform));
            }
        }

        // Keep the patterns for other symbols. Express Vorbis selection with supported excludeSymbols entries.
        // Only put a rule on a shared scope if every descendant needs the same change.
        Set<String> split = new HashSet<>();
        for (var entry : disabled.entrySet()) {
            String family = vorbisFamily(entry.getKey());
            boolean exclude = entry.getValue();
            if (exclude != disabled.get(family)) {
                split.add(family);
            }
            if (exclude != disabled.get("common")) {
                split.add("common");
            }
        }
        Map<String, Map<String, List<?>>> result = new LinkedHashMap<>();
        for (var entry : disabled.entrySet()) {
            String platform = entry.getKey();
            String family = vorbisFamily(platform);
            String parent = platform.equals(family) ? "common" : family;
            Map<?, ?> context = contexts.getOrDefault(platform, Map.of());
            List<?> original = items(context, "excludeSymbols");
            boolean exclude = entry.getValue();
            boolean addVorbis = exclude && !split.contains(platform) && (platform.equals("common") || split.contains(parent)
                    || !disabled.get(parent) || excludesVorbis(original, !TREMOLO_FAMILIES.contains(family)));
            Map<String, List<?>> filters = new LinkedHashMap<>();
            List<?> migrated = replaceVorbisSymbols(narrowVorbisPatterns(original, patterns, true), addVorbis);
            if (!migrated.equals(original) && (!context.containsKey("excludeSymbols") || context.get("excludeSymbols") instanceof List<?>)) {
                putVorbisItems(filters, context, "excludeSymbols", migrated);
            }
            if (narrowInclusions.contains(platform)) {
                List<?> originalIncludes = items(context, "includeSymbols");
                List<?> include = narrowVorbisPatterns(originalIncludes, patterns, false);
                if (!include.equals(originalIncludes)) {
                    putVorbisItems(filters, context, "includeSymbols", include);
                }
            }
            if (!filters.isEmpty()) {
                result.put(platform, filters);
            }
        }
        return result;
    }

    private static List<?> narrowVorbisPatterns(List<?> items, Map<String, Set<String>> patterns, boolean excluding) {
        List<Object> result = new ArrayList<>(items);
        for (int i = 0; i < items.size(); ++i) {
            if (items.get(i) instanceof String expr && !STB.equals(expr) && !TREMOLO.equals(expr)) {
                Set<String> matched = patterns.get(expr);
                if ((matched.contains(STB) || matched.contains(TREMOLO)) && (excluding || matched.contains(VORBIS))) {
                    result.set(i, exemptVorbisSymbols(expr, excluding));
                }
            }
        }
        return result;
    }

    private static boolean excludesVorbis(Collection<?> symbols, boolean stbOnly) {
        return symbols.contains(VORBIS) || (symbols.contains(STB) && (stbOnly || symbols.contains(TREMOLO)));
    }

    public static boolean selectsScalarVorbis(Map<?, ?> context) {
        return selectsArchive(items(context, "libs"), SCALAR_ARCHIVE) || selectsArchive(items(context, "engineLibs"), SCALAR_ARCHIVE);
    }

    private static boolean isArchive(Object item, String archive) {
        return archive.equals(WINDOWS_LIBRARY_NAMES.get(item)) || ("lib" + archive + ".a").equals(item);
    }

    private static boolean selectsArchive(List<?> items, String archive) {
        for (Object item : items) {
            if (isArchive(item, archive)) {
                return true;
            }
        }
        return false;
    }

    private static boolean selectsLibrary(List<Map<?, ?>> scopes, String library) {
        return scopes.stream().anyMatch(scope -> selectsArchive(items(scope, "libs"), library)
                || selectsArchive(items(scope, "engineLibs"), library));
    }

    private static boolean matchesFilter(List<Map<?, ?>> scopes, String key, String value) {
        for (var scope : scopes) {
            for (var item : items(scope, key)) {
                if (item instanceof String expression) {
                    Pattern filter = compileExtenderFilter(expression);
                    if (filter != null && filter.matcher(value).matches()) {
                        return true;
                    }
                }
            }
        }
        return false;
    }

    private static boolean isExcluded(List<Map<?, ?>> scopes, String list, String value) {
        return matchesFilter(scopes, "exclude" + list, value) && !matchesFilter(scopes, "include" + list, value);
    }

    // Older editor checkboxes shared the literal Vorbis exclusion. Give Sound its own
    // filter and retain the literal if Ogg would still be excluded after restoring Sound.
    public static Map<String, Map<String, List<?>>> migrateSoundExclusions(Map<String, Map<?, ?>> contexts) {
        Map<String, Map<String, List<?>>> result = new LinkedHashMap<>();
        for (var entry : contexts.entrySet()) {
            Map<?, ?> context = entry.getValue();
            List<?> symbols = items(context, "excludeSymbols");
            boolean localDevice = symbols.contains(SOUND_DEVICE);
            if (symbols.contains(SOUND_DEVICE_AND_VORBIS) || (!localDevice && !symbols.contains(VORBIS))) {
                continue;
            }
            var scopes = vorbisScopes(entry.getKey()).stream().map(contexts::get).filter(Objects::nonNull).toList();
            if (!selectsLibrary(scopes, "sound_null")
                    || !isExcluded(scopes, "Symbols", VORBIS)
                    || (!localDevice && scopes.stream().noneMatch(scope -> items(scope, "excludeSymbols").contains(SOUND_DEVICE)))) {
                continue;
            }
            // The SDK links the scalar decoder by default. SIMD is an explicit selection.
            boolean keepVorbis = isExcluded(scopes, "Symbols", "ResourceTypeOgg")
                    || (isExcluded(scopes, "Libs", SCALAR_ARCHIVE)
                    && (!selectsLibrary(scopes, SIMD_ARCHIVE) || isExcluded(scopes, "Libs", SIMD_ARCHIVE)));
            Map<String, List<?>> changes = new LinkedHashMap<>();
            var keys = isPlainListEffective(context, "excludeSymbols")
                    ? List.of("excludeSymbols_replace", "excludeSymbols") : List.of("excludeSymbols_replace");
            for (String key : keys) {
                if (!(context.get(key) instanceof List<?> list)) {
                    continue;
                }
                List<Object> migrated = new ArrayList<>(list);
                if (localDevice) {
                    Collections.replaceAll(migrated, SOUND_DEVICE, SOUND_DEVICE_AND_VORBIS);
                    if (!keepVorbis) {
                        migrated.removeIf(VORBIS::equals);
                    }
                } else if (list.contains(VORBIS)) {
                    // The device is inherited. Keep the explicit decoder exclusion in this scope.
                    migrated.add(SOUND_DEVICE_AND_VORBIS);
                }
                if (!migrated.equals(list)) {
                    changes.put(key, migrated);
                }
            }
            result.put(entry.getKey(), changes);
        }
        return result;
    }

    private static boolean needsVorbisArchiveFallback(List<?> excludedLibs) {
        boolean excludesScalar = false;
        for (Object item : excludedLibs) {
            if (!(item instanceof String expression) || SCALAR_ARCHIVE.equals(expression)) {
                continue;
            }
            Pattern filter = compileExtenderFilter(expression);
            if (filter == null) {
                continue;
            }
            if (filter.matcher(SIMD_ARCHIVE).matches()) {
                return false;
            }
            excludesScalar |= filter.matcher(SCALAR_ARCHIVE).matches();
        }
        return excludesScalar;
    }

    public static Map<String, List<?>> migrateVorbisContext(Map<?, ?> context, boolean expandArchiveExclusions) {
        Map<String, List<?>> changes = new LinkedHashMap<>();
        List<?> excludedLibs = items(context, "excludeLibs");
        // A legacy filter such as .*_nosimd kept the SDK's decoder_ogg before the default archive changed.
        boolean fallback = needsVorbisArchiveFallback(excludedLibs);
        boolean preferScalar = !fallback && !selectsArchive(excludedLibs, SCALAR_ARCHIVE);
        for (String key : List.of("symbols", "excludeSymbols", "libs", "engineLibs", "excludeLibs")) {
            List<?> original = items(context, key);
            List<?> migrated = migrateVorbisItems(key, original, preferScalar, expandArchiveExclusions);
            if (fallback && "engineLibs".equals(key) && !selectsArchive(items(context, "libs"), SIMD_ARCHIVE)
                    && !selectsArchive(migrated, SIMD_ARCHIVE)
                    && (!context.containsKey(key) || context.get(key) instanceof List<?>)) {
                List<Object> libraries = new ArrayList<>(migrated);
                libraries.add(SIMD_ARCHIVE);
                migrated = libraries;
            }
            if (!original.equals(migrated)) {
                putVorbisItems(changes, context, key, migrated);
            } else if (context.get(key + "_replace") instanceof List<?> && context.get(key) instanceof List<?> plain
                    && !plain.equals(migrateVorbisItems(key, plain, preferScalar, expandArchiveExclusions))) {
                // Remove obsolete entries even if the replacement already selected the correct decoder.
                putVorbisItems(changes, context, key, migrated);
            }
        }
        return changes;
    }

    private static List<?> migrateVorbisItems(String key, List<?> items, boolean preferScalar, boolean expandArchiveExclusions) {
        if ("symbols".equals(key) || "excludeSymbols".equals(key)) {
            boolean select = "symbols".equals(key) && (items.contains(STB) || items.contains(TREMOLO));
            return replaceVorbisSymbols(items, select || excludesVorbis(items, false));
        }
        if ("libs".equals(key) || "engineLibs".equals(key) || "excludeLibs".equals(key)) {
            List<Object> result = new ArrayList<>(items);
            result.removeIf(item -> item instanceof String && TREMOLO_LIBRARIES.contains(item));
            boolean excluding = "excludeLibs".equals(key);
            boolean addScalar = excluding ? expandArchiveExclusions : preferScalar;
            if (addScalar && !selectsArchive(items, SCALAR_ARCHIVE)) {
                for (int i = 0; i < result.size(); i++) {
                    Object item = result.get(i);
                    if (isArchive(item, SIMD_ARCHIVE)) {
                        // The first archive supplies the decoder. A narrower platform can exclude it to select SIMD.
                        result.add(excluding ? result.size() : i, ((String) item).replace(SIMD_ARCHIVE, SCALAR_ARCHIVE));
                        break;
                    }
                }
            }
            return result;
        }
        return items;
    }

    private static Set<String> normalizeGraphicsItems(Collection<?> items) {
        Set<String> result = new HashSet<>();
        for (Object item : items) {
            if (item instanceof String) {
                String name = (String) item;
                result.add(WINDOWS_LIBRARY_NAMES.getOrDefault(name, name));
            }
        }
        return result;
    }

    private AppManifestMigration() {
    }

    private static void addWindowsLibraryNames(Map<String, String> names, String previousName, String currentName) {
        names.put(previousName, currentName);
        names.put(previousName + ".lib", currentName);
        names.put("lib" + previousName, currentName);
        names.put("lib" + previousName + ".lib", currentName);
    }
}
