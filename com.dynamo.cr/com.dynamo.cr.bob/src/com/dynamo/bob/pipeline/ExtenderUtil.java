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

import static org.apache.commons.io.FilenameUtils.normalize;

import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.bob.fs.FileSystemWalker;
import com.dynamo.bob.fs.ZipMountPoint;
import com.dynamo.bob.util.AppManifestMigration;
import com.dynamo.bob.util.MiscUtil;
import com.dynamo.bob.util.TimeProfiler;
import org.apache.commons.io.filefilter.DirectoryFileFilter;
import org.apache.commons.io.filefilter.RegexFileFilter;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collection;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.regex.Pattern;
import java.util.stream.Collectors;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

import org.apache.commons.io.FileUtils;
import org.apache.commons.io.FilenameUtils;
import org.yaml.snakeyaml.Yaml;
import org.yaml.snakeyaml.constructor.SafeConstructor;
import org.yaml.snakeyaml.error.YAMLException;
import org.yaml.snakeyaml.nodes.MappingNode;
import org.yaml.snakeyaml.nodes.NodeTuple;
import org.yaml.snakeyaml.nodes.ScalarNode;
import org.yaml.snakeyaml.nodes.Tag;

import com.defold.extender.client.ExtenderClient;
import com.defold.extender.client.ExtenderResource;

import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Platform;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.util.BobProjectProperties;
import com.dynamo.bob.util.FileUtil;
import com.dynamo.graphics.proto.Graphics.PlatformProfile.OS;

public class ExtenderUtil {

    public static final String appManifestPath = "_app/" + ExtenderClient.appManifestFilename;
    public static final String r8KeepRulesPath = "_app/app.keep";
    public static final String privacyManifestPath = "_app/PrivacyInfo.xcprivacy";
    public static final String JAR_RE = "(.+\\.jar)";
    private static final Pattern LINK_LIBRARY_OPTION = Pattern.compile("(?:^|,)(?:-l,?|--library[=,])([^,\\s]+)");

    private static class FSExtenderResource implements ExtenderResource {

        private IResource resource;
        FSExtenderResource(IResource resource) {
            this.resource = resource;
        }

        public IResource getResource() {
            return resource;
        }

        public String getAbsPath() {
            return resource.getAbsPath().replace('\\', '/');
        }

        @Override
        public String getPath() {
            return resource.getPath().replace('\\', '/');
        }

        @Override
        public byte[] getContent() throws IOException {
            return resource.getContent();
        }

        @Override
        public long getLastModified() {
            return resource.getLastModified();
        }

        @Override
        public String toString() {
            return resource.getPath().replace('\\', '/');
        }
    }

    public static class FileExtenderResource implements ExtenderResource {

        private File file;
        private String path;
        public FileExtenderResource(File file, String path) {
            this.file = file;
            this.path = path;
        }

        @Override
        public String getPath() {
            return path;
        }

        @Override
        public byte[] getContent() throws IOException {
            File f = file;
            if (!f.exists())
                return null;

            byte[] buf = new byte[(int) f.length()];
            BufferedInputStream is = new BufferedInputStream(new FileInputStream(f));
            try {
                is.read(buf);
                return buf;
            } finally {
                is.close();
            }
        }

        @Override
        public long getLastModified() {
            return file.lastModified();
        }

        @Override
        public String toString() {
            return getPath();
        }

        public File getFile() {
            return file;
        }
    }

    private static class DynamicResource implements IResource {
    	private String rootDir;
    	private String path;
        private byte[] content;

        public DynamicResource(String rootDir, String path, byte[] content) {
            this.rootDir = rootDir;
            this.path = path;
            this.content = content;
        }

    	public DynamicResource(String rootDir, String path) {
            this(rootDir, path, new byte[0]);
        }

    	@Override
		public IResource changeExt(String ext) {
			return null;
		}

		@Override
		public byte[] getContent() throws IOException {
			return content;
		}

		@Override
		public void setContent(byte[] content) throws IOException {
            this.content = content;
		}

        @Override
        public void appendContent(byte[] content) throws IOException {
            ArrayList<byte[]> parts = new ArrayList<>();
            parts.add(this.content);
            parts.add(content);
            this.content = MiscUtil.concatenateArrays(parts);
        }

        @Override
        public byte[] sha1() throws IOException {
            byte[] content = getContent();
            if (content == null) {
                throw new IllegalArgumentException(String.format("Resource '%s' is not created", path));
            }
            MessageDigest sha1;
            try {
                sha1 = MessageDigest.getInstance("SHA1");
            } catch (NoSuchAlgorithmException e) {
                throw new RuntimeException(e);
            }
            sha1.update(content);
            return sha1.digest();
        }

		@Override
		public boolean exists() {
			return true;
		}

		@Override
		public boolean isFile() {
			return false;
		}

		@Override
		public String getAbsPath() {
            return rootDir + "/" + path;
		}

		@Override
		public String getPath() {
			return path;
		}

		@Override
		public void remove() {
		}

		@Override
		public IResource getResource(String name) {
			return null;
		}

		@Override
		public IResource output() {
			return null;
		}

		@Override
		public boolean isOutput() {
			return false;
		}

		@Override
		public void setContent(InputStream stream) throws IOException {
		}

		@Override
		public long getLastModified() {
	        return new File(rootDir).lastModified();
		}

        @Override
        public IResource disableCache() {
            return this;
        }

        @Override
        public boolean isCacheable() {
            return false;
        }

        @Override
        public IResource disableMinifyPath() { return this; }

        @Override
        public boolean isMinifyPath() { return false; }
    }

    // Used to rename a resource in the multipart request and prefix the content with a base variant

    public static class FSAliasResource extends FSExtenderResource {
        private IResource resource;
        private String alias;
        private String rootDir;

        FSAliasResource(IResource resource, String rootDir, String alias) {
            super(resource);
            this.resource = resource;
            this.rootDir = rootDir;
            this.alias = alias;
        }

        public IResource getResource() {
            return resource;
        }

        @Override
        public String getAbsPath() {
            return rootDir + "/" + alias;
        }

        @Override
        public String getPath() {
            return alias;
        }

        @Override
        public byte[] getContent() throws IOException {
            byte[] content = resource.getContent();
            byte[] c = new byte[content.length];
            System.arraycopy(content, 0, c, 0, content.length);
            return c;
        }

        @Override
        public long getLastModified() {
            return resource.getLastModified();
        }

        @Override
        public String toString() {
            return getPath();
        }
    }

    public static class FSAppManifestResource extends FSAliasResource {
        private Map<String, String> options;

        FSAppManifestResource(IResource resource, String rootDir, String alias, Map<String, String> options) {
            super(resource, rootDir, alias);
            this.options = options;
        }

        @Override
        public byte[] getContent() throws IOException {
            StringBuilder prefix = new StringBuilder();
            if (options != null) {
                prefix.append("context:").append(System.lineSeparator());
                for (String key : options.keySet()) {
                    String value = options.get(key);
                    prefix.append(String.format("    %s: %s", key, value)).append(System.lineSeparator());
                }
            }

            byte[] prefixBytes = prefix.toString().getBytes(StandardCharsets.UTF_8);
            byte[] content = migrateAppManifest(getResource().getContent());
            byte[] c = new byte[prefixBytes.length + content.length];
            System.arraycopy(prefixBytes, 0, c, 0, prefixBytes.length);
            System.arraycopy(content, 0, c, prefixBytes.length, content.length);
            return c;
        }
    }

    private static String normalizeLibraryName(String library) {
        if (library.endsWith(".lib")) {
            library = library.substring(0, library.length() - 4);
        }
        if (library.startsWith("lib")) {
            library = library.substring(3);
        }
        return library;
    }

    private static boolean excludesLegacyBullet3DLibraries(List<?> excludedLibraries) {
        Set<String> normalizedLibraries = new HashSet<String>();
        for (Object excludedLibrary : excludedLibraries) {
            if (excludedLibrary instanceof String) {
                normalizedLibraries.add(normalizeLibraryName((String) excludedLibrary));
            }
        }
        return normalizedLibraries.contains("LinearMath")
                && normalizedLibraries.contains("BulletDynamics")
                && normalizedLibraries.contains("BulletCollision");
    }

    @SuppressWarnings("unchecked")
    private static boolean addBullet3DCompatibilityExclusions(Object contextValue) {
        if (!(contextValue instanceof Map<?, ?>)) {
            return false;
        }

        Map<String, Object> context = (Map<String, Object>) contextValue;
        Object excludedLibrariesValue = context.get("excludeLibs");
        Object excludedSymbolsValue = context.get("excludeSymbols");
        if (!(excludedLibrariesValue instanceof List<?>)
                || (excludedSymbolsValue != null && !(excludedSymbolsValue instanceof List<?>))) {
            return false;
        }

        List<Object> excludedLibraries = (List<Object>) excludedLibrariesValue;
        if (!excludesLegacyBullet3DLibraries(excludedLibraries)) {
            return false;
        }

        boolean modified = false;
        if (!excludedLibraries.contains("script_bullet3d")) {
            excludedLibraries = new ArrayList<Object>(excludedLibraries);
            excludedLibraries.add("script_bullet3d");
            context.put("excludeLibs", excludedLibraries);
            modified = true;
        }

        List<Object> excludedSymbols = excludedSymbolsValue == null
                ? new ArrayList<Object>()
                : (List<Object>) excludedSymbolsValue;
        if (!excludedSymbols.contains("ScriptBullet3DExt")) {
            excludedSymbols = new ArrayList<Object>(excludedSymbols);
            excludedSymbols.add("ScriptBullet3DExt");
            context.put("excludeSymbols", excludedSymbols);
            modified = true;
        }
        return modified;
    }

    @SuppressWarnings("unchecked")
    private static boolean migrateLibraryNames(Object contextValue, Map<String, String> names) {
        if (!(contextValue instanceof Map<?, ?>)) {
            return false;
        }

        Map<String, Object> context = (Map<String, Object>) contextValue;
        boolean modified = false;
        for (String key : List.of("excludeLibs", "excludeLibs_replace", "libs", "libs_replace", "engineLibs", "engineLibs_replace")) {
            Object librariesValue = context.get(key);
            if (!(librariesValue instanceof List<?>)) {
                continue;
            }

            List<?> libraries = (List<?>) librariesValue;
            List<Object> migratedLibraries = new ArrayList<>(libraries.size());
            for (Object library : libraries) {
                String migratedLibrary = names.get(library);
                migratedLibraries.add(migratedLibrary == null ? library : migratedLibrary);
            }
            if (!libraries.equals(migratedLibraries)) {
                context.put(key, migratedLibraries);
                modified = true;
            }
        }
        return modified;
    }

    @SuppressWarnings("unchecked")
    private static boolean migrateMacOSVulkanPlatform(Object contextValue) {
        if (!(contextValue instanceof Map<?, ?>)) {
            return false;
        }
        Map<String, Object> context = (Map<String, Object>) contextValue;
        Object excluded = context.get("excludeLibs");
        if (excluded != null && !(excluded instanceof List<?>)) {
            return false;
        }
        List<?> exclusions = excluded == null ? List.of() : (List<?>) excluded;
        if (exclusions.contains("platform") || exclusions.contains("platform_vulkan")) {
            return false;
        }
        for (String key : List.of("libs", "engineLibs")) {
            Object libraries = context.get(key);
            if (libraries instanceof List<?> && ((List<?>) libraries).contains("platform_vulkan")) {
                // The Vulkan platform variant replaces the default platform library.
                List<Object> migrated = new ArrayList<>(exclusions);
                migrated.add("platform");
                context.put("excludeLibs", migrated);
                return true;
            }
        }
        return false;
    }

    @SuppressWarnings("unchecked")
    private static boolean migrateLinuxVulkanLibraries(Object contextValue) {
        if (!(contextValue instanceof Map<?, ?>)) {
            return false;
        }
        Map<String, Object> context = (Map<String, Object>) contextValue;
        boolean includesVulkan = false;
        for (String key : List.of("libs", "engineLibs", "symbols")) {
            if (context.get(key) instanceof List<?> entries) {
                includesVulkan |= entries.contains("graphics_vulkan") || entries.contains("platform_vulkan")
                        || entries.contains("GraphicsAdapterVulkan");
            }
        }
        if (!includesVulkan) {
            return false;
        }

        // Both libraries are now optional runtime dependencies. Keep the adapter selection
        // and custom libraries, but remove the links added by legacy Vulkan manifests.
        boolean modified = false;
        for (String key : List.of("libs", "engineLibs", "dynamicLibs")) {
            if (context.get(key) instanceof List<?> libraries) {
                List<Object> migrated = new ArrayList<>(libraries);
                if (migrated.removeIf(library -> "vulkan".equals(library) || "X11-xcb".equals(library))) {
                    context.put(key, migrated);
                    modified = true;
                }
            }
        }
        return modified;
    }

    @SuppressWarnings("unchecked")
    private static boolean migrateSimulatorGraphics(Object contextValue) {
        if (!(contextValue instanceof Map<?, ?>)) {
            return false;
        }
        Map<String, Object> context = (Map<String, Object>) contextValue;
        boolean modified = false;
        for (String key : List.of("libs", "engineLibs", "excludeLibs", "symbols", "excludeSymbols")) {
            Object value = context.get(key);
            if (value instanceof List<?>) {
                List<Object> entries = new ArrayList<>((List<?>) value);
                if (entries.removeAll(List.of("graphics", "graphics_metal", "graphics_vulkan",
                        "platform_vulkan", "MoltenVK", "GraphicsAdapterOpenGL",
                        "GraphicsAdapterMetal", "GraphicsAdapterVulkan"))) {
                    context.put(key, entries);
                    modified = true;
                }
            }
        }
        return modified;
    }

    private static String recordingLibraryName(Object library) {
        String name = AppManifestMigration.WINDOWS_LIBRARY_NAMES.get(library);
        return name != null && List.of("record", "record_null", "record_script", "record_service").contains(name)
                ? name : null;
    }

    @SuppressWarnings("unchecked")
    private static boolean migrateRecordExclusions(Object contextValue, Object platform) {
        if (!(contextValue instanceof Map<?, ?>)) {
            return false;
        }
        Map<String, Object> context = (Map<String, Object>) contextValue;
        Object excludedLibrariesValue = context.get("excludeLibs");
        Object excludedSymbolsValue = context.get("excludeSymbols");
        if ((excludedLibrariesValue != null && !(excludedLibrariesValue instanceof List<?>))
                || (excludedSymbolsValue != null && !(excludedSymbolsValue instanceof List<?>))) {
            return false;
        }
        for (String key : List.of("libs", "engineLibs")) {
            Object value = context.get(key);
            if (value != null && !(value instanceof List<?>)) {
                return false;
            }
        }

        List<?> excludedLibraries = excludedLibrariesValue == null ? List.of() : (List<?>) excludedLibrariesValue;
        List<String> obsolete = Arrays.asList("vpx", "vpx.lib", "libvpx", "libvpx.lib");
        boolean common = platform == null || "common".equals(platform);
        boolean linux = common || List.of("linux", "x86_64-linux", "arm64-linux").contains(platform);
        boolean desktop = linux || List.of("osx", "x86_64-osx", "arm64-osx", "win32", "x86-win32", "x86_64-win32").contains(platform);
        List<Object> libraries = new ArrayList<>(excludedLibraries.size());
        for (Object library : excludedLibraries) {
            String name = recordingLibraryName(library);
            libraries.add(name == null ? library : name);
        }
        List<Object> symbols = excludedSymbolsValue == null
                ? new ArrayList<>()
                : new ArrayList<>((List<?>) excludedSymbolsValue);
        boolean includesNullBackend = false;
        for (String key : List.of("libs", "engineLibs")) {
            if (context.get(key) instanceof List<?> includedLibraries) {
                for (Object library : includedLibraries) {
                    includesNullBackend |= "record_null".equals(recordingLibraryName(library));
                }
            }
        }

        // The null backend was removed. Explicit selections now exclude recording,
        // as do the legacy VPX toggle and its native-recorder migration.
        boolean excludesRecording = includesNullBackend || (libraries.contains("record")
                && (!Collections.disjoint(excludedLibraries, obsolete)
                    || libraries.contains("record_null")
                    || libraries.contains("record_script")
                    || (libraries.contains("record_service") && symbols.contains("EngineRecord"))));
        if (!excludesRecording) {
            List<Object> remaining = new ArrayList<>(excludedLibraries);
            if (remaining.removeIf(library -> "record_null".equals(recordingLibraryName(library)))) {
                context.put("excludeLibs", remaining);
                return true;
            }
            return false;
        }

        libraries.removeAll(obsolete);
        libraries.removeIf("record_null"::equals);
        for (String library : List.of("record", "record_script")) {
            if (!libraries.contains(library)) {
                libraries.add(library);
            }
        }
        if (desktop && !libraries.contains("record_service")) {
            libraries.add("record_service");
        }
        if (linux && !libraries.contains("openh264")) {
            libraries.add("openh264");
        }
        if (!symbols.contains("ScriptRecord")) {
            symbols.add("ScriptRecord");
        }
        if (desktop && !symbols.contains("EngineRecord")) {
            symbols.add("EngineRecord");
        }

        boolean modified = false;
        if (!excludedLibraries.equals(libraries)) {
            context.put("excludeLibs", libraries);
            modified = true;
        }
        if (!symbols.equals(excludedSymbolsValue)) {
            context.put("excludeSymbols", symbols);
            modified = true;
        }
        for (String key : List.of("libs", "engineLibs")) {
            if (context.get(key) instanceof List<?> includedLibraries) {
                List<Object> remaining = new ArrayList<>(includedLibraries);
                if (remaining.removeIf(library -> recordingLibraryName(library) != null)) {
                    context.put(key, remaining);
                    modified = true;
                }
            }
        }
        return modified;
    }

    @SuppressWarnings("unchecked")
    private static boolean migrateWindowsVulkanSelection(Object value) {
        if (!(value instanceof Map<?, ?>)) {
            return false;
        }
        Map<String, Object> context = (Map<String, Object>) value;
        List<Object> enabled = new ArrayList<>();
        List<Object> excluded = new ArrayList<>();
        for (String key : List.of("libs", "engineLibs", "symbols")) {
            if (context.get(key) instanceof List<?>) enabled.addAll((List<?>) context.get(key));
        }
        for (String key : List.of("excludeLibs", "excludeSymbols")) {
            if (context.get(key) instanceof List<?>) excluded.addAll((List<?>) context.get(key));
        }
        if (!AppManifestMigration.isLegacyWindowsVulkanSelection(enabled, excluded)) {
            return false;
        }
        for (String key : List.of("excludeLibs", "excludeSymbols")) {
            List<Object> items = new ArrayList<>();
            if (context.get(key) instanceof List<?>) items.addAll((List<?>) context.get(key));
            items.add(key.equals("excludeLibs") ? "graphics_dx12" : "GraphicsAdapterDX12");
            context.put(key, items);
        }
        return true;
    }

    @SuppressWarnings("unchecked")
    private static boolean migrateVorbisContext(Object value, boolean expandArchiveExclusions) {
        if (!(value instanceof Map<?, ?>)) {
            return false;
        }
        Map<String, Object> context = (Map<String, Object>) value;
        var changes = AppManifestMigration.migrateVorbisContext(context, expandArchiveExclusions);
        context.putAll(changes);
        return !changes.isEmpty();
    }

    private static boolean selectsScalarVorbis(Object value) {
        return value instanceof Map<?, ?> context && AppManifestMigration.selectsScalarVorbis(context);
    }

    @SuppressWarnings("unchecked")
    private static boolean migratePlatformVorbisFilters(Map<?, ?> platforms) {
        Map<String, Map<?, ?>> contexts = new LinkedHashMap<>();
        for (var entry : platforms.entrySet()) {
            if (entry.getKey() instanceof String name && entry.getValue() instanceof Map<?, ?> platform
                    && platform.get("context") instanceof Map<?, ?> context) {
                contexts.put(name, context);
            }
        }
        boolean modified = false;
        for (var entry : AppManifestMigration.migrateVorbisFilters(contexts).entrySet()) {
            String name = entry.getKey();
            Object value = platforms.containsKey(name) ? platforms.get(name) : Map.of();
            if (!(value instanceof Map<?, ?> platform)) {
                continue;
            }
            Object contextValue = platform.containsKey("context") ? platform.get("context") : Map.of();
            if (!(contextValue instanceof Map<?, ?> context)) {
                continue;
            }
            // YAML aliases can share a map between platforms with different decoder defaults.
            Map<Object, Object> migratedContext = new LinkedHashMap<>(context);
            migratedContext.putAll(entry.getValue());
            Map<Object, Object> migratedPlatform = new LinkedHashMap<>(platform);
            migratedPlatform.put("context", migratedContext);
            ((Map<Object, Object>) platforms).put(name, migratedPlatform);
            modified = true;
        }
        return modified;
    }

    // Migrate legacy app manifest settings before upload, even without opening the editor.
    private static byte[] migrateAppManifest(byte[] content) {
        Object manifestValue;
        try {
            manifestValue = new Yaml().load(new String(content, StandardCharsets.UTF_8));
        } catch (YAMLException e) {
            return content;
        }
        return manifestValue instanceof Map<?, ?> manifest && migrateAppManifest(manifest)
                ? new Yaml().dump(manifest).getBytes(StandardCharsets.UTF_8)
                : content;
    }

    private static boolean migrateAppManifest(Map<?, ?> manifest) {
        boolean modified = addBullet3DCompatibilityExclusions(manifest.get("context"));
        modified |= migrateRecordExclusions(manifest.get("context"), null);
        Object platformsValue = manifest.get("platforms");
        // Old archive exclusions covered the entire codec. A manifest that explicitly
        // includes the scalar archive can exclude decoder_ogg to select just that variant.
        boolean expandArchiveExclusions = !selectsScalarVorbis(manifest.get("context"));
        if (platformsValue instanceof Map<?, ?> platforms) {
            expandArchiveExclusions &= platforms.values().stream().noneMatch(value ->
                    value instanceof Map<?, ?> platform && selectsScalarVorbis(platform.get("context")));
            modified |= migratePlatformVorbisFilters(platforms);
            for (Map.Entry<?, ?> platform : platforms.entrySet()) {
                Object platformValue = platform.getValue();
                if (platformValue instanceof Map<?, ?>) {
                    Object context = ((Map<?, ?>) platformValue).get("context");
                    modified |= migrateVorbisContext(context, expandArchiveExclusions);
                    modified |= addBullet3DCompatibilityExclusions(context);
                    if (List.of("android", "armv7-android", "arm64-android", "x86_64-android",
                            "ios", "arm64-ios", "arm64_sim-ios", "web", "wasm-web", "wasm_pthread-web").contains(platform.getKey())) {
                        modified |= migrateLibraryNames(context, AppManifestMigration.NATIVE_PLATFORM_LIBRARY_NAMES);
                    }
                    if ("arm64_sim-ios".equals(platform.getKey())) {
                        modified |= migrateSimulatorGraphics(context);
                    }
                    if (List.of("linux", "x86_64-linux", "arm64-linux").contains(platform.getKey())) {
                        modified |= migrateLinuxVulkanLibraries(context);
                    }
                    if ("osx".equals(platform.getKey())
                            || "arm64-osx".equals(platform.getKey())
                            || "x86_64-osx".equals(platform.getKey())) {
                        modified |= migrateMacOSVulkanPlatform(context);
                    }
                    if ("win32".equals(platform.getKey())
                            || "x86-win32".equals(platform.getKey())
                            || "x86_64-win32".equals(platform.getKey())) {
                        modified |= migrateLibraryNames(context, AppManifestMigration.WINDOWS_LIBRARY_NAMES);
                        modified |= migrateWindowsVulkanSelection(context);
                    }
                    modified |= migrateRecordExclusions(context, platform.getKey());
                }
            }
        }
        modified |= migrateVorbisContext(manifest.get("context"), expandArchiveExclusions);
        return modified;
    }

    private static List<ExtenderResource> listFilesRecursive(Project project, String path) {
        List<ExtenderResource> resources = new ArrayList<ExtenderResource>();
        ArrayList<String> paths = new ArrayList<>();
        project.findResourcePaths(path, paths);
        for (String p : paths) {
            IResource r = project.getResource(p);
            // Note: findResourcePaths will return the supplied path even if it's not a file.
            // We need to check if the resource is not a directory before adding it to the list of paths found.
            if (r.isFile()) {
                resources.add(new FSExtenderResource(r));
            }
        }

        return resources;
    }

    public static List<ExtenderResource> listFilesRecursive(File baseDir, File subDir) {
        List<File> files = new ArrayList(FileUtils.listFiles(subDir, new RegexFileFilter(".*"), DirectoryFileFilter.DIRECTORY));

        List<ExtenderResource> resources = new ArrayList<>();
        for (File file : files) {
            String relative = baseDir.toURI().relativize(file.toURI()).getPath();
            resources.add(new FileExtenderResource(file, relative));
        }
        return resources;
    }

    public static List<File> listFilesRecursive(File baseDir, String pattern) {
        if (!baseDir.exists())
            return new ArrayList<File>();
        return new ArrayList(FileUtils.listFiles(baseDir, new RegexFileFilter(pattern), DirectoryFileFilter.DIRECTORY));
    }

    private static List<String> trimExcludePaths(List<String> excludes) {
        List<String> trimmedExcludes = new ArrayList<String>();
        for (String path : excludes) {
            trimmedExcludes.add(path.trim());
        }
        return trimmedExcludes;
    }

    public static void mergeBundleMap(Map<String, IResource> into, Map<String, IResource> from, boolean allowOverrides) throws CompileExceptionError{

        Iterator<Map.Entry<String, IResource>> it = from.entrySet().iterator();
        while (it.hasNext()) {
            Map.Entry<String, IResource> entry = it.next();
            String outputPath = entry.getKey();
            if (!allowOverrides) {
                if (into.containsKey(outputPath)) {
                    IResource inputA = into.get(outputPath);
                    IResource inputB = entry.getValue();

                    String errMsg = "Conflicting output bundle resource '" + outputPath + "' generated by the following input files: " + inputA.toString() + " <-> " + inputB.toString();
                    throw new CompileExceptionError(inputB, 0, errMsg);
                }
            }
            into.put(outputPath, entry.getValue());
        }
    }

    /***
     * @return true if a path is an ext.manifest that defines engine extensions (i.e. should be built remotely)
     */
    private static boolean isEngineExtensionManifest(Project project, String path) {
        File f = new File(path);
        if (f.getName().equals(ExtenderClient.extensionFilename)) {
            String parent = f.getParent();
            if (parent != null) {
                ArrayList<String> siblings = new ArrayList<>();
                project.findResourceDirs(parent, siblings);
                return siblings.stream().anyMatch(x -> x.endsWith("src") || x.endsWith("commonsrc"));
            }
        }
        return false;
    }

    /**
     * Get a list of paths to engine extension directories in the project (i.e. extensions
     * that need to be built remotely)
     * @param project
     * @return A list of paths to engine extension directories
     */
    public static List<String> getEngineExtensionFolders(Project project) {
        ArrayList<String> paths = new ArrayList<>();
        project.findResourcePaths("", paths);
        return paths.stream()
                .filter(p -> isEngineExtensionManifest(project, p))
                .map(p -> new File(p).getParent())
                .collect(Collectors.toList());
    }

    /**
     * Get a list of paths to extension directories in the project.
     * @param project
     * @return A list of paths to extension directories
     */
    public static List<String> getExtensionFolders(Project project) {
        ArrayList<String> paths = new ArrayList<>();
        project.findResourcePaths("", paths);

        List<String> folders = new ArrayList<>();
        for (String p : paths) {
            File f = new File(p);
            if (f.getName().equals(ExtenderClient.extensionFilename)) {
                folders.add( f.getParent() );
            }
        }
        return folders;
    }


    public static List<File> getPipelinePlugins(Project project) {
        String outputDir = project.getBinaryOutputDirectory();
        Platform hostPlatform = Platform.getHostPlatform();
        File buildDir = new File(FilenameUtils.concat(outputDir, hostPlatform.getExtenderPair()));
        List<File> files = listFilesRecursive(buildDir, JAR_RE);
        return files;
    }
    private static boolean hasPropertyResource(Project project, BobProjectProperties projectProperties, String section, String key) {
        String path = projectProperties.getStringValue(section, key, "");
        if (!path.isEmpty()) {
            IResource resource = project.getResource(path);
            return resource.exists();
        }
        return false;
    }

    private static boolean isAndroidPlatform(Platform platform) {
        return "android".equals(platform.getOs());
    }



    public static List<File> getNativeExtensionEngineBinaries(Project project, Platform platform) throws IOException {
        final File platformDir = new File(project.getBinaryOutputDirectory(), platform.getExtenderPair());
        List<String> binaryNames = platform.formatBinaryName("dmengine");
        List<File> binaryFiles = new ArrayList<File>();
        for (String binaryName : binaryNames) {
            File extenderExe = new File(platformDir, binaryName);

            // All binaries must exist, otherwise return null
            if (!extenderExe.exists()) {
                return null;
            }
            binaryFiles.add(extenderExe);
        }
        return binaryFiles;
    }


    /**
     * Returns true if the project contains platform-independent reasons to use Extender.
     * @param project
     * @return True if it contains native extension code or an app manifest
     */
    public static boolean hasNativeExtensions(Project project) {
        TimeProfiler.start("hasNativeExtensions");
        BobProjectProperties projectProperties = project.getProjectProperties();
        if (hasPropertyResource(project, projectProperties, "native_extension", "app_manifest")) {
            TimeProfiler.stop();
            return true;
        }

        ArrayList<String> paths = new ArrayList<>();
        project.findResourcePaths("", paths);
        boolean hasNativeExtensions = paths.stream().anyMatch(v -> isEngineExtensionManifest(project, v));
        TimeProfiler.stop();
        return hasNativeExtensions;
    }

    /**
     * Returns true if this target must be built by Extender. R8 is Android-only,
     * and a non-empty setting selects Extender even if the resource is missing so
     * {@link #getProjectResource} can report the invalid path.
     */
    public static boolean hasNativeExtensions(Project project, Platform platform) {
        return hasNativeExtensions(project) ||
               (isAndroidPlatform(platform) &&
                !project.getProjectProperties().getStringValue("android", "r8_keep_rules", "").isEmpty());
    }

    private static IResource getProjectResource(Project project, String section, String key) throws CompileExceptionError, IOException {
        IResource resource = project.getResource(section, key, false);
        if (resource != null && !resource.exists()) {
            IResource projectResource = project.getGameProjectResource();
            String path               = project.getProjectProperties().getStringValue(section, key);
            throw new CompileExceptionError(projectResource, 0, String.format("No such resource: %s.%s: %s", section, key, path));
        }
        return resource;
    }

    /**
     * Get a list of all extension sources and libraries from a project for a specific platform.
     * @param project
     * @return A list of ExtenderResource that can be supplied to ExtenderClient
     */
    public static List<ExtenderResource> getExtensionSources(Project project, Platform platform, Map<String, String> appmanifestOptions) throws CompileExceptionError, IOException {
        List<ExtenderResource> sources = new ArrayList<>();

        List<String> platformFolderAlternatives = new ArrayList<String>(Arrays.asList(platform.getExtenderPaths()));
        platformFolderAlternatives.add("common");

        // Find app manifest if there is one
        {
            IResource resource = getProjectResource(project, "native_extension", "app_manifest");
            if (resource == null) {
                 resource = new DynamicResource(project.getRootDirectory(), appManifestPath);
            }

            sources.add( new FSAppManifestResource(resource, project.getRootDirectory(), appManifestPath, appmanifestOptions ));
        }
        // Find R8 keep rules if specified. The selected resource is the complete
        // project-level configuration, just like a custom Android manifest.
        if (isAndroidPlatform(platform)) {
            IResource resource = getProjectResource(project, "android", "r8_keep_rules");
            if (resource != null) {
                sources.add(new FSAliasResource(resource, project.getRootDirectory(), r8KeepRulesPath));
            }
        }

        // For iOS and macOS only: Add the project privacy manifest 
        if (platform == Platform.Arm64Ios || platform == Platform.Arm64IosSim) {
            IResource resource = getProjectResource(project, "ios", "privacymanifest");
            if (resource != null) {
                sources.add(new FSAliasResource(resource, project.getRootDirectory(), privacyManifestPath));
            }
        }
        else if (platform == Platform.Arm64MacOS || platform == Platform.X86_64MacOS) {
            IResource resource = getProjectResource(project, "osx", "privacymanifest");
            if (resource != null) {
                sources.add(new FSAliasResource(resource, project.getRootDirectory(), privacyManifestPath));
            }
        }

        // Find engine extension folders
        List<String> extensionFolders = getEngineExtensionFolders(project);
        for (String extension : extensionFolders) {
            IResource resource = project.getResource(extension + "/" + ExtenderClient.extensionFilename);
            if (!resource.exists()) {
                throw new CompileExceptionError(resource, 1, "Resource doesn't exist!");
            }

            sources.add( new FSExtenderResource( resource ) );
            sources.addAll( listFilesRecursive( project, extension + "/include/" ) );
            sources.addAll( listFilesRecursive( project, extension + "/src/") );
            sources.addAll( listFilesRecursive( project, extension + "/commonsrc/") );
            sources.addAll( listFilesRecursive( project, extension + "/pluginsrc/") );

            // Get "lib" and "manifest" folders; branches of into sub folders such as "common" and platform specifics
            for (String platformAlt : platformFolderAlternatives) {
                sources.addAll( listFilesRecursive( project, extension + "/lib/" + platformAlt + "/") );
                sources.addAll( listFilesRecursive( project, extension + "/manifests/" + platformAlt + "/") );
                sources.addAll( listFilesRecursive( project, extension + "/res/" + platformAlt + "/") );
            }
        }

        return sources;
    }

    static private String createExtensionManifest(String name, Platform platform, Map<String, Object> options) {
        String ln = System.lineSeparator();
        StringBuilder s = new StringBuilder(String.format("name: %s", name) + ln);
        s.append("platforms:").append(ln);
        s.append(String.format("  %s:", platform.getExtenderPair())).append(ln);
        s.append(String.format("    context:" + ln));

        for (String key : options.keySet()) {
            Object value = options.get(key);
            StringBuilder svalue = null;
            if (value instanceof String) {
                svalue = new StringBuilder((String) value);
            } else if (value instanceof List) {
                svalue = new StringBuilder("[");
                List<Object> l = (List<Object>)value;
                int length = l.size();
                for (int i = 0; i < length; ++i) {
                    String vv = (String)l.get(i);
                    svalue.append("'").append(vv).append("'");
                    if (i < length-1) {
                        svalue.append(", ");
                    }
                }
                svalue.append("]").append(ln);
            }
            s.append(String.format("      %s: %s", key, svalue.toString())).append(ln);
        }
        return s.toString();
    }

    public static List<ExtenderResource> getLibrarySources(Project project, Platform platform,
                                                        Map<String, String> appmanifestOptions,
                                                        Map<String, Object> compilerOptions,
                                                        String libraryName,
                                                        List<String> sourceDirs) throws CompileExceptionError, IOException {
        List<ExtenderResource> sources = new ArrayList<>();

        String rootDirectory = project.getRootDirectory();

        // Find app manifest if there is one
        {
            IResource resource = getProjectResource(project,  "native_extension", "app_manifest");
            if (resource == null) {
                 resource = new DynamicResource(rootDirectory, appManifestPath);
            }

            sources.add( new FSAppManifestResource(resource, rootDirectory, appManifestPath, appmanifestOptions ));
        }

        String manifestContent = ExtenderUtil.createExtensionManifest(libraryName, platform, compilerOptions);

        // Create dummy extension manifest
        IResource manifestResource = new DynamicResource(rootDirectory, "ext.manifest", manifestContent.getBytes());
        sources.add(new FSExtenderResource(manifestResource));

        File rootDirectoryFile = new File(rootDirectory);
        for (String path : sourceDirs) {
            File dir = new File(path);

            if (dir.isDirectory() && dir.exists()) {
                sources.addAll(listFilesRecursive(dir, dir));
            } else {

                ArrayList<String> paths = new ArrayList<>();
                project.findResourcePaths(path, paths);
                for (String p : paths) {
                    IResource r = project.getResource(p);
                    // Note: findResourcePaths will return the supplied path even if it's not a file.
                    // We need to check if the resource is not a directory before adding it to the list of paths found.
                    if (!r.isFile()) {
                        continue;
                    }

                    String alias = String.format("%s/src/%s", libraryName, r.getPath());
                    sources.add(new FSAliasResource(r, project.getRootDirectory(), alias));
                }
            }
        }

        return sources;
    }

    /** Makes sure the project doesn't have duplicates wrt relative paths.
     * This is important since we use both files on disc and in memory. (DEF-3868, )
     * @return Doesn't return anything. It throws CompileExceptionError if the check fails.
     */
    public static void checkProjectForDuplicates(Project project) throws CompileExceptionError {
        TimeProfiler.start("checkProjectForDuplicates");
        Map<String, IResource> files = new HashMap<String, IResource>();

        ArrayList<String> paths = new ArrayList<>();
        project.findResourcePaths("", paths);
        for (String p : paths) {
            IResource r = project.getResource(p);
            if (!r.isFile()) // Skip directories
                continue;

            if (files.containsKey(r.getPath())) {
                IResource previous = files.get(r.getPath());
                TimeProfiler.stop();
                throw new CompileExceptionError(r, 0, String.format("The files' relative path conflict:\n'%s' and\n'%s", r.getAbsPath(), previous.getAbsPath()));
            }
            files.put(r.getPath(), r);
        }
        TimeProfiler.stop();
    }

    /** Get the platform manifests from the extensions
     */
    public static List<IResource> getExtensionPlatformManifests(Project project, Platform platform) throws CompileExceptionError {
        List<IResource> out = new ArrayList<>();

        List<String> platformFolderAlternatives = new ArrayList<String>(Arrays.asList(platform.getExtenderPaths())); // we skip "common" here since it makes little sense

        // Find extension folders
        List<String> extensionFolders = getExtensionFolders(project);
        for (String extension : extensionFolders) {
            for (String platformAlt : platformFolderAlternatives) {
                List<ExtenderResource> files = listFilesRecursive( project, extension + "/manifests/" + platformAlt + "/");
                for (ExtenderResource r : files) {
                    if (!(r instanceof FSExtenderResource))
                        continue;
                    File f = new File(((FSExtenderResource)r).getAbsPath());
                    out.add( ((FSExtenderResource)r).getResource() );
                }
            }
        }
        return out;
    }

    /**
     * Collect resources from a specific project path and a list of exclude paths.
     * @param project
     * @param platform String representing the target platform.
     * @param excludes A list of project relative paths for resources to exclude.
     * @return Returns a map with output paths as keys and the corresponding IResource that should be used as value.
     * @throws CompileExceptionError if a output conflict occurs.
     */
    public static Map<String, IResource> collectResources(Project project, String path, List<String> excludes) throws CompileExceptionError {
        if (excludes == null) {
            excludes = new ArrayList<>();
        }

        // Make sure the path has Unix separators, since this is how
        // paths are specified game project relative internally.
        path = FilenameUtils.separatorsToUnix(path);

        HashMap<String, IResource> resources = new HashMap<String, IResource>();
        ArrayList<String> paths = new ArrayList<>();
        project.findResourcePaths(path, paths);
        for (String p : paths) {
            String pathProjectAbsolute = "/" + p;
            if (!excludes.contains(pathProjectAbsolute)) {
                IResource r = project.getResource(p);
                // Note: findResourcePaths will return the supplied path even if it's not a file.
                // We need to check if the resource is not a directory before adding it to the list of paths found.
                if (r.isFile()) {
                    String bundleRelativePath = pathProjectAbsolute.substring(path.length());
                    resources.put(bundleRelativePath, r);
                }
            }
        }

        return resources;
    }
    private static String[] getBundleResourcePaths(Project project) {
        return project.getProjectProperties().getStringArrayValue("project", "bundle_resources", new String[0]);
    }

    // Removes resources that starts with the string
    // E.g. remove Android specific resources (aapt) from the list of bundle resources
    private static Map<String, IResource> pruneResourcesWithString(Map<String, IResource> resources, String pattern) {
        Map<String, IResource> tmp = new HashMap<>();
        for (String relativePath : resources.keySet()) {

            if (relativePath.startsWith(pattern)) {
                continue;
            }
            tmp.put(relativePath, resources.get(relativePath));
        }
        return tmp;
    }

    /**
     * Collect bundle resources based on a Project and a target platform string used to collect correct platform specific resources.
     * @param project
     * @param platform String representing the target platform.
     * @return Returns a map with output paths as keys and the corresponding IResource that should be used as value.
     * @throws CompileExceptionError if a output conflict occurs.
     */
    public static Map<String, IResource> collectBundleResources(Project project, List<Platform> platforms) throws CompileExceptionError {

        Map<String, IResource> bundleResources = new HashMap<String, IResource>();
        List<String> bundleExcludeList = trimExcludePaths(Arrays.asList(project.getProjectProperties().getStringValue("project", "bundle_exclude_resources", "").split(",")));
        List<String> platformFolderAlternatives = new ArrayList<String>();
        platformFolderAlternatives.add("common");
        for (Platform platform : platforms) {
            for (String platformAlt : platform.getExtenderPaths()) {        // e.g. "ios" + "armv7-ios"
                if (!platformFolderAlternatives.contains(platformAlt)) {
                    platformFolderAlternatives.add(platformAlt);
                }
            }
        }

        // Project specific bundle resources
        String[] bundleResourcesPaths = getBundleResourcePaths(project);
        for (String bundleResourcesPath : bundleResourcesPaths) {
            for (String platformAlt : platformFolderAlternatives) {
                String platformPath = FilenameUtils.concat(bundleResourcesPath, platformAlt + "/");
                Map<String, IResource> projectBundleResources = ExtenderUtil.collectResources(project, platformPath, bundleExcludeList);
                String platformResourcePath = "res/"; // the paths are relative to platformPath
                projectBundleResources = ExtenderUtil.pruneResourcesWithString(projectBundleResources, platformResourcePath);
                mergeBundleMap(bundleResources, projectBundleResources, true);
            }
        }

        // Get bundle resources from extensions
        List<String> extensionFolders = getExtensionFolders(project);
        for (String extension : extensionFolders) {
            for (String platformAlt : platformFolderAlternatives) {
                String platformPath = FilenameUtils.concat("/" + extension, "res/" + platformAlt + "/");
                Map<String, IResource> extensionBundleResources = ExtenderUtil.collectResources(project, platformPath, bundleExcludeList);
                String platformResourcePath = "res/"; // the paths are relative to platformPath
                extensionBundleResources = ExtenderUtil.pruneResourcesWithString(extensionBundleResources, platformResourcePath);
                mergeBundleMap(bundleResources, extensionBundleResources, true);
            }
        }

        return bundleResources;
    }


    public static boolean matchesAndroidAssetDirectoryName(String name) {
        // For the list of reserved names, see Table 1: https://developer.android.com/guide/topics/resources/providing-resources
        String[] assetDirs = new String[]{"values", "xml", "layout", "animator", "anim", "color", "drawable", "mipmap", "menu", "raw", "font"};
        for (String reserved : assetDirs) {
            if (name.startsWith(reserved)) {
                return true;
            }
        }
        return false;
    }

    // returns true if any sub directory has an android asset directory name
    public static boolean isAndroidAssetDirectory(Project project, String path) {
        List<String> subdirs = new ArrayList<>();

        // Make sure the path has Unix separators, since this is how
        // paths are specified game project relative internally.
        path = FilenameUtils.separatorsToUnix(path);
        project.findResourceDirs(path, subdirs);

        for (String subdir : subdirs) {
            String name = FilenameUtils.getName(FilenameUtils.normalizeNoEndSeparator(subdir));
            if (ExtenderUtil.matchesAndroidAssetDirectoryName(name)) {
                return true;
            }
        }
        return false;
    }

    private static boolean areFilesIdentical(IResource src, File tgt) {
        try {
            byte[] sha1_src = src.sha1();
            byte[] sha1_tgt = FileUtil.calculateSha1(tgt);
            return Arrays.equals(sha1_src, sha1_tgt);
        } catch(Exception e) {
            return false;
        }
    }

    // Collects all resources (even those inside the zip packages) and stores them into one single folder
    public static void storeResources(File targetDirectory, Map<String, IResource> resources) throws CompileExceptionError {
        for (String relativePath : resources.keySet()) {
            IResource r = resources.get(relativePath);
            File outputFile = new File(targetDirectory, relativePath);
            if (!outputFile.getParentFile().exists()) {
                outputFile.getParentFile().mkdirs();
            }

            if (outputFile.exists() && areFilesIdentical(r, outputFile)) {
                continue;
            }

            try {
                byte[] data = r.getContent();
                FileUtils.writeByteArrayToFile(outputFile, data);
            } catch (Exception e) {
                throw new CompileExceptionError(r, 0, e);
            }
        }
    }

    private static boolean isPluginZip(String resourcePath) {
        Platform hostPlatform = Platform.getHostPlatform();
        return resourcePath.endsWith("plugins/common.zip")
                || resourcePath.endsWith("plugins/" + hostPlatform.getPair() + ".zip")
                || resourcePath.endsWith("plugins/" + hostPlatform.getOs() + ".zip");
    }

    private static int getPluginZipSpecificity(String resourcePath) {
        String baseName = FilenameUtils.getBaseName(resourcePath);
        if (baseName.equals("common")) {
            return 0;
        } else if (baseName.contains("-")) {
            return 2;
        } else {
            return 1;
        }
    }

    private static File storeResource(File targetDirectory, IResource resource) throws CompileExceptionError {
        String relativePath = resource.getPath();
        File outputFile = new File(targetDirectory, relativePath);
        if (!outputFile.getParentFile().exists()) {
            outputFile.getParentFile().mkdirs();
        }

        // We do this because we might be called from within the editor, which might have the .dll's locked.
        // and so we don't want to fail copying those if we can avoid it.
        if (outputFile.exists() && areFilesIdentical(resource, outputFile)) {
            return outputFile;
        }

        try {
            byte[] data = resource.getContent();
            FileUtils.writeByteArrayToFile(outputFile, data);
            String outputPath = outputFile.toString();
            if (outputPath.contains("/plugins/bin/")) {
                outputFile.setExecutable(true);
            }
            return outputFile;
        } catch (Exception e) {
            throw new CompileExceptionError(resource, 0, e);
        }
    }

    public static void storeResources(File targetDirectory, List<IResource> resources) throws CompileExceptionError {
        Map<Boolean, List<IResource>> separatedResources = resources.stream().collect(Collectors.groupingBy(r -> isPluginZip(r.getPath())));
        // sort plugin zips in specificity order, then extract
        List<IResource> pluginZips = separatedResources.getOrDefault(true, Collections.emptyList());
        pluginZips.sort(Comparator.comparingInt(zip -> getPluginZipSpecificity(zip.getPath())));
        for (IResource zipResource : pluginZips) {
            File outputFile = storeResource(targetDirectory, zipResource);
            ZipMountPoint zip = new ZipMountPoint(new DefaultFileSystem(), outputFile.toString());
            try {
                zip.mount();
                ArrayList<String> results = new ArrayList<>();
                zip.walk("", new FileSystemWalker(), results);
                storeResources(outputFile.getParentFile(), results.stream().map(zip::get).collect(Collectors.toList()));
            } catch (IOException e) {
                throw new CompileExceptionError(zipResource, 0, e);
            } finally {
                zip.unmount();
            }
        }
        // simply extract other resources
        for (IResource resource : separatedResources.getOrDefault(false, Collections.emptyList())) {
            storeResource(targetDirectory, resource);
        }
    }

    private static Map<String, IResource> prependResourcePaths(Map<String, IResource> resources, String prefix) {
        Map<String, IResource> tmp = new HashMap<>();
        for (String relativePath : resources.keySet()) {
            // make sure the resources under /res/** doesn't collide between extensions by prepending the extension name
            String key = FilenameUtils.concat(prefix, Project.stripLeadingSlash(relativePath));
            tmp.put(key, resources.get(relativePath));
        }
        return tmp;
    }

    public static Map<String, IResource> getAndroidResources(Project project) throws CompileExceptionError {

        Map<String, IResource> androidResources = new HashMap<String, IResource>();
        List<String> bundleExcludeList = trimExcludePaths(Arrays.asList(project.getProjectProperties().getStringValue("project", "bundle_exclude_resources", "").split(",")));
        List<String> platformFolderAlternatives = new ArrayList<String>();

        List<String> armv7ExtenderPaths = new ArrayList<String>(Arrays.asList(Platform.Armv7Android.getExtenderPaths()));
        List<String> arm64ExtenderPaths = new ArrayList<String>(Arrays.asList(Platform.Arm64Android.getExtenderPaths()));
        List<String> x86_64ExtenderPaths = new ArrayList<String>(Arrays.asList(Platform.X86_64Android.getExtenderPaths()));
        Set<String> set = new LinkedHashSet<>(armv7ExtenderPaths);
        set.addAll(arm64ExtenderPaths);
        set.addAll(x86_64ExtenderPaths);
        platformFolderAlternatives = new ArrayList<>(set);

        // Project specific bundle resources
        for (String bundleResourcesPath : getBundleResourcePaths(project)) {
            if (bundleResourcesPath.length() > 0) {
                for (String platformAlt : platformFolderAlternatives) {
                    String platformPath = FilenameUtils.concat(bundleResourcesPath, platformAlt + "/res/");
                    if (ExtenderUtil.isAndroidAssetDirectory(project, platformPath)) {
                        Map<String, IResource> projectBundleResources = ExtenderUtil.collectResources(project, platformPath, bundleExcludeList);
                        projectBundleResources = ExtenderUtil.prependResourcePaths(projectBundleResources, Project.stripLeadingSlash(bundleResourcesPath).replace('/', '_'));
                        mergeBundleMap(androidResources, projectBundleResources, false);
                    } else {
                        List<String> subdirs = new ArrayList<>();
                        project.findResourceDirs(platformPath, subdirs);
                        for (String subdir : subdirs) {
                            String subdirPath = FilenameUtils.concat(platformPath, subdir);
                            Map<String, IResource> projectBundleResources = ExtenderUtil.collectResources(project, subdirPath, bundleExcludeList);
                            projectBundleResources = ExtenderUtil.prependResourcePaths(projectBundleResources, Project.stripLeadingSlash(bundleResourcesPath + "/" + subdir).replace('/', '_'));
                            mergeBundleMap(androidResources, projectBundleResources, false);
                        }
                    }
                }
            }
        }

        // Get bundle resources from extensions
        List<String> extensionFolders = getExtensionFolders(project);
        for (String extension : extensionFolders) {
            for (String platformAlt : platformFolderAlternatives) {
                String platformPath = FilenameUtils.concat("/" + extension, "res/" + platformAlt + "/res/");
                if (ExtenderUtil.isAndroidAssetDirectory(project, platformPath)) {
                    Map<String, IResource> projectBundleResources = ExtenderUtil.collectResources(project, platformPath, bundleExcludeList);
                    projectBundleResources = ExtenderUtil.prependResourcePaths(projectBundleResources, extension);
                    mergeBundleMap(androidResources, projectBundleResources, false);

                } else {
                    List<String> subdirs = new ArrayList<>();
                    project.findResourceDirs(platformPath, subdirs);
                    for (String subdir : subdirs) {
                        String subdirPath = FilenameUtils.concat(platformPath, subdir);
                        Map<String, IResource> projectBundleResources = ExtenderUtil.collectResources(project, subdirPath, bundleExcludeList);
                        projectBundleResources = ExtenderUtil.prependResourcePaths(projectBundleResources, extension + "/" + subdir);
                        mergeBundleMap(androidResources, projectBundleResources, false);
                    }
                }
            }
        }

        return androidResources;
    }

    /**
     * Write a resource to a file.
     * @param resource The resource to write to disk.
     * @param outputFile File object pointing to the file to write resource to.
     * @throws IOException
     */
    public static void writeResourceToFile(IResource resources, File outputFile) throws IOException {
        outputFile.getParentFile().mkdirs();
        FileUtils.writeByteArrayToFile(outputFile, resources.getContent());
    }

    /**
     * Write a map of bundle resources to a specific disk directory.
     * @param resources Map of resources to write to disk.
     * @param directory File object pointing to a output directory.
     * @throws IOException
     */
    public static void writeResourcesToDirectory(Map<String, IResource> resources, File directory) throws IOException {
        Iterator<Map.Entry<String, IResource>> it = resources.entrySet().iterator();
        while (it.hasNext()) {
            Map.Entry<String, IResource> entry = it.next();
            File outputFile = new File(directory, entry.getKey());
            writeResourceToFile(entry.getValue(), outputFile);
        }
    }

    /**
     * Write a map of bundle resources to a Zip output stream.
     * @param resources Map of resources to write to disk.
     * @param zipOutputStream A ZipOutputStream where bundle resources should be written as Zip entries.
     * @throws IOException
     */
    public static void writeResourcesToZip(Map<String, IResource> resources, ZipOutputStream zipOutputStream) throws IOException {
        Iterator<Map.Entry<String, IResource>> it = resources.entrySet().iterator();
        while (it.hasNext()) {
            Map.Entry<String, IResource> entry = it.next();
            ZipEntry ze = new ZipEntry(normalize(entry.getKey(), true));
            zipOutputStream.putNextEntry(ze);
            zipOutputStream.write(entry.getValue().getContent());
        }
    }

    // For debugging purposes
    public static void writeResourcesToZip(List<ExtenderResource> source, ZipOutputStream zipOutputStream) throws IOException {
        for (ExtenderResource s : source) {
            ZipEntry ze = new ZipEntry(normalize(s.getPath(), true));
            zipOutputStream.putNextEntry(ze);
            zipOutputStream.write(s.getContent());
            zipOutputStream.closeEntry();
        }
    }

    /** Finds a resource given a relative path
     * @param path  The relative path to the resource
     * @param source A list of all source files
     * @return The resource, or null if not found
     */
    public static IResource getResource(String path, List<ExtenderResource> source) {
        for (ExtenderResource r : source) {
            if (r.getPath().equals(path)) {
                if (r instanceof ExtenderUtil.FSExtenderResource) {
                    ExtenderUtil.FSExtenderResource fsr = (ExtenderUtil.FSExtenderResource)r;
                    return fsr.getResource();
                } else {
                    // It was a generated file (e.g. R.java) which doesn't exist in the project
                    break;
                }
            }
        }
        return null;
    }

    private static int countLines(String str){
       String[] lines = str.split("\r\n|\r|\n");
       return lines.length;
    }

    public static Map<String, Object> readYaml(IResource resource) throws IOException {
        return readYaml(resource, new Yaml());
    }

    private static Map<String, Object> readYaml(IResource resource, Yaml parser) throws IOException {
        String yaml = new String(resource.getContent(), StandardCharsets.UTF_8);
        if (yaml.contains("\t")) {
            int numLines = 1 + countLines(yaml.substring(0, yaml.indexOf("\t")));
            throw new IOException(String.format("%s:%d: error: Manifest files are YAML files and cannot contain tabs. Indentation should be done with spaces.", resource.getAbsPath(), numLines));
        }

        try {
            return parser.load(yaml);
        } catch(YAMLException e) {
            throw new IOException(String.format("%s:1: error: %s", resource.getAbsPath(), e));
        }
    }

    private static final class ExtensionManifestConstructor extends SafeConstructor {
        @Override
        public Object getSingleData(Class<?> type) {
            var root = composer.getSingleNode();
            if (root == null || Tag.NULL.equals(root.getTag())) {
                return null;
            }
            if (root instanceof MappingNode mapping) {
                flattenMapping(mapping);
                var fields = mapping.getValue();
                for (int i = 0; i < fields.size(); i++) {
                    NodeTuple field = fields.get(i);
                    if (field.getKeyNode() instanceof ScalarNode key && key.getValue().equals("name")
                            && field.getValueNode() instanceof ScalarNode name && !Tag.NULL.equals(name.getTag())) {
                        // Extender reads name as a String, so preserve scalars such as On and OFF verbatim.
                        var stringName = new ScalarNode(Tag.STR, name.getValue(), name.getStartMark(), name.getEndMark(), name.getScalarStyle());
                        fields.set(i, new NodeTuple(key, stringName));
                        break;
                    }
                }
            }
            return constructDocument(root);
        }
    }

    private static boolean isListOfStrings(Object l) {
        if (!(l instanceof List)) {
            return false;
        }
        List<Object> list = (List<Object>)l;
        for (Object o : list) {
            if (!(o instanceof String)) {
                return false;
            }
        }
        return true;
    }

    private static boolean isMap(Object o) {
        return o instanceof Map<?, ?>;
    }

    private static boolean isSameClass(Object a, Object b) {
        if (isMap(a)) return isMap(b);
        if (isListOfStrings(a)) return isListOfStrings(b);
        return a.getClass().equals(b.getClass());
    }

    /* Merges a and b
    Lists are merged: a + b = [*a, *b]
    Strings are not allowed, they will throw an error
    */
    @SuppressWarnings("unchecked")
    public static Map<String, Object> mergeManifestContext(Map<String, Object> a, Map<String, Object> b) throws RuntimeException {
        Map<String, Object> merged = new HashMap<String, Object>();
        Set<String> allKeys = new HashSet<String>();
        allKeys.addAll(a.keySet());
        allKeys.addAll(b.keySet());
        for (String key : allKeys) {
            Object objA = a.getOrDefault(key, null);
            Object objB = b.getOrDefault(key, null);
            if (objA == null || objB == null) {
                merged.put(key, objA == null ? objB : objA);
                continue;
            }

            if (!isSameClass(objA, objB)) {
                throw new RuntimeException(String.format("Class types differ: '%s' != '%s' for values '%s' and '%s'", objA.getClass(), objB.getClass(), objA, objB));
            }

            if (isListOfStrings(objA)) {
                List<String> listA = (List<String>)objA;
                List<String> listB = (List<String>)objB;
                List<String> list = new ArrayList<String>();
                list.addAll(listA);
                list.addAll(listB);
                merged.put(key, list);
            } else if (isMap(objA)) {
                Map<String, Object> mergedChildren = ExtenderUtil.mergeManifestContext((Map<String, Object>)objA, (Map<String, Object>)objB);
                merged.put(key, mergedChildren);
            } else {
                throw new RuntimeException(String.format("Unsupported value types: '%s' != '%s' for values '%s' and '%s'", objA.getClass(), objB.getClass(), objA, objB));
            }
        }
        return merged;
    }

    /*
    Reads all extension manifests and merges the platform context + children.
    An example of a manifest:

    name: foo
    platforms:
        armv7-android:
            context:
                ...
            bundle:
                ...
            ...


    In this case the values _under_ 'armv7-android' will be returned.
    */

    public static Map<String, Object> getPlatformSettingsFromExtensions(Project project, String platform) throws CompileExceptionError {
        List<String> folders = ExtenderUtil.getExtensionFolders(project);
        Map<String, Object> ctx = new HashMap<String, Object>();
        for (String folder : folders) {
            IResource resource = project.getResource(folder + "/" + ExtenderClient.extensionFilename);

            ctx = addManifest(resource, ctx, platform);
        }
        return ctx;
    }

    public static Map<String, Object> addManifest(IResource resource, Map<String, Object> ctx, String platform) throws CompileExceptionError {
        Map<String, Object> manifest = null;
        try {
            manifest = ExtenderUtil.readYaml(resource);
        } catch (Exception e) {
            throw new CompileExceptionError(resource, -1, e);
        }

        if (manifest == null) {
            throw new CompileExceptionError(resource, -1, "Could not parse extension manifest file.");
        }

        Map<String, Object> platforms = (Map<String, Object>) manifest.getOrDefault("platforms", null);
        if (platforms == null) {
            return ctx;
        }

        Map<String, Object> platform_ctx = (Map<String, Object>) platforms.getOrDefault(platform, null);
        if (platform_ctx == null) {
            return ctx;
        }

        try {
            ctx = mergeManifestContext(ctx, platform_ctx);
        } catch (RuntimeException e) {
            e.printStackTrace(System.out);
            throw new CompileExceptionError(resource, -1, String.format("Extension manifest '%s' contains invalid values: %s", resource.getAbsPath(), e));
        }
        return ctx;
    }

    public static Map<String, Object>getPlatformSettings(Project project, String platform) throws CompileExceptionError, IOException {
        Map<String, Object> platformSettingsFromExtensions = getPlatformSettingsFromExtensions(project, platform);
        IResource projectAppManifest = getProjectResource(project, "native_extension", "app_manifest");
        Map<String, Object> platformSettings = platformSettingsFromExtensions;
        if (projectAppManifest != null) {
            platformSettings = addManifest(projectAppManifest, platformSettingsFromExtensions, platform);
        }
        return platformSettings;
    }

    private record ParsedManifest(IResource resource, Map<String, Object> yaml) {
        private Map<String, Object> context(String section) {
            Map<String, Object> platforms = (Map<String, Object>) yaml.get("platforms");
            Map<String, Object> settings = platforms == null ? null : (Map<String, Object>) platforms.get(section);
            Map<String, Object> context = settings == null ? null : (Map<String, Object>) settings.get("context");
            return context == null ? Map.of() : context;
        }
    }

    private static void mergeLibraryContext(Map<String, List<String>> libraries, Map<String, ?> context) {
        for (Map.Entry<String, ?> entry : context.entrySet()) {
            String key = entry.getKey();
            boolean replace = key.endsWith("_replace");
            if (replace) {
                key = key.substring(0, key.length() - "_replace".length());
            }
            if (!List.of("libs", "engineLibs", "includeLibs", "excludeLibs", "linkFlags").contains(key) || entry.getValue() == null) {
                continue;
            }
            boolean stringList = isListOfStrings(entry.getValue());
            if (!stringList && !key.equals("linkFlags")) {
                throw new IllegalArgumentException("Manifest library settings must be lists of strings: " + entry.getKey());
            }
            List<String> items = stringList ? (List<String>) entry.getValue()
                    : entry.getValue() instanceof String flag ? List.of(flag) : List.of();
            if (replace || !libraries.containsKey(key)) {
                libraries.put(key, new ArrayList<>(items));
            } else {
                libraries.get(key).addAll(items);
            }
        }
    }

    private static String literalManifestVariables(String expression) {
        int begin = expression.indexOf("{{");
        if (begin < 0) {
            return expression;
        }
        int end = expression.indexOf("}}", begin + 2) + 2;
        return expression.substring(0, begin)
                + expression.substring(begin, end).replace("{", "\\{").replace("}", "\\}").replace(".", "\\.")
                + literalManifestVariables(expression.substring(end));
    }

    private static boolean matchesLibrary(List<String> expressions, String library) {
        for (String expression : expressions) {
            if (expression.equals(library) || library.matches(literalManifestVariables(expression))) {
                return true;
            }
        }
        return false;
    }

    private static void applyLibraryFilters(Map<String, List<String>> libraries, Map<String, ?> context, String... keys) {
        List<String> excludes = (List<String>) context.get("excludeLibs");
        List<String> includes = (List<String>) context.get("includeLibs");
        for (String key : keys) {
            List<String> items = libraries.get(key);
            if (items == null) {
                continue;
            }
            // Extender appends included items after exclusions, in their original order.
            List<String> included = includes == null ? List.of() : items.stream()
                    .filter(library -> matchesLibrary(includes, library)).collect(Collectors.toList());
            if (excludes != null) {
                items.removeIf(library -> matchesLibrary(excludes, library));
            }
            for (String library : included) {
                if (!items.contains(library)) {
                    items.add(library);
                }
            }
        }
    }

    /** Lua implementations used by the engines in a build. */
    public enum LuaRuntime { LUA51, LUAJIT, MIXED }

    private static LuaRuntime getLibraryLuaRuntime(Platform platform, String library) {
        if (platform.isWindows()) {
            library = normalizeLibraryName(library.toLowerCase(Locale.ROOT));
        }
        return switch (library) {
            case "lua" -> LuaRuntime.LUA51;
            case "luajit-5.1" -> LuaRuntime.LUAJIT;
            default -> null;
        };
    }

    private static LuaRuntime getLinkFlagLuaRuntime(Platform platform, List<String> flags) {
        for (String flag : flags) {
            if (!flag.startsWith("-Wl,") && !flag.startsWith("-l")) {
                continue;
            }
            var libraries = LINK_LIBRARY_OPTION.matcher(flag.startsWith("-Wl,") ? flag.substring(4) : flag);
            while (libraries.find()) {
                LuaRuntime runtime = getLibraryLuaRuntime(platform, libraries.group(1));
                if (runtime != null) {
                    return runtime;
                }
            }
        }
        return null;
    }

    /** The runtimes that will load the shared scripts for these architectures. */
    public static LuaRuntime getLuaRuntime(Project project, List<Platform> architectures) throws IOException, CompileExceptionError {
        Map<String, ParsedManifest> extensions = new TreeMap<>();
        Yaml extensionParser = new Yaml(new ExtensionManifestConstructor());
        for (String folder : getEngineExtensionFolders(project)) {
            IResource resource = project.getResource(folder + "/" + ExtenderClient.extensionFilename);
            Map<String, Object> manifest = readYaml(resource, extensionParser);
            if (manifest == null || !(manifest.get("name") instanceof String)) {
                throw new CompileExceptionError(resource, -1, "Extension manifest must specify a name.");
            }
            extensions.put((String) manifest.get("name"), new ParsedManifest(resource, manifest));
        }
        IResource appManifest = getProjectResource(project, "native_extension", "app_manifest");
        ParsedManifest app = null;
        if (appManifest != null) {
            Map<String, Object> manifest = readYaml(appManifest);
            if (manifest == null) {
                throw new CompileExceptionError(appManifest, -1, "Could not parse app manifest file.");
            }
            migrateAppManifest(manifest);
            app = new ParsedManifest(appManifest, manifest);
        }
        // CMake's MemorySanitizer build links stock Lua directly, outside Extender.
        String lua51Platform = System.getProperty("defold.bob.lua51.platform");
        boolean usesLua51 = false;
        boolean usesLuaJIT = false;
        for (Platform platform : architectures) {
            LuaRuntime selected = platform.getPair().equals(lua51Platform) ? LuaRuntime.LUA51
                    : getLuaRuntime(platform, extensions.values(), app);
            usesLua51 |= selected != LuaRuntime.LUAJIT;
            usesLuaJIT |= selected != LuaRuntime.LUA51;
            if (usesLuaJIT && usesLua51) {
                return LuaRuntime.MIXED;
            }
        }
        return usesLuaJIT ? LuaRuntime.LUAJIT : LuaRuntime.LUA51;
    }

    private static LuaRuntime getLuaRuntime(Platform platform, Collection<ParsedManifest> extensions, ParsedManifest app) throws CompileExceptionError {
        String pair = platform.getExtenderPair();
        List<String> sections = List.of("common", pair.substring(pair.indexOf('-') + 1), pair);

        // Start with the Lua provider in share/extender/build_input.yml for this platform.
        String defaultLibrary = platform.matchesOS(OS.OS_ID_WEB) ? "lua" : "luajit-5.1";
        if (platform.isWindows()) {
            defaultLibrary = "libluajit-5.1";
        }
        Map<String, List<String>> libraries = new HashMap<>();
        libraries.put("engineLibs", new ArrayList<>(List.of(defaultLibrary)));
        for (ParsedManifest extension : extensions) {
            try {
                for (String section : sections) {
                    Map<String, Object> context = extension.context(section);
                    mergeLibraryContext(libraries, context);
                    applyLibraryFilters(libraries, context, "libs", "engineLibs");
                }
            } catch (RuntimeException e) {
                throw new CompileExceptionError(extension.resource(), -1, e);
            }
        }
        if (app != null) {
            Map<String, List<String>> appContext = new HashMap<>();
            try {
                for (String section : sections) {
                    // Extender normalizes each app section before combining it, and filters only once.
                    Map<String, List<String>> context = new HashMap<>();
                    mergeLibraryContext(context, app.context(section));
                    mergeLibraryContext(appContext, context);
                }
                mergeLibraryContext(libraries, appContext);
                applyLibraryFilters(libraries, appContext, "libs", "engineLibs");
            } catch (RuntimeException e) {
                throw new CompileExceptionError(app.resource(), -1, e);
            }
        }
        // Extender passes explicit linker flags before the library lists.
        LuaRuntime fromLinkFlags = getLinkFlagLuaRuntime(platform, libraries.getOrDefault("linkFlags", List.of()));
        if (fromLinkFlags != null) {
            return fromLinkFlags;
        }
        // Extender links static archives supplied in an extension's lib/<platform> directories as ext.libs.
        List<String> extLibs = new ArrayList<>();
        List<String> providers = platform.isWindows() ? List.of("lua", "liblua", "luajit-5.1", "libluajit-5.1")
                : List.of("lua", "luajit-5.1");
        for (String provider : providers) {
            String filename = platform.isWindows() ? provider + ".lib" : "lib" + provider + ".a";
            for (String directory : platform.getExtenderPaths()) {
                String path = "lib/" + directory + "/" + filename;
                if (extensions.stream().anyMatch(extension -> extension.resource().getResource(path).exists())) {
                    extLibs.add(provider);
                    break;
                }
            }
        }
        libraries.put("ext.libs", extLibs);
        applyLibraryFilters(libraries, libraries, "ext.libs");
        // Linux's link command puts engine libraries first. Other targets put them last.
        List<String> linkOrder = platform.isLinux() ? List.of("engineLibs", "libs", "ext.libs")
                : List.of("libs", "ext.libs", "engineLibs");
        for (String key : linkOrder) {
            LuaRuntime runtime = null;
            for (String library : libraries.getOrDefault(key, List.of())) {
                LuaRuntime selected = getLibraryLuaRuntime(platform, library);
                if (selected != null) {
                    if (!key.equals("ext.libs")) {
                        return selected;
                    }
                    // Extender collects these archives in an unordered set. Either runtime can win.
                    if (runtime != null && runtime != selected) {
                        return LuaRuntime.MIXED;
                    }
                    runtime = selected;
                }
            }
            if (runtime != null) {
                return runtime;
            }
        }
        return LuaRuntime.LUA51;
    }

    public static boolean hasSymbol(String symbolName, Map<String, Object> platformSettings) throws IOException, CompileExceptionError {
        Map<String, Object> yamlPlatformContext = (Map<String, Object>) platformSettings.getOrDefault("context", null);
        if (yamlPlatformContext != null) {
            boolean symbolFound = false;
            List<String> excludedSymbols = (List<String>) yamlPlatformContext.getOrDefault("excludeSymbols", new ArrayList<String>());
            for (String symbol : excludedSymbols) {
                if (symbol.equals(symbolName)) {
                    return false;
                }
            }

            List<String> symbols = (List<String>) yamlPlatformContext.getOrDefault("symbols", new ArrayList<String>());

            for (String symbol : symbols) {
                if (symbol.equals(symbolName)) {
                    symbolFound = true;
                    break;
                }
            }
            return symbolFound;
        }

        return false;
    }
}
