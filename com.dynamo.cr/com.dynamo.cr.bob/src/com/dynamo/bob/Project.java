// Copyright 2020-2027 The Defold Foundation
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

package com.dynamo.bob;

import com.defold.extender.client.ExtenderClient;
import com.defold.extender.client.ExtenderClientException;
import com.defold.extender.client.ExtenderResource;
import com.defold.extension.pipeline.ILuaTranspiler;
import com.defold.extension.pipeline.IPlatformProvider;
import com.defold.extension.pipeline.texture.ITextureCompressor;
import com.defold.extension.pipeline.texture.TextureCompression;
import com.defold.extension.pipeline.texture.TextureCompressorPreset;
import com.dynamo.bob.archive.ArchiveBuilder;
import com.dynamo.bob.archive.EngineVersion;
import com.dynamo.bob.archive.publisher.FolderPublisher;
import com.dynamo.bob.archive.publisher.NullPublisher;
import com.dynamo.bob.archive.publisher.Publisher;
import com.dynamo.bob.archive.publisher.PublisherSettings;
import com.dynamo.bob.archive.publisher.ZipPublisher;
import com.dynamo.bob.bundle.BundleHelper;
import com.dynamo.bob.bundle.BundlerParams;
import com.dynamo.bob.bundle.IBundler;
import com.dynamo.bob.cache.ResourceCache;
import com.dynamo.bob.fs.ClassLoaderMountPoint;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.bob.fs.DefaultResource;
import com.dynamo.bob.fs.FileSystemMountPoint;
import com.dynamo.bob.fs.FileSystemWalker;
import com.dynamo.bob.fs.GltfMountPoint;
import com.dynamo.bob.fs.IFileSystem;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.fs.ResourceUtil;
import com.dynamo.bob.fs.ZipMountPoint;
import com.dynamo.bob.logging.Logger;
import com.dynamo.bob.pipeline.ExtenderUtil;
import com.dynamo.bob.pipeline.GuiCustomTypeRegistry;
import com.dynamo.bob.pipeline.GamepadBuilder;
import com.dynamo.bob.pipeline.GameProjectBuilder;
import com.dynamo.bob.pipeline.graph.BuildGraph;
import com.dynamo.bob.pipeline.IShaderCompiler;
import com.dynamo.bob.pipeline.ShaderCompilers;
import com.dynamo.bob.pipeline.TextureGenerator;
import com.dynamo.bob.plugin.IPlugin;
import com.dynamo.bob.plugin.PluginScanner;
import com.dynamo.bob.util.AppManifestMigration;
import com.dynamo.bob.util.BobProjectProperties;
import com.dynamo.bob.util.BobTempDirectory;
import com.dynamo.bob.util.BuildInputDataCollector;
import com.dynamo.bob.util.DependencyMetadata;
import com.dynamo.bob.util.Library;
import com.dynamo.bob.util.MinifyPathCollector;
import com.dynamo.bob.util.ReportGenerator;
import com.dynamo.bob.util.StringUtil;
import com.dynamo.bob.util.TimeProfiler;
import com.dynamo.graphics.proto.Graphics.PlatformProfile.OS;
import com.dynamo.graphics.proto.Graphics.TextureProfiles;
import org.apache.commons.io.FileUtils;
import org.apache.commons.io.FilenameUtils;
import org.codehaus.jackson.JsonNode;
import org.codehaus.jackson.map.ObjectMapper;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.lang.reflect.InvocationTargetException;
import java.net.ConnectException;
import java.net.URI;
import java.net.URL;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.attribute.FileTime;
import java.text.ParseException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collection;
import java.util.Collections;
import java.util.Enumeration;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Iterator;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.ServiceConfigurationError;
import java.util.ServiceLoader;
import java.util.Set;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.jar.Attributes;
import java.util.jar.JarFile;
import java.util.jar.Manifest;
import java.util.logging.Level;
import java.util.zip.ZipOutputStream;

import static org.apache.commons.io.FilenameUtils.normalizeNoEndSeparator;

/**
 * Project abstraction. Contains input files, builder, tasks, etc
 * @author Christian Murray
 *
 */
public class Project implements AutoCloseable {

    private static Logger logger = Logger.getLogger(Project.class.getName());

    public final static String LIB_DIR = ".internal/lib";
    public final static String CACHE_DIR = ".internal/cache";
    public final static String PLUGINS_DIR = "./build/plugins";
    private static ClassLoaderScanner scanner = null;
    // Compiler registries and parameter digests are shared within the JVM.
    // Editor conversion must use the same gate as ordinary Bob builds.
    private static final java.util.concurrent.locks.ReentrantLock buildLock = new java.util.concurrent.locks.ReentrantLock(true);

    private ExecutorService executor = Executors.newCachedThreadPool();
    private ResourceCache resourceCache = new ResourceCache();
    private IFileSystem fileSystem;
    private GltfMountPoint gltfMountPoint;
    private final ProjectResourceWalker resourceWalker;
    private Map<String, Class<? extends Builder>> extToBuilder = new HashMap<String, Class<? extends Builder>>();
    private List<String> inputs = new ArrayList<String>();
    private final Map<String, Set<Task.OutputFlags>> outputs = new HashMap<>();
    private HashMap<String, Task> tasks = new HashMap<String, Task>();
    private Set<String> circularDependencyChecker = new LinkedHashSet<>();
    private State state;
    private volatile BobTempDirectory tempDirectory;
    private String rootDirectory = ".";
    private String buildDirectory = "build";
    private Map<String, String> options = new HashMap<String, String>();
    private List<URI> libUrls = new ArrayList<URI>();
    private List<String> propertyFiles = new ArrayList<>();
    private final Map<String, String> projectRelativeSettingsPaths = new HashMap<>();
    private List<String> buildServerHeaders = new ArrayList<>();
    private List<String> engineBuildDirs = new ArrayList<>();
    private BobProjectProperties projectProperties;
    private Publisher publisher;
    private Map<String, Map<Long, IResource>> hashToResource = new HashMap<>();

    private TextureProfiles textureProfiles;
    private List<Class<? extends IBundler>> bundlerClasses = new ArrayList<>();
    private Set<Class<? extends IPlugin>> pluginClasses = new HashSet<>();
    private GuiCustomTypeRegistry guiCustomTypeRegistry = new GuiCustomTypeRegistry();
    private ClassLoader classLoader = null;
    private ClassLoaderScanner pipelineScanner;
    private boolean pipelineClassesScanned;
    private Map<String, Platform> pluginPlatforms = Collections.emptyMap();

    private List<Class<? extends IShaderCompiler>> shaderCompilerClasses = new ArrayList();
    private List<Class<? extends ITextureCompressor>> textureCompressorClasses = new ArrayList();

    private ArchiveBuilder archiveBuilder;

    public void setArchiveBuilder(ArchiveBuilder archiveBuilder) {
        this.archiveBuilder = archiveBuilder;
    }

    public ArchiveBuilder getArchiveBuilder() {
        return this.archiveBuilder;
    }

    public GuiCustomTypeRegistry getGuiCustomTypeRegistry() {
        return guiCustomTypeRegistry;
    }

    public Project(IFileSystem fileSystem) {
        this.fileSystem = fileSystem;
        this.resourceWalker = new ProjectResourceWalker(this, fileSystem);
        this.fileSystem.setRootDirectory(rootDirectory);
        this.fileSystem.setBuildDirectory(buildDirectory);
        clearProjectProperties();
    }

    public Project(IFileSystem fileSystem, String sourceRootDirectory, String buildDirectory) {
        this.rootDirectory = normalizeNoEndSeparator(new File(sourceRootDirectory).getAbsolutePath(), true);
        this.buildDirectory = normalizeNoEndSeparator(buildDirectory, true);
        this.fileSystem = fileSystem;
        this.resourceWalker = new ProjectResourceWalker(this, fileSystem);
        this.fileSystem.setRootDirectory(this.rootDirectory);
        this.fileSystem.setBuildDirectory(this.buildDirectory);
        clearProjectProperties();
    }

    // For the editor
    public Project(ClassLoader loader, IFileSystem fileSystem, String sourceRootDirectory, String buildDirectory) {
        this(loader, fileSystem, sourceRootDirectory, buildDirectory, null);
    }

    public Project(ClassLoader loader, IFileSystem fileSystem, String sourceRootDirectory, String buildDirectory, BobTempDirectory tempDirectory) {
        this.classLoader = loader;
        this.tempDirectory = tempDirectory;
        this.rootDirectory = normalizeNoEndSeparator(new File(sourceRootDirectory).getAbsolutePath(), true);
        this.buildDirectory = normalizeNoEndSeparator(buildDirectory, true);
        this.fileSystem = fileSystem;
        this.resourceWalker = new ProjectResourceWalker(this, fileSystem);
        this.fileSystem.setRootDirectory(this.rootDirectory);
        this.fileSystem.setBuildDirectory(this.buildDirectory);
        clearProjectProperties();
    }

    // For tests
    public void cleanupResourcePathsCache() {
        resourceWalker.clearCaches();
    }

    public void dispose() {
        discardPipelinePlugins();
        try {
            this.fileSystem.close();
        } finally {
            if (this.tempDirectory != null) {
                this.tempDirectory.close();
                this.tempDirectory = null;
            }
        }
    }

    @Override
    public void close() {
        dispose();
    }

    private BobTempDirectory getOrCreateTempDirectory() throws IOException {
        BobTempDirectory directory = this.tempDirectory;
        if (directory == null) {
            synchronized (this) {
                directory = this.tempDirectory;
                if (directory == null) {
                    directory = new BobTempDirectory();
                    this.tempDirectory = directory;
                }
            }
        }
        return directory;
    }

    public File createTempFile(String prefix, String suffix) throws IOException {
        return getOrCreateTempDirectory().createTempFile(prefix, suffix);
    }

    public File createTempDirectory(String prefix) throws IOException {
        return getOrCreateTempDirectory().createTempDirectory(prefix);
    }

    public String getRootDirectory() {
        return rootDirectory;
    }

    public String getBuildDirectory() {
        return buildDirectory;
    }

    public String getPluginsDirectory() {
        return FilenameUtils.concat(rootDirectory, PLUGINS_DIR);
    }

    public String getBinaryOutputDirectory() {
        return options.getOrDefault("binary-output", FilenameUtils.concat(rootDirectory, "build"));
    }

    public String getLibPath() {
        return FilenameUtils.concat(rootDirectory, LIB_DIR);
    }

    public String getBuildCachePath() {
        return FilenameUtils.concat(rootDirectory, CACHE_DIR);
    }

    public String getSystemEnv(String name) {
        return System.getenv(name);
    }

    public String getSystemProperty(String name) {
        return System.getProperty(name);
    }

    public String getLocalResourceCacheDirectory() {
        return option("resource-cache-local", null);
    }

    public String getRemoteResourceCacheDirectory() {
        return option("resource-cache-remote", null);
    }

    public String getRemoteResourceCacheUser() {
        return option("resource-cache-remote-user", getSystemEnv("DM_BOB_RESOURCE_CACHE_REMOTE_USER"));
    }

    public String getRemoteResourceCachePass() {
        return option("resource-cache-remote-pass", getSystemEnv("DM_BOB_RESOURCE_CACHE_REMOTE_PASS"));
    }

    public int getMaxCpuThreads() {
        String maxThreadsOpt = option("max-cpu-threads", null);
        if (maxThreadsOpt == null) {
            return getDefaultMaxCpuThreads();
        }
        int threads = Integer.parseInt(maxThreadsOpt);
        if (threads <= 0) {
            threads = java.lang.Math.max(1, Runtime.getRuntime().availableProcessors() + threads);
        }
        return threads;
    }

    /**
     * Returns half of the threads specified by the user, but no more than half of the available threads.
     * @return half of specified or available threads
     */
    public int getHalfThreads() {
        int halfOfAvailableThreads = Runtime.getRuntime().availableProcessors() / 2;
        return Math.max(Math.min(halfOfAvailableThreads, getMaxCpuThreads() / 2), 1);
    }

    public BobProjectProperties getProjectProperties() {
        return projectProperties;
    }

    /**
     * Convert an absolute path to a path relative to the project root
     * @param path The path to relativize
     * @return Relative path
     */
    public String getPathRelativeToRootDirectory(String path) {
        return Path.of(rootDirectory).relativize(Path.of(path)).toString();
    }

    public void setPublisher(Publisher publisher) {
        this.publisher = publisher;
    }

    public Publisher getPublisher() {
        return this.publisher;
    }

    public ClassLoader getClassLoader() {
        if (classLoader == null)
            classLoader = this.getClass().getClassLoader();
        return classLoader;
    }

    public static IClassScanner getClassLoaderScanner() {
        return scanner;
    }

    public static Class<?> getClass(String className) {
        try {
            return Class.forName(className, true, scanner.getClassLoader());
        } catch (ClassNotFoundException e) {
            return null;
        }
    }

    /**
     * Scan package for builder classes
     * @param scanner class scanner
     * @param pkg package name to be scanned
     */
    public void scan(IClassScanner scanner, String pkg) {
        TimeProfiler.start("scan %s", pkg);
        Set<String> classNames = scanner.scan(pkg);
        doScan(scanner, classNames);
        TimeProfiler.stop();
    }

    private static String getManifestInfo(String attribute) {
        Enumeration resEnum;
        try {
            resEnum = Thread.currentThread().getContextClassLoader().getResources(JarFile.MANIFEST_NAME);
            while (resEnum.hasMoreElements()) {
                try {
                    URL url = (URL) resEnum.nextElement();
                    InputStream is = url.openStream();
                    if (is != null) {
                        Manifest manifest = new Manifest(is);
                        Attributes mainAttribs = manifest.getMainAttributes();
                        String value = mainAttribs.getValue(attribute);
                        if (value != null) {
                            return value;
                        }
                    }
                } catch (Exception e) {
                    // Silently ignore wrong manifests on classpath?
                }
            }
        } catch (IOException e1) {
            // Silently ignore wrong manifests on classpath?
        }
        return null;
    }

    // Builder and plugin discovery must exclude the same unavailable classes in Bob Light.
    public static List<String> filterClassNames(Set<String> classNames) {
        boolean is_bob_light = getManifestInfo("is-bob-light") != null;
        return classNames.stream()
                .filter(className ->
                        // classes with static initializers we don't want to initialize on this stage
                        !className.startsWith("com.dynamo.bob.pipeline.TexcLibrary")
                        && !className.startsWith("com.dynamo.bob.pipeline.Shaderc")
                        && !className.startsWith("com.dynamo.bob.pipeline.ModelImporter")
                        && !className.startsWith("com.dynamo.bob.font.FontRenderer")
                        && !className.startsWith("com.dynamo.bob.font.generated.")
                        && !className.equals("com.dynamo.bob.util.LZ4")
                        // namespaces we don't need to scan
                        && !className.startsWith("com.dynamo.bob.pipeline.antlr")
                        // classes we don't need to bob light
                        && !(is_bob_light && className.startsWith("com.dynamo.bob.pipeline.ExtenderUtil"))
                        && !(is_bob_light && className.startsWith("com.dynamo.bob.bundle.BundleHelper")))
                .toList();
    }

    @SuppressWarnings("unchecked")
    private void doScan(IClassScanner scanner, Set<String> classNames) {
        TimeProfiler.start("doScan");
        for (String className : filterClassNames(classNames)) {
            try {
                TimeProfiler.start(className);
                Class<?> klass = Class.forName(className, true, scanner.getClassLoader());
                BuilderParams builderParams = klass.getAnnotation(BuilderParams.class);
                if (builderParams != null) {
                    for (String inExt : builderParams.inExts()) {
                        extToBuilder.put(StringUtil.toLowerCase(inExt), (Class<? extends Builder>) klass);
                        ResourceUtil.registerMapping(inExt, builderParams.outExt());
                    }
                    Builder.addParamsDigest(klass, this.getOptions(), builderParams);
                    ProtoParams protoParams = klass.getAnnotation(ProtoParams.class);
                    if (protoParams != null) {
                        ProtoBuilder.addMessageClass(builderParams.outExt(), protoParams.messageClass());
                        ProtoBuilder.addProtoDigest(protoParams.messageClass());
                        for (String ext : builderParams.inExts()) {
                            Class<?> inputClass = protoParams.srcClass();
                            if (inputClass != null) {
                                ProtoBuilder.addMessageClass(ext, protoParams.srcClass());
                            }
                        }
                    }
                }

                if (IBundler.class.isAssignableFrom(klass)) {
                    if (!klass.equals(IBundler.class)) {
                        bundlerClasses.add((Class<? extends IBundler>) klass);
                    }
                }

                if (IShaderCompiler.class.isAssignableFrom(klass)) {
                    if (!klass.equals(IShaderCompiler.class)) {
                        shaderCompilerClasses.add((Class<? extends IShaderCompiler>) klass);
                    }
                }

                if (ITextureCompressor.class.isAssignableFrom(klass)) {
                    if (!klass.equals(ITextureCompressor.class)) {
                        textureCompressorClasses.add((Class<? extends ITextureCompressor>) klass);
                    }
                }

                if (IPlugin.class.isAssignableFrom(klass)) {
                    if (!klass.equals(IPlugin.class)) {
                        pluginClasses.add((Class<? extends IPlugin>) klass);
                    }
                }

                guiCustomTypeRegistry.register(klass);
                TimeProfiler.stop();
            } catch (ClassNotFoundException e) {
                TimeProfiler.stop();
                if (!className.contains("$")) {
                    throw new RuntimeException(e);
                }
            } catch (Exception e) {
                throw new RuntimeException(e);
            }
        }
        TimeProfiler.stop(); // Final stop after plugin registration
    }

    private String generateCircularDependencyErrorMessage(String dependency) {
        StringBuilder errorMessage = new StringBuilder("\nCircular dependency detected:\n");

        for (String element : circularDependencyChecker) {
            if (element.equals(dependency)) {
                errorMessage.append("-> ").append(element).append(" (Circular Point)\n");
            } else {
                errorMessage.append(element).append("\n");
            }
        }
        errorMessage.append("-> ").append(dependency).append(" (Circular Point)");

        return errorMessage.toString();
    }

    private Class<? extends Builder> getBuilderFromExtension(String input) {
        String ext = "." + StringUtil.toLowerCase(FilenameUtils.getExtension(input));
        Class<? extends Builder> builderClass = extToBuilder.get(ext);
        return builderClass;
    }

    /**
     * Returns builder class for resource
     * @param input input resource
     * @return class
     */
    public Class<? extends Builder> getBuilderFromExtension(IResource input) {
        return getBuilderFromExtension(input.getPath());
    }

    /**
     * Create task from resource. Typically called from builder
     * that create intermediate output/input-files
     * @param inputResource input resource
     * @return task
     * @throws CompileExceptionError
     */
    public Task createTask(IResource inputResource) throws CompileExceptionError {
        Class<? extends Builder> builderClass = getBuilderFromExtension(inputResource);
        if (builderClass == null) {
            logWarning("No builder for '%s' found", inputResource);
            return null;
        }

        return createTask(inputResource, builderClass);
    }

    /**
     * Create task from resource with explicit builder.
     * Make sure that task is unique.
     * @param inputResource input resource
     * @param builderClass class to build resource with
     * @return task
     * @throws CompileExceptionError
     */
    public Task createTask(IResource inputResource, Class<? extends Builder> builderClass) throws CompileExceptionError {
        // It's possible to build the same resource using different builders
        String key = inputResource.getPath() + " " + builderClass;
        if (!circularDependencyChecker.add(key)) {
            throw new CompileExceptionError(generateCircularDependencyErrorMessage(key), null);
        }
        Task task = tasks.get(key);
        if (task != null) {
            circularDependencyChecker.remove(key);
            return task;
        }
        TimeProfiler.start();
        TimeProfiler.addData("type", "createTask");
        Builder builder;
        try {
            builder = builderClass.getDeclaredConstructor().newInstance();
            builder.setProject(this);
            task = builder.create(inputResource);
            if (task != null) {
                TimeProfiler.addData("output", StringUtil.truncate(task.getOutputsString(), 1000));
                TimeProfiler.addData("name", task.getName());
                tasks.put(key, task);
            }
            circularDependencyChecker.remove(key);
            return task;
        } catch (InvocationTargetException e) {
            Throwable cause = e.getCause();
            if (cause instanceof CompileExceptionError compileException) {
                throw compileException;
            }
            if (cause instanceof Error error) {
                throw error;
            }
            throw new RuntimeException(cause);
        } catch (CompileExceptionError e) {
            // Just pass CompileExceptionError on unmodified
            throw e;
        } catch (Exception e) {
            throw new RuntimeException(e);
        } finally {
            TimeProfiler.stop();
        }
    }

    public Task createGamepadTask(IResource gamepadDbInput, IResource gamepadsInput) throws CompileExceptionError {
        if (gamepadDbInput == null && gamepadsInput == null) {
            throw new CompileExceptionError("Gamepad task requires a .gamepads file or a gamecontrollerdb.txt file.");
        }

        String gamepadDbPath = gamepadDbInput != null ? gamepadDbInput.getPath() : "";
        String gamepadsPath = gamepadsInput != null ? gamepadsInput.getPath() : "";
        String key = gamepadDbPath + " " + gamepadsPath + " " + GamepadBuilder.class;
        if (!circularDependencyChecker.add(key)) {
            throw new CompileExceptionError(generateCircularDependencyErrorMessage(key), null);
        }

        Task task = tasks.get(key);
        if (task != null) {
            circularDependencyChecker.remove(key);
            return task;
        }

        TimeProfiler.start();
        TimeProfiler.addData("type", "createGamepadTask");
        GamepadBuilder builder;
        try {
            builder = new GamepadBuilder();
            builder.setProject(this);
            Task.TaskBuilder taskBuilder = Task.newBuilder(builder)
                        .setName(builder.getParams().name());
            if (gamepadDbInput != null) {
                taskBuilder.addInput(gamepadDbInput);
            }
            if (gamepadsInput != null) {
                taskBuilder.addInput(gamepadsInput);
            }
            IResource outputAnchor = gamepadsInput != null ? gamepadsInput : gamepadDbInput;
            task = taskBuilder
                        .addOutput(outputAnchor.changeExt(builder.getParams().outExt()))
                        .build();
            if (task != null) {
                TimeProfiler.addData("output", StringUtil.truncate(task.getOutputsString(), 1000));
                TimeProfiler.addData("name", task.getName());
                tasks.put(key, task);
            }
            circularDependencyChecker.remove(key);
            return task;
        } catch (Exception e) {
            throw new RuntimeException(e);
        } finally {
            TimeProfiler.stop();
        }
    }

    private GameProjectBuilder gameProjectBuilder;

    private void createTasks() throws CompileExceptionError {
        gameProjectBuilder = null;
        circularDependencyChecker = new LinkedHashSet<>();
        tasks = new HashMap<String, Task>();
        boolean defaultInputs = inputs == null || inputs.isEmpty();
        if (!defaultInputs && hasOption("package")) {
            throw new CompileExceptionError("--package cannot be combined with --build-input or --build-input-file");
        }
        for (String input : defaultInputs ? List.of("/game.project") : inputs) {
            Task task = createTask(getResource(input));
            if (task != null && task.getBuilder() instanceof GameProjectBuilder builder) {
                gameProjectBuilder = builder;
            }
        }
    }

    /** Effective compiler options recorded with the graph, using the builders' existing signature declarations. */
    public Map<String, String> getCompilationOptions() throws CompileExceptionError {
        Map<String, String> result = new java.util.TreeMap<>();
        for (Class<? extends Builder> builder : extToBuilder.values()) {
            BuilderParams params = builder.getAnnotation(BuilderParams.class);
            for (String name : params.paramsForSignature()) {
                if (hasOption(name)) {
                    result.put(name, option(name, ""));
                }
            }
        }
        result.put("platform", getPlatform().getPair());
        result.put("architectures", option("architectures", ""));
        result.put("variant", option("variant", Bob.VARIANT_RELEASE));
        result.put("experimental-path-minification", Boolean.toString(hasOption("experimental-path-minification")));
        return result;
    }

    private void logWarning(String fmt, Object... args) {
        System.err.printf((fmt) + "%n", args);
    }

    private void logInfo(String fmt, Object... args) {
        System.out.printf((fmt) + "%n", args);
    }

    private volatile IProgress buildProgress;

    public boolean isBuildCanceled() {
        return buildProgress != null && buildProgress.isCanceled();
    }

    public void createPublisher() throws CompileExceptionError {
        boolean shouldPublish = com.dynamo.bob.archive.packages.PackageBuilder.splitPackages(this)
                && (!hasOption("package") || Arrays.stream(option("package", "").split(",")).anyMatch(name -> !name.equals("base")));
        boolean manifestMode = !com.dynamo.bob.archive.packages.PackageBuilder.manifestPath(this).isEmpty();
        try {
            String settingsPath = this.getProjectProperties().getStringValue("liveupdate", "settings", "/liveupdate.settings"); // if no value set use old hardcoded path (backward compatability)
            if (manifestMode) {
                this.publisher = new NullPublisher(new PublisherSettings());
                return;
            }
            IResource publisherSettings = this.fileSystem.get(settingsPath);
            if (!publisherSettings.exists()) {
                if (shouldPublish) {
                    IResource gameProject = getGameProjectResource();
                    throw new CompileExceptionError(gameProject, 0, "There is no liveupdate.settings file specified in game.project or the file is missing from disk.");
                } else {
                    this.publisher = new NullPublisher(new PublisherSettings());
                }
            } else {
                PublisherSettings settings = PublisherSettings.load(publisherSettings);
                if (shouldPublish) {
                    if (PublisherSettings.PublishMode.Zip.equals(settings.getMode())) {
                        this.publisher = new ZipPublisher(this, getRootDirectory(), settings);
                    } else if (PublisherSettings.PublishMode.Folder.equals(settings.getMode())) {
                        this.publisher = new FolderPublisher(getRootDirectory(), settings);
                    } else {
                        throw new CompileExceptionError("The publisher specified is not supported", null);
                    }
                } else {
                    this.publisher = new NullPublisher(settings);
                }
            }
        } catch (CompileExceptionError e) {
            throw e;
        } catch (Throwable e) {
            throw new CompileExceptionError(null, 0, e.getMessage(), e);
        }
    }

    public void clearProjectProperties() {
        projectProperties = new BobProjectProperties();
    }

    private static void loadPropertiesData(BobProjectProperties properties, byte[] data, Boolean isMeta, String filepath) throws IOException {
        ByteArrayInputStream is = new ByteArrayInputStream(data);
        try {
            properties.load(is, isMeta);
        } catch (ParseException e) {
            throw new IOException("Could not parse: " + filepath);
        }
    }

    private static void loadPropertiesFile(BobProjectProperties properties, String filepath, Boolean isMeta) throws IOException {
        Path pathHandle = Paths.get(filepath);
        if (!Files.exists(pathHandle) || !pathHandle.toFile().isFile())
            throw new IOException(filepath + " is not a file");
        loadPropertiesData(properties, Files.readAllBytes(pathHandle), isMeta, filepath);
    }

    // Loads the properties from a game project settings file
    // Also adds any properties specified with the "--settings" flag
    public static BobProjectProperties loadProperties(Project project, IResource projectFile, List<String> settingsFiles, boolean scanProjectPropertyFiles) throws IOException {
        boolean hasProjectFile = projectFile.exists();
        if (!hasProjectFile && settingsFiles.isEmpty()) {
            throw new IOException(String.format("Project file not found: %s", projectFile.getAbsPath()));
        }

        BobProjectProperties properties = new BobProjectProperties();
        try {
            // load meta.properties embeded in bob.jar
            properties.loadDefaultMetaFile();
            properties.cleanupEmptyProperties();
            if (scanProjectPropertyFiles) {
                // load property files from the project (including extensions)
                List<String> resourcePaths = new ArrayList<>();
                project.findResourcePaths("", resourcePaths);
                String propertiesSuffix = "/" + BobProjectProperties.PROPERTIES_FILE;
                for (String resourcePath : resourcePaths) {
                    if (resourcePath.equals(BobProjectProperties.PROPERTIES_FILE)
                            || resourcePath.endsWith(propertiesSuffix)) {
                        IResource resource = project.getResource(resourcePath);
                        if (resource.exists()) {
                            // resources from extensions in ZIP files can't be read as files, but getContent() works fine
                            loadPropertiesData(properties, resource.getContent(), true, resource.getPath());
                        }
                    }
                }
            }
            // load property file from the project
            IResource gameProjectProperties = projectFile.getResource(BobProjectProperties.PROPERTIES_PROJECT_FILE);
            if (gameProjectProperties.exists()) {
                loadPropertiesFile(properties, gameProjectProperties.getAbsPath(), true);
            }
            if (hasProjectFile) {
                Project.loadPropertiesFile(properties, projectFile.getAbsPath(), false);
            }
        } catch (ParseException e) {
            throw new IOException("Could not parse: " + projectFile.getAbsPath());
        }
        // load settings file specified in `--settings` for bob.jar
        for (String filepath : settingsFiles) {
            Project.loadPropertiesFile(properties, filepath, false);
        }

        return properties;
    }

    public void loadProjectFile(boolean scanProjectPropertyFiles) throws IOException {
        IResource gameProject = getGameProjectResource();
        // Explicit build inputs can use --settings without a root game.project.
        if (gameProject.exists() || (!inputs.isEmpty() && !propertyFiles.isEmpty())) {
            projectProperties = Project.loadProperties(this, gameProject, this.getPropertyFiles(), scanProjectPropertyFiles);
        }
    }

    // External API. See https://github.com/defold/extension-prometheus
    public void loadProjectFile() throws IOException {
        loadProjectFile(true);
    }

    public void addBuildServerHeader(String header) {
        buildServerHeaders.add(header);
    }

    private String getBuildServerUrl() {
        String defaultServerUrl = "https://build-stage.defold.com";
        if ("stable".equals(EngineVersion.channel)) {
            defaultServerUrl = "https://build.defold.com";
        }
        return option("build-server", defaultServerUrl);
    }

    public void addPropertyFile(String propertyFile) {
        propertyFiles.add(propertyFile);
    }

    public void addEngineBuildDir(String dirpath) {
        engineBuildDirs.add(dirpath);
    }

    // Returns the command line specified property files
    public List<String> getPropertyFiles() {
        return propertyFiles;
    }

    public List<IResource> getPropertyFilesAsResources() {
        List<IResource> resources = new ArrayList<>();
        for (String propertyFile : propertyFiles) {
            Path path = Paths.get(propertyFile);
            if (!path.isAbsolute()) {
                Path rootDir = Paths.get(getRootDirectory()).normalize().toAbsolutePath();
                Path settingsFile = path.normalize().toAbsolutePath();
                Path relativePath = rootDir.relativize(settingsFile);
                resources.add(fileSystem.get(relativePath.toString()));
            } else {
                resources.add(fileSystem.get(projectRelativeSettingsPaths.getOrDefault(propertyFile, path.getFileName().toString())));
            }
        }
        return resources;
    }

    /**
     * Build the project
     * @param progress
     * @return list of {@link TaskResult}. Only executed nodes are part of the list.
     * @throws IOException
     * @throws CompileExceptionError
     */
    public List<TaskResult> build(IProgress progress, String... commands) throws IOException, CompileExceptionError, MultipleCompileException {
        boolean locked = false;
        try (progress) {
            do {
                BundleHelper.throwIfCanceled(progress);
                locked = buildLock.tryLock(100, TimeUnit.MILLISECONDS);
            } while (!locked);
            BundleHelper.throwIfCanceled(progress);
            buildProgress = progress;
            if (gltfMountPoint != null) {
                gltfMountPoint.beginBuild();
            }
            if (Arrays.asList(commands).contains("bundle")) {
                File bundleDir = getBundleOutputDirectory();
                validateBundleOutputDirectory(bundleDir);
            }
            TimeProfiler.start("loadProjectFile");
            loadProjectFile(true);
            TimeProfiler.stop();

            String title = projectProperties.getStringValue("project", "title");
            if (title != null && title.isEmpty()) {
                throw new Exception("`project.title` in `game.project` must be non-empty.");
            }
            if (!projectProperties.getStringValue("archive", "manifest", "").isBlank()
                    && !projectProperties.getStringValue("liveupdate", "settings", "").isBlank()
                    && !projectProperties.isDefault("liveupdate", "settings")) {
                throw new CompileExceptionError(getGameProjectResource(), 0,
                        "archive.manifest and liveupdate.settings cannot both be set. Clear one of these settings in game.project.");
            }
            return doBuild(progress, commands);
        } catch (CompileExceptionError e) {

            String s = Bob.logExceptionToString(MultipleCompileException.Info.SEVERITY_ERROR, e.getResource(), e.getLineNumber(), e.toString());
            if (s.contains("NullPointerException")) {
                e.printStackTrace(System.err); // E.g. when we happen to do something bad when handling exceptions
            }

            System.err.println(s);
            // Pass on unmodified
            throw e;
        } catch (MultipleCompileException e) {
            // Pass on unmodified
            throw e;
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            throw new java.io.InterruptedIOException("Build cancelled while waiting for another Bob build");
        } catch (Throwable e) {
            throw new CompileExceptionError(null, 0, e.getMessage(), e);
        } finally {
            if (locked) {
                if (gltfMountPoint != null) {
                    gltfMountPoint.endBuild();
                }
                buildProgress = null;
                buildLock.unlock();
            }
        }
    }

    /// Mounts all the mount point associated with the project.
    /// @param resourceScanner scanner to use for finding resources in the java class path
    /// @throws CompileExceptionError when there are no cached dependencies
    public void mount(IResourceScanner resourceScanner) throws IOException, CompileExceptionError {
        mount(resourceScanner, Library.cached(libUrls, Paths.get(getLibPath())));
    }

    public void mount(IResourceScanner resourceScanner, List<Library.Result> dependencies) throws IOException, CompileExceptionError {
        discardPipelinePlugins();
        this.resourceWalker.clearCaches();
        this.fileSystem.clearMountPoints();
        this.fileSystem.addMountPoint(new ClassLoaderMountPoint(this.fileSystem, "builtins/**", resourceScanner));

        // External settings directories can supply manifests and other shared project resources.
        Path projectRoot = new File(getRootDirectory()).getCanonicalFile().toPath();
        Set<Path> settingsDirectories = new HashSet<>();
        projectRelativeSettingsPaths.clear();
        for (String propertyFile : propertyFiles) {
            File settings = new File(propertyFile);
            if (!settings.isAbsolute() || settings.getParentFile() == null) {
                continue;
            }
            Path directory = settings.getParentFile().getCanonicalFile().toPath();
            if (directory.startsWith(projectRoot)) {
                projectRelativeSettingsPaths.put(propertyFile, projectRoot.relativize(directory.resolve(settings.getName())).toString());
            } else if (settingsDirectories.add(directory)) {
                DefaultFileSystem disk = new DefaultFileSystem();
                disk.setRootDirectory(directory.toString());
                fileSystem.addMountPoint(new FileSystemMountPoint(fileSystem, disk));
            }
        }

        Path libPath = Paths.get(getLibPath());
        if (!libUrls.isEmpty() && !Files.isDirectory(libPath)) {
            throw new CompileExceptionError("Missing libraries folder. You need to run the 'resolve' command first!");
        }
        for (var dependency : dependencies) {
            var archive = dependency.archive();
            var file = archive == null ? null : archive.path().toFile();
            if (file != null && file.exists()) {
                this.fileSystem.addMountPoint(new ZipMountPoint(this.fileSystem, archive));
            }
        }

        gltfMountPoint = new GltfMountPoint(fileSystem);
        fileSystem.addMountPoint(gltfMountPoint);

        var problematicResults = dependencies.stream().filter(x -> x.problem() != null).toList();
        if (!problematicResults.isEmpty()) {
            logWarning("There are some problems with the libraries, using the resolve command to fetch them might help.");
            problematicResults.forEach(result -> logWarning("- %s", libraryResultMessage(result)));
        }
    }

    /**
     * Match resource name by resource list. Comparison is case-insensitive and stripped by resource path and extension.
     * @param resource resource
     * @param resourceList list of resources to match to resource
     * @return matching resource in resource list, or null.
     */
    private IResource getMatchingResourceByName(IResource resource, List<IResource> resourceList) {
        String resourceName = FilenameUtils.removeExtension(FilenameUtils.getBaseName(resource.toString())).toLowerCase();
        for (IResource input : resourceList) {
            if (FilenameUtils.removeExtension(FilenameUtils.getBaseName(input.toString())).toLowerCase().equals(resourceName)) {
                return input;
            }
        }
        return null;
    }

    /**
     * Get the conflicting output resource given two list of input resources.
     * If no direct resource can be determined, try finding a matching resource by name in either input resource list.
     * Finally, failing that, resort to the first resource in primary input resource list.
     * @param output output resource
     * @param inputs1 primary resource list of input resource filenames
     * @param inputs2 secondary resource list of input resource filenames
     * @return conflicting resource
     */
    private IResource getConflictingResource(IResource output, List<IResource> inputs1, List<IResource> inputs2) {
        if (inputs1.size() == 1) {
            return inputs1.get(0);
        } else if (inputs2.size() == 1) {
            return inputs2.get(0);
        }
        IResource resource = getMatchingResourceByName(output, inputs1);
        if (resource != null) {
            return resource;
        }
        resource = getMatchingResourceByName(output, inputs2);
        if (resource != null) {
            return resource;
        }
        return inputs1.get(0);
    }

    /**
     * Validate there are no conflicting input resources for any given output
     * resource. If a non-generated output resource exists more than once in the list of
     * build output tasks, there is a conflict.
     * @throws CompileExceptionError
     */
    private void validateBuildResourceMapping() throws CompileExceptionError {
        // Minification removes the filename marker that identifies shared generated outputs.
        Set<String> generatedOutputs = new HashSet<>();
        for (var entry : hashToResource.entrySet()) {
            String outExt = ResourceUtil.getOutputExt("." + entry.getKey());
            for (IResource resource : entry.getValue().values()) {
                generatedOutputs.add(resource.changeExt(outExt).getPath());
            }
        }

        Map<String, List<IResource>> build_map = new HashMap<String, List<IResource>>();
        for (Task t : this.getTasks()) {
            List<IResource> inputs = t.getInputs();
            List<IResource> outputs = t.getOutputs();
            for (IResource output : outputs) {
                String outStr = output.toString();
                boolean isGenerated = outStr.contains("_generated_") || generatedOutputs.contains(outStr);
                if (build_map.containsKey(outStr) && !isGenerated) {
                    List<IResource> inputsStored = build_map.get(outStr);
                    String errMsg = "Conflicting output resource '" + outStr + "' generated by the following input files: " + inputs.toString() + " <-> " + inputsStored.toString();
                    IResource errRes = getConflictingResource(output, inputs, inputsStored);
                    throw new CompileExceptionError(errRes, 0, errMsg);
                }
                build_map.put(outStr, inputs);
            }
        }
    }

    private Class<? extends IBundler> getBundlerClass(Platform platform) {
        for (Class<? extends IBundler> klass : bundlerClasses) {
            BundlerParams bundlerParams = klass.getAnnotation(BundlerParams.class);
            if (bundlerParams == null) {
                logWarning("Bundler class '%s' has no BundlerParams", klass.getName());
                continue;
            }
            for (String supportedPlatform : bundlerParams.platforms()) {
                if (platform.matchesPair(supportedPlatform))
                    return klass;
            }
        }
        return null;
    }

    public IBundler createBundler(Platform platform) throws CompileExceptionError {
        Class<? extends IBundler> bundlerClass = getBundlerClass(platform);
        if (bundlerClass == null) {
            throw new CompileExceptionError(null, -1, String.format("No bundler registered for platform %s", platform.getPair()));
        }

        try {
            return bundlerClass.getDeclaredConstructor().newInstance();
        } catch (Exception e) {
            throw new RuntimeException(e);
        }
    }

    private void bundle(IProgress progress) throws IOException, CompileExceptionError {
        try (progress) {
            progress.message(IProgress.Message.Bundling.INSTANCE);
            boolean includeBase = !hasOption("package") || Arrays.asList(option("package", "").split(",")).contains("base");
            if (includeBase) {
                com.dynamo.bob.archive.packages.PackageWriter.validateApplicationOutputs(this);
            }
            boolean includeArchive = BundleHelper.isArchiveIncluded(this);
            byte[] minifiedPaths = null;
            if (includeArchive) {
                createPublisher();
                BuildGraph graph = BuildGraph.load(this);
                if (includeBase && ResourceUtil.isMinificationEnabled()) {
                    IResource buildGraph = BuildGraph.resource(this);
                    minifiedPaths = MinifyPathCollector.readAndValidate(getMinifiedPathsResource(), buildGraph);
                    if (minifiedPaths == null) {
                        minifiedPaths = MinifyPathCollector.toJson(graph.minifiedPaths(),
                                Map.of(FilenameUtils.getName(buildGraph.getPath()), buildGraph.getContent()));
                    }
                }
                graph.validateConfiguration(this);
                outputs.clear();
                outputs.putAll(graph.outputFlags(this));
                if (!GameProjectBuilder.bundle(this, graph)) {
                    return;
                }
            } else if (hasOption("package")
                    && !new com.dynamo.bob.archive.packages.PackageBuilder(this).selectedPackages(this).contains("base")) {
                return;
            }

            Platform platform = getPlatform();
            IBundler bundler = createBundler(platform);

            File bundleDir = getBundleOutputDirectory();
            BundleHelper.throwIfCanceled(progress);
            bundleDir.mkdirs();
            bundler.bundleApplication(this, platform, bundleDir, progress);
            String defoldSdk = this.option("defoldsdk", EngineVersion.sha1);
            BuildInputDataCollector.saveDataAsJson(getRootDirectory(), bundleDir, defoldSdk, new File(getLibPath(), DependencyMetadata.DATA_FILE_NAME));
            if (includeArchive) {
                File minifiedPathsFile = new File(bundleDir, MinifyPathCollector.DATA_FILE_NAME);
                if (minifiedPaths != null) {
                    FileUtils.writeByteArrayToFile(minifiedPathsFile, minifiedPaths);
                } else {
                    Files.deleteIfExists(minifiedPathsFile.toPath());
                }
            }
        }
    }

    private IResource getMinifiedPathsResource() {
        return fileSystem.get(FilenameUtils.concat(buildDirectory, MinifyPathCollector.DATA_FILE_NAME));
    }

    /** Returns the application bundle root selected by the command line, or the build directory by default. */
    public File getBundleOutputDirectory() throws CompileExceptionError {
        String bundleOutput = option("bundle-output", null);
        File bundleDir = null;
        if (bundleOutput != null) {
            bundleDir = new File(bundleOutput);
        } else {
            bundleDir = new File(FilenameUtils.concat(getRootDirectory(), getBuildDirectory()));
        }
        return bundleDir;
    }

    private void validateBundleOutputDirectory(File bundleDir) throws IOException, CompileExceptionError {
        File buildDir = new File(FilenameUtils.concat(getRootDirectory(), "build"));
        File buildOutputDir = new File(FilenameUtils.concat(getRootDirectory(), getBuildDirectory()));
        Path bundlePath = bundleDir.getCanonicalFile().toPath();
        Path buildPath = buildDir.getCanonicalFile().toPath();
        Path buildOutputPath = buildOutputDir.getCanonicalFile().toPath();
        // We prohibit to bundle into `project/build` folder but allow to do it into `project/build/default*` folder
        // as this folder used by default and for HTML5 bundle in the editor
        if (bundlePath.startsWith(buildPath) && !bundlePath.startsWith(buildOutputPath)) {
            throw new CompileExceptionError("Folder '" + buildDir + "' in the project folder can't be used for bundling as this folder is reserved for Defold build system.");
        }
    }

    public void registerTextureCompressors() {
        for (Class<? extends ITextureCompressor> klass : textureCompressorClasses) {
            try {
                TextureCompression.registerCompressor(klass.getDeclaredConstructor().newInstance());
            } catch (Exception e) {
                throw new RuntimeException(e);
            }
        }
        textureCompressorClasses.clear();
    }

    private Class<? extends IShaderCompiler> getShaderCompilerClass(Platform platform) {
        for (Class<? extends IShaderCompiler> klass : shaderCompilerClasses) {
            BundlerParams bundlerParams = klass.getAnnotation(BundlerParams.class);
            if (bundlerParams == null) {
                continue;
            }
            for (String supportedPlatform : bundlerParams.platforms()) {
                if (platform.matchesPair(supportedPlatform))
                    return klass;
            }
        }
        return null;
    }

    public IShaderCompiler getShaderCompiler(Platform platform) throws CompileExceptionError {
        // Look for a shader compiler plugin for this platform
        Class<? extends IShaderCompiler> shaderCompilerClass = getShaderCompilerClass(platform);
        if (shaderCompilerClass != null) {
            try {
                return shaderCompilerClass.getDeclaredConstructor().newInstance();
            } catch (Exception e) {
                throw new RuntimeException(e);
            }
        }

        // If not found, try to get a built-in shader compiler for this platform
        return new ShaderCompilers.CommonShaderCompiler(platform);
    }

    private boolean anyFailing(Collection<TaskResult> results) {
        for (TaskResult taskResult : results) {
            if (!taskResult.isOk()) {
                return true;
            }
        }

        return false;
    }

    String[] resolveArchitectures(Platform platform) throws CompileExceptionError {
        String option = option("architectures", null);
        String[] pairs = option == null ? platform.getDefaultArchitectures() : option.split(",", -1);
        List<String> supported = Arrays.asList(platform.getSupportedArchitectures());
        Set<String> selected = new LinkedHashSet<>();
        for (String pair : pairs) {
            if (!supported.contains(pair)) {
                throw new CompileExceptionError("Invalid architecture '" + pair + "' for " + platform.getPair()
                        + ". Available architectures: " + String.join(", ", supported));
            }
            selected.add(pair);
        }
        return selected.toArray(String[]::new);
    }

    public List<Platform> getArchitectures() throws CompileExceptionError {
        List<Platform> targets = new ArrayList<>();
        for (String pair : resolveArchitectures(getPlatform())) {
            targets.add(getPlatform(pair));
        }
        return targets;
    }

    /** List all built-in targets and the targets registered by this project's plugins. */
    public List<Platform> getPlatforms() {
        List<Platform> platforms = new ArrayList<>(Arrays.asList(Platform.values()));
        platforms.addAll(pluginPlatforms.values());
        return platforms;
    }

    /** Resolve a built-in or plugin-provided architecture-platform pair in this project. */
    public Platform getPlatform(String pair) throws CompileExceptionError {
        Platform platform = pluginPlatforms.get(pair);
        if (platform == null) {
            platform = Platform.get(pair);
        }
        if (platform == null) {
            throw new CompileExceptionError("Platform " + pair + " not supported");
        }
        return platform;
    }

    // Reserve legacy command-line names so the same pair cannot select two different platforms.
    private static final Map<String, Platform> DEPRECATED_PLATFORMS = Map.of(
            "x86_64-darwin", Platform.X86_64MacOS,
            "arm64-darwin", Platform.Arm64Ios);

    public Platform getPlatform() throws CompileExceptionError {
        String pair = option("platform", null);
        if (pair == null) {
            return Platform.getHostPlatform();
        }
        Platform replacement = DEPRECATED_PLATFORMS.get(pair);
        if (replacement != null) {
            System.out.printf("Platform name %s is deprecated. Please use '%s' instead%n", pair, replacement.getPair());
            return replacement;
        }
        return getPlatform(pair);
    }

    public String[] getPlatformStrings() throws CompileExceptionError {
        Platform p = getPlatform();
        if (pluginPlatforms.containsKey(p.getPair())) {
            return resolveArchitectures(p);
        }
        String[] platformStrings;
        if (p == Platform.Arm64Ios || p == Platform.WasmWeb || p == Platform.WasmPthreadWeb || p == Platform.Armv7Android || p == Platform.Arm64Android) {
            // Here we'll get a list of all associated architectures (armv7, arm64) and build them at the same time
            platformStrings = p.getSupportedArchitectures();
        } else {
            platformStrings = new String[1];
            platformStrings[0] = p.getPair();
        }
        return platformStrings;
    }

    public void buildEnginePlatform(File buildDir, File cacheDir, Map<String, String> appmanifestOptions, Platform platform) throws IOException, CompileExceptionError, MultipleCompileException {
        buildEnginePlatform(buildDir, cacheDir, appmanifestOptions, platform, Progress.discarding());
    }

    public void buildEnginePlatform(File buildDir, File cacheDir, Map<String, String> appmanifestOptions, Platform platform, IProgress progress) throws IOException, CompileExceptionError, MultipleCompileException {

        // Get SHA1 and create log file
        final String sdkVersion = this.option("defoldsdk", EngineVersion.sha1);

        final String variant = appmanifestOptions.get("baseVariant");

        BundleHelper helper = new BundleHelper(this, platform, buildDir, variant, null);

        List<ExtenderResource> allSource = ExtenderUtil.getExtensionSources(this, platform, appmanifestOptions);

        allSource.addAll(helper.writeExtensionResources(platform));

        // Replace the unresolved manifests with the resolved ones
        List<ExtenderResource> resolvedManifests = helper.writeManifestFiles(platform, helper.getTargetManifestDir(platform));
        for (ExtenderResource manifest : resolvedManifests) {
            ExtenderResource src = null;
            for (ExtenderResource s : allSource) {
                if (s.getPath().equals(manifest.getPath())) {
                    src = s;
                    break;
                }
            }
            if (src != null) {
                allSource.remove(src);
            }
            allSource.add(manifest);
        }

        boolean debugUploadZip = this.hasOption("debug-ne-upload");

        if (debugUploadZip) {
            File debugZip = new File(buildDir.getParent(), "upload.zip");
            try (ZipOutputStream zipOut = new ZipOutputStream(Files.newOutputStream(debugZip.toPath()))) {
                ExtenderUtil.writeResourcesToZip(allSource, zipOut);
                System.out.printf("Wrote debug upload zip file to: %s", debugZip);
            } catch (Exception e) {
                throw new CompileExceptionError(String.format("Failed to write debug zip file to %s", debugZip), e);
            }
        }

        // Located in the same place as the log file in the unpacked successful build
        File logFile = new File(buildDir, "log.txt");
        String serverURL = getBuildServerUrl();

        try {
            ExtenderClient extender = new ExtenderClient(serverURL, cacheDir);
            extender.setHeaders(buildServerHeaders);

            String buildPlatform = platform.getExtenderPair();
            File zip = BundleHelper.buildEngineRemote(this, extender, buildPlatform, sdkVersion, allSource, logFile, progress);

            cleanEngine(platform, buildDir);

            BundleHelper.unzip(Files.newInputStream(zip.toPath()), buildDir.toPath());
        } catch (ConnectException e) {
            throw new CompileExceptionError(String.format("Failed to connect to %s: %s", serverURL, e.getMessage()), e);
        } catch (ExtenderClientException e) {
            throw new CompileExceptionError(String.format("Failed to build engine: %s", e.getMessage()), e);
        }
    }

    public void buildLibraryPlatform(File buildDir, File cacheDir, Map<String, String> appmanifestOptions, Platform platform) throws IOException, CompileExceptionError, MultipleCompileException {
        buildLibraryPlatform(buildDir, cacheDir, appmanifestOptions, platform, Progress.discarding());
    }

    public void buildLibraryPlatform(File buildDir, File cacheDir, Map<String, String> appmanifestOptions, Platform platform, IProgress progress) throws IOException, CompileExceptionError, MultipleCompileException {

        // Get SHA1 and create log file
        final String sdkVersion = this.option("defoldsdk", EngineVersion.sha1);

        final String libraryName = this.option("ne-output-name", "default");

        final String variant = appmanifestOptions.get("baseVariant");

        // Located in the same place as the log file in the unpacked successful build
        File logFile = new File(buildDir, "log.txt");
        String serverURL = getBuildServerUrl();

        //platforms /armv7-ios /context /flags
        Map<String, Object> compilerOptions = new HashMap<>();
        String DEFINES = getSystemEnv("DEFINES");
        if (DEFINES != null) {
            List<String> values = Arrays.asList(DEFINES.split(" "));
            compilerOptions.put("defines", values);
        }
        String CXXFLAGS = getSystemEnv("CXXFLAGS");
        if (CXXFLAGS != null) {
            List<String> values = Arrays.asList(CXXFLAGS.split(" "));
            compilerOptions.put("flags", values);
        }
        String INCLUDES = getSystemEnv("INCLUDES");
        if (INCLUDES != null) {
            List<String> values = Arrays.asList(INCLUDES.split(" "));
            compilerOptions.put("includes", values);
        }

        for (String path : engineBuildDirs) {
            File dir = new File(path);
            if (!dir.isDirectory()) {
                throw new IOException(String.format("'%s' is not a directory!", path));
            }
        }

        List<ExtenderResource> allSource = ExtenderUtil.getLibrarySources(this, platform, appmanifestOptions, compilerOptions, libraryName, engineBuildDirs);

        boolean debugUploadZip = this.hasOption("debug-ne-upload");
        if (debugUploadZip) {
            File debugZip = new File(buildDir.getParent(), "upload.zip");
            ZipOutputStream zipOut = null;
            try {
                zipOut = new ZipOutputStream(new FileOutputStream(debugZip));
                ExtenderUtil.writeResourcesToZip(allSource, zipOut);
                System.out.printf("Wrote debug upload zip file to: %s", debugZip);
            } catch (Exception e) {
                throw new CompileExceptionError(String.format("Failed to write debug zip file to %s", debugZip), e);
            } finally {
                zipOut.close();
            }
        }

        try {
            ExtenderClient extender = new ExtenderClient(serverURL, cacheDir);
            extender.setHeaders(buildServerHeaders);

            String buildPlatform = platform.getExtenderPair();
            File zip = BundleHelper.buildEngineRemote(this, extender, buildPlatform, sdkVersion, allSource, logFile, progress);

            BundleHelper.unzip(new FileInputStream(zip), buildDir.toPath());
        } catch (ConnectException e) {
            throw new CompileExceptionError(String.format("Failed to connect to %s: %s", serverURL, e.getMessage()), e);
        } catch (ExtenderClientException e) {
            throw new CompileExceptionError(String.format("Failed to build engine: %s", e.getMessage()), e);
        }
    }

    public void buildEngine(IProgress progress, String[] architectures, Map<String, String> appmanifestOptions) throws CompileExceptionError, MultipleCompileException {
        try (progress) {
            // Store the build one level above the content build since that folder gets removed during a distclean
            String internalDir = FilenameUtils.concat(rootDirectory, ".internal");
            File cacheDir = new File(FilenameUtils.concat(internalDir, "cache"));
            cacheDir.mkdirs();

            var split = progress.split(architectures.length);

            // Build all skews of platform
            String outputDir = getBinaryOutputDirectory();

            ExecutorService buildEngineExecutor = Executors.newFixedThreadPool(architectures.length);
            List<Future<?>> buildEngineFutures = new ArrayList<>();

            for (String architecture : architectures) {
                Platform platform = getPlatform(architecture);
                String buildPlatform = platform.getExtenderPair();
                File buildDir = new File(FilenameUtils.concat(outputDir, buildPlatform));
                buildDir.mkdirs();
                buildEngineFutures.add(buildEngineExecutor.submit(() -> {
                    try (var architectureProgress = split.subtask()) {
                        TimeProfiler.start("Build Remote Engine %s", platform.toString());
                        TimeProfiler.addData("withSymbols", appmanifestOptions.get("baseVariant"));
                        TimeProfiler.addData("variant", appmanifestOptions.get("withSymbols"));
                        try {
                            if (shouldBuildArtifact("library")) {
                                buildLibraryPlatform(buildDir, cacheDir, appmanifestOptions, platform, architectureProgress);
                            } else {
                                buildEnginePlatform(buildDir, cacheDir, appmanifestOptions, platform, architectureProgress);
                            }
                        } catch (Throwable e) {
                            throw new RuntimeException(e);
                        } finally {
                            TimeProfiler.stop();
                        }
                    }
                }));
            }

            for (Future<?> future : buildEngineFutures) {
                try {
                    future.get();
                } catch (Exception e) {
                    Throwable cause = e.getCause();
                    if (cause.getCause() instanceof CompileExceptionError) {
                        throw (CompileExceptionError) cause.getCause();
                    } else if (cause.getCause() instanceof MultipleCompileException) {
                        throw (MultipleCompileException) cause.getCause();
                    } else {
                        throw new RuntimeException(e);
                    }
                }
            }
            buildEngineExecutor.shutdown();
        }
    }

    private static boolean deleteDirectory(File directoryToBeDeleted) {
        File[] allContents = directoryToBeDeleted.listFiles();
        if (allContents != null) {
            for (File file : allContents) {
                deleteDirectory(file);
            }
        }
        return directoryToBeDeleted.delete();
    }

    private void cleanEngine(Platform platform, File dir) throws IOException, CompileExceptionError {
        if (!dir.exists()) {
            return;
        }

        // Check for at least a previous built engine before triggering a recursive delete
        List<String> defaultNames = platform.formatBinaryName("dmengine");
        for (String defaultName : defaultNames) {
            File exe = new File(FilenameUtils.concat(dir.getAbsolutePath(), defaultName));
            if (exe.exists()) {
                Project.deleteDirectory(dir);
                break;
            }
        }
    }

    private void cleanEngines(IProgress progress, String[] platformStrings) throws IOException, CompileExceptionError {
        try (progress) {
            progress.message(IProgress.Message.CleaningEngine.INSTANCE);
            var split = progress.split(platformStrings.length);

            String outputDir = getBinaryOutputDirectory();
            for (String platformString : platformStrings) {
                Platform platform = getPlatform(platformString);
                cleanEngine(platform, new File(outputDir, platform.getExtenderPair()));
                split.worked();
            }
        }
    }

    static void addToPath(String variable, String path) {
        String newPath = null;

        // Check if variable is set externally.
        if (System.getProperty(variable) != null) {
            newPath = System.getProperty(variable);
        }

        if (newPath == null) {
            // Set path where the shared library is found.
            newPath = path;
        } else {
            // Append path where the shared library is found.
            newPath += File.pathSeparator + path;
        }

        // Set the concatenated jna.library path
        System.setProperty(variable, newPath);
        logger.info("Set %s to '%s'", variable, newPath);
    }

    /**
     * Load platform providers after mounting dependencies, before resolving options.
     * The builder scan must wait for the final options used by builder digests.
     */
    public void registerPipelinePlugins() throws CompileExceptionError {
        if (pipelineScanner != null) {
            discardPipelinePlugins();
            resourceWalker.clearCaches();
        }
        TimeProfiler.start("registerPipelinePlugins");
        pipelineScanner = new ClassLoaderScanner(getClassLoader());
        try {
            addPipelinePlugins(pipelineScanner);
            pluginPlatforms = loadPlatforms(pipelineScanner.getClassLoader());
        } catch (CompileExceptionError | RuntimeException e) {
            discardPipelinePlugins();
            throw e;
        } finally {
            TimeProfiler.stop();
        }
    }

    private void discardPipelinePlugins() {
        if (pipelineScanner == null) {
            return;
        }
        if (pipelineClassesScanned) {
            extToBuilder.clear();
            bundlerClasses.clear();
            shaderCompilerClasses.clear();
            textureCompressorClasses.clear();
            pluginClasses.clear();
            guiCustomTypeRegistry = new GuiCustomTypeRegistry();
            pipelineClassesScanned = false;
        }
        if (scanner == pipelineScanner) {
            scanner = null;
        }
        try {
            pipelineScanner.close();
        } catch (IOException e) {
            logger.warning("Could not close plugin class loader: %s", e.getMessage());
        }
        pipelineScanner = null;
        pluginPlatforms = Collections.emptyMap();
    }

    private void addPipelinePlugins(ClassLoaderScanner loader) throws CompileExceptionError {
        // Find the plugins and register them now, before we're building the content
        Set<File> plugins = BundleHelper.extractAndGetPipelinePlugins(this, getPluginsDirectory());
        if (!plugins.isEmpty()) {
            logger.info("\nFound plugins:");
        }

        String hostPlatform = Platform.getHostPlatform().getExtenderPair();

        for (File plugin : plugins) {
            loader.addUrl(plugin);

            File pluginsDir = plugin.getParentFile().getParentFile(); // The <extension>/plugins dir
            File libDir = new File(pluginsDir, "lib");
            File platformDir = new File(libDir, hostPlatform);

            if (platformDir.exists()) {
                addToPath("jna.library.path", platformDir.getAbsolutePath());
                addToPath("java.library.path", platformDir.getAbsolutePath());
            }

            String relativePath = new File(rootDirectory).toURI().relativize(plugin.toURI()).getPath();
            logger.info("  %s", relativePath);
        }
        logger.info("");
    }

    // Use the same architecture and OS syntax as Extender's build endpoint.
    private static boolean isValidPair(String pair) {
        return pair != null && pair.matches("[a-z0-9_]+-[a-z0-9]+");
    }

    private static Map<String, Platform> loadPlatforms(ClassLoader loader) throws CompileExceptionError {
        Map<String, Platform> platforms = new HashMap<>();
        try {
            for (IPlatformProvider provider : ServiceLoader.load(IPlatformProvider.class, loader)) {
                for (Platform platform : provider.getPlatforms()) {
                    String pair = platform.getPair();
                    if (platform.getArch() == null || platform.getOs() == null
                            || !isValidPair(pair)
                            || !pair.equals(platform.getArch() + "-" + platform.getOs())) {
                        throw new CompileExceptionError("Invalid platform pair '" + pair + "' from "
                                + provider.getClass().getName());
                    }
                    if (!isValidPair(platform.getExtenderPair())) {
                        throw new CompileExceptionError("Invalid Extender pair '" + platform.getExtenderPair()
                                + "' for platform " + pair);
                    }
                    if (DEPRECATED_PLATFORMS.containsKey(pair)) {
                        throw new CompileExceptionError("Platform " + pair + " is a reserved alias");
                    }
                    if (Platform.get(pair) != null || platforms.putIfAbsent(pair, platform) != null) {
                        throw new CompileExceptionError("Platform " + pair + " already registered by another provider"
                                + " or by Bob. Cannot register it from " + provider.getClass().getName());
                    }
                    if (!Arrays.asList(platform.getSupportedArchitectures()).contains(pair)) {
                        throw new CompileExceptionError("Platform " + pair + " must support its own architecture");
                    }
                }
            }
        } catch (ServiceConfigurationError | RuntimeException e) {
            throw new CompileExceptionError("Failed to load platform provider: " + e.getMessage(), e);
        }
        for (Platform platform : platforms.values()) {
            for (String pair : platform.getSupportedArchitectures()) {
                Platform target = platforms.get(pair);
                if (target == null) {
                    target = Platform.get(pair);
                }
                if (target == null || !target.getOs().equals(platform.getOs())) {
                    throw new CompileExceptionError("Unknown architecture " + pair
                            + " for platform " + platform.getPair());
                }
            }
        }
        return platforms;
    }

    private boolean shouldBuildArtifact(String artifact) {
        String str = this.option("build-artifacts", "");
        List<String> artifacts = Arrays.asList(str.split(","));
        return artifacts.contains(artifact);
    }

    private boolean shouldBuildEngine() {
        String str = this.option("build-artifacts", "");
        return str.isEmpty() || shouldBuildArtifact("engine");
    }

    public void scanJavaClasses() throws IOException, CompileExceptionError {
        registerPipelinePlugins();
        scanPipelineClasses();
    }

    private void scanPipelineClasses() {
        scanner = pipelineScanner;
        pipelineClassesScanned = true;
        scan(pipelineScanner, "com.dynamo.bob");
        scan(pipelineScanner, "com.defold.extension.pipeline");
    }

    private Future buildRemoteEngine(IProgress progress, ExecutorService executor, AtomicBoolean remoteBuildFailed) {
        return executor.submit(() -> {
            progress.message(IProgress.Message.BuildingEngine.INSTANCE);
            var variant = option("variant", Bob.VARIANT_RELEASE);
            var withSymbols = hasOption("with-symbols");

            Map<String, String> appmanifestOptions = new HashMap<>();
            appmanifestOptions.put("baseVariant", variant);
            appmanifestOptions.put("withSymbols", Boolean.toString(withSymbols));
            // Used as d8 --min-api. Below API 24 d8 desugars static/default interface methods and
            // emits synthetic $desugar$clinit fields that Google Play Automatic Protection rejects.
            appmanifestOptions.put("minAndroidSdkVersion", Integer.toString(
                    projectProperties.getIntValue("android", "minimum_sdk_version", 21)));

            if (hasOption("build-artifacts")) {
                String s = option("build-artifacts", "");
                System.out.printf("build-artifacts: %s\n", s);
                appmanifestOptions.put("buildArtifacts", s);
            }

            String[] architectures = resolveArchitectures(getPlatform());

            long tstart = System.currentTimeMillis();

            try {
                buildEngine(progress, architectures, appmanifestOptions);
            } catch (Exception e) {
                if ((e instanceof MultipleCompileException)
                || (e instanceof CompileExceptionError)) {
                    remoteBuildFailed.set(true);
                }
                throw  e;
            }

            long tend = System.currentTimeMillis();
            logger.info("Engine build took %f s", (tend - tstart) / 1000.0);
            return (Void) null;
        });
    }


    /**
     *  Options from the `game.project` file that may affect build outputs.
     */
    private static class GameProjectBuildOption {
        private enum ValueType {
            BOOLEAN,
            INTEGER
        }

        public String inputOption, outputOption, propertyCategory, propertyKey;
        private ValueType valueType;

        public GameProjectBuildOption(String inputOption, String outputOption, String propertyCategory, String propertyKey, ValueType valueType) {
            this.inputOption = inputOption;
            this.outputOption = outputOption;
            this.propertyCategory = propertyCategory;
            this.propertyKey = propertyKey;
            this.valueType = valueType;
        }

        public String getValue(Project project) {
            if (valueType == ValueType.BOOLEAN) {
                boolean fromProjectProperties = project.getProjectProperties().getBooleanValue(propertyCategory, propertyKey, false);
                if (project.hasOption(inputOption)) {
                    boolean fromProjectOptions = project.option(inputOption, "false").equals("true");
                    return Boolean.toString(fromProjectProperties || fromProjectOptions);
                } else {
                    return Boolean.toString(fromProjectProperties);
                }
            } else if (valueType == ValueType.INTEGER) {
                if (project.hasOption(inputOption)) {
                    return project.option(inputOption, "0");
                }
                int value = project.getProjectProperties().getIntValue(propertyCategory, propertyKey, 0);
                return Integer.toString(value);
            } else {
                throw new IllegalArgumentException(String.format("Unknown game.project build option value type: %s", valueType));
            }
        }
    }

    private static boolean isDesktopOpenGLPlatform(Platform platform) {
        return platform.isWindows()
            || platform.isMacOS()
            || (platform.isLinux() && !ShaderCompilers.usesGlesShaderLanguages(platform));
    }

    @SuppressWarnings("unchecked")
    private static List<String> getManifestContextList(Map<String, Object> platformSettings, String key) {
        Map<String, Object> context = (Map<String, Object>) platformSettings.getOrDefault("context", null);
        if (context == null) {
            return List.of();
        }
        Object value = context.getOrDefault(key, null);
        if (!(value instanceof List<?>)) {
            return List.of();
        }
        return (List<String>) value;
    }

    private static void addShaderAdaptersFromManifestItems(Platform platform, Set<String> adapters, List<String> items) {
        for (String item : items) {
            String adapter = getShaderAdapterFromManifestItem(platform, item);
            if (adapter != null) {
                adapters.add(adapter);
            }
        }
    }

    private static String getShaderAdapterFromManifestItem(Platform platform, String item) {
        if (item == null) {
            return null;
        }

        switch (item) {
            case "GraphicsAdapterVulkan":
                return ShaderCompilers.SHADER_ADAPTER_VULKAN;
            case "GraphicsAdapterOpenGLES":
                return ShaderCompilers.SHADER_ADAPTER_OPENGLES;
            case "GraphicsAdapterOpenGL":
                // Linux registers OpenGL and OpenGLES separately; excluding one must not exclude the other.
                return !platform.isLinux() && ShaderCompilers.usesGlesShaderLanguages(platform)
                    ? ShaderCompilers.SHADER_ADAPTER_OPENGLES : ShaderCompilers.SHADER_ADAPTER_OPENGL;
            case "GraphicsAdapterMetal":
                return ShaderCompilers.SHADER_ADAPTER_METAL;
            case "GraphicsAdapterWebGPU":
                return ShaderCompilers.SHADER_ADAPTER_WEBGPU;
            case "GraphicsAdapterDX12":
                return ShaderCompilers.SHADER_ADAPTER_DX12;
        }

        String normalized = item;
        if (normalized.startsWith("lib")) {
            normalized = normalized.substring(3);
        }
        if (normalized.endsWith(".lib")) {
            normalized = normalized.substring(0, normalized.length() - 4);
        }

        switch (normalized) {
            case "graphics":
                // Match the library names in Extender's platform defaults.
                if (platform.matchesOS(OS.OS_ID_WEB) || platform == Platform.Arm64Ios) {
                    return ShaderCompilers.SHADER_ADAPTER_OPENGLES;
                }
                return isDesktopOpenGLPlatform(platform) ? ShaderCompilers.SHADER_ADAPTER_OPENGL : null;
            case "graphics_opengl":
                return ShaderCompilers.usesGlesShaderLanguages(platform) ? ShaderCompilers.SHADER_ADAPTER_OPENGLES : ShaderCompilers.SHADER_ADAPTER_OPENGL;
            case "graphics_vulkan":
                return ShaderCompilers.SHADER_ADAPTER_VULKAN;
            case "graphics_metal":
                return ShaderCompilers.SHADER_ADAPTER_METAL;
            case "graphics_opengles":
            case "graphics_gles":
                return ShaderCompilers.SHADER_ADAPTER_OPENGLES;
            case "graphics_webgpu":
            case "graphics_webgpu_wagyu":
                return ShaderCompilers.SHADER_ADAPTER_WEBGPU;
            case "graphics_dx12":
                return ShaderCompilers.SHADER_ADAPTER_DX12;
        }

        return null;
    }

    private static void collectManifestShaderAdapters(Platform platform, Set<String> adaptersToAdd, Set<String> adaptersToRemove, Map<String, Object> platformSettings) {
        addShaderAdaptersFromManifestItems(platform, adaptersToAdd, getManifestContextList(platformSettings, "symbols"));
        addShaderAdaptersFromManifestItems(platform, adaptersToAdd, getManifestContextList(platformSettings, "libs"));
        addShaderAdaptersFromManifestItems(platform, adaptersToAdd, getManifestContextList(platformSettings, "engineLibs"));

        addShaderAdaptersFromManifestItems(platform, adaptersToRemove, getManifestContextList(platformSettings, "excludeSymbols"));
        addShaderAdaptersFromManifestItems(platform, adaptersToRemove, getManifestContextList(platformSettings, "excludeLibs"));
        addShaderAdaptersFromManifestItems(platform, adaptersToRemove, getManifestContextList(platformSettings, "excludeDynamicLibs"));
    }

    public static String getShaderAdaptersOption(Platform platform, List<Map<String, Object>> platformsSettings) {
        LinkedHashSet<String> adapters = new LinkedHashSet<>(ShaderCompilers.getDefaultShaderAdapters(platform));
        if (platform == Platform.Arm64IosSim) {
            return String.join(",", adapters);
        }
        LinkedHashSet<String> adaptersToAdd = new LinkedHashSet<>();
        LinkedHashSet<String> adaptersToRemove = new LinkedHashSet<>();
        for (Map<String, Object> platformSettings : platformsSettings) {
            collectManifestShaderAdapters(platform, adaptersToAdd, adaptersToRemove, platformSettings);
        }
        if (platform == Platform.X86_64Win32) {
            List<String> enabled = new ArrayList<>();
            List<String> excluded = new ArrayList<>();
            for (Map<String, Object> settings : platformsSettings) {
                for (String key : List.of("libs", "engineLibs", "symbols")) {
                    enabled.addAll(getManifestContextList(settings, key));
                }
                for (String key : List.of("excludeLibs", "excludeSymbols")) {
                    excluded.addAll(getManifestContextList(settings, key));
                }
            }
            if (AppManifestMigration.isLegacyWindowsVulkanSelection(enabled, excluded)) {
                adaptersToRemove.add(ShaderCompilers.SHADER_ADAPTER_DX12);
            }
        }
        adapters.addAll(adaptersToAdd);
        adapters.removeAll(adaptersToRemove);
        return String.join(",", adapters);
    }

    public void configurePreBuildProjectOptions() throws IOException, CompileExceptionError {
        TimeProfiler.start("configurePreBuildProjectOptions");
        List<GameProjectBuildOption> options = new ArrayList<>();
        options.add(new GameProjectBuildOption("debug-output-spirv", "output-spirv", "shader", "output_spirv", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("debug-output-hlsl", "output-hlsl", "shader", "output_hlsl", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("debug-output-wgsl", "output-wgsl", "shader", "output_wgsl", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("debug-output-msl", "output-msl", "shader", "output_msl", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("debug-output-glsl", "output-glsl", "shader", "output_glsl", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("output-glsles100", "output-glsles100", "shader", "output_glsl_es100", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("output-glsles300", "output-glsles300", "shader", "output_glsl_es300", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("output-glsl120", "output-glsl120", "shader", "output_glsl120", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("output-glsl330", "output-glsl330", "shader", "output_glsl330", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("output-glsl430", "output-glsl430", "shader", "output_glsl430", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("exclude-gles-sm100", "exclude-gles-sm100", "shader", "exclude_gles_sm100", GameProjectBuildOption.ValueType.BOOLEAN));

        options.add(new GameProjectBuildOption("sound-stream-enabled", "sound-stream-enabled", "sound", "stream_enabled", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("model-split-large-meshes", "model-split-large-meshes", "model", "split_meshes", GameProjectBuildOption.ValueType.BOOLEAN));
        options.add(new GameProjectBuildOption("model-max-morph-target-texture-width", "model-max-morph-target-texture-width", "model", "max_morph_target_texture_width", GameProjectBuildOption.ValueType.INTEGER));
        options.add(new GameProjectBuildOption("model-max-morph-target-texture-height", "model-max-morph-target-texture-height", "model", "max_morph_target_texture_height", GameProjectBuildOption.ValueType.INTEGER));
        options.add(new GameProjectBuildOption("prometheus-disabled", "prometheus-disabled", "prometheus", "disabled", GameProjectBuildOption.ValueType.BOOLEAN));

        Platform currentPlatform = getPlatform();
        final List<Platform> architectures = getArchitectures();
        Set<String> architectureSet = new HashSet<>();
        for (Platform platform : architectures) {
            architectureSet.add(platform.toString());
        }
        architectureSet.addAll(Arrays.asList(currentPlatform.getExtenderPaths()));
        List<Map<String, Object>> platformsSettings = new ArrayList<>();
        for (String arch : architectureSet) {
            platformsSettings.add(ExtenderUtil.getPlatformSettings(this, arch));
        }
        this.setOption(ShaderCompilers.SHADER_ADAPTERS_OPTION, getShaderAdaptersOption(currentPlatform, platformsSettings));

        for (GameProjectBuildOption option : options) {
            this.setOption(option.outputOption, option.getValue(this));
        }

        boolean isPhysics2D = this.getProjectProperties().getStringValue("physics", "type", "2D").equals("2D");
        this.setOption("physics-type-2D", Boolean.toString(isPhysics2D));
        TimeProfiler.stop();
    }

    private ArrayList<TextureCompressorPreset> parseTextureCompressorPresetFromJSON(String fromPath, byte[] data) throws CompileExceptionError {
        ObjectMapper objectMapper = new ObjectMapper();
        ArrayList<TextureCompressorPreset> presets = new ArrayList<>();

        try {
            JsonNode rootNode = objectMapper.readTree(data);
            String compressorName = rootNode.get("name").asText();

            JsonNode presetsArray = rootNode.get("presets");
            if (presetsArray.isArray()) {
                for (JsonNode jsonPreset : presetsArray) {
                    // Access preset fields
                    String presetName = jsonPreset.get("name").asText();

                    TextureCompressorPreset preset = new TextureCompressorPreset(presetName, presetName, compressorName);

                    JsonNode argsNode = jsonPreset.get("args");
                    Iterator<Map.Entry<String, JsonNode>> fields = argsNode.getFields();
                    while (fields.hasNext()) {
                        Map.Entry<String, JsonNode> field = fields.next();
                        String key = field.getKey();
                        JsonNode value = field.getValue();

                        // Handle only int, float, and string types
                        if (value.isInt()) {
                            preset.setOptionInt(key, value.asInt());
                        } else if (value.isDouble() || value.isFloatingPointNumber()) {
                            preset.setOptionFloat(key, (float) value.asDouble());
                        } else if (value.isTextual()) {
                            preset.setOptionString(key, value.asText());
                        } else {
                            throw new CompileExceptionError("Error processing texture compressor preset from " + fromPath + ", unsupported type for key '" + key + "'");
                        }
                    }

                    presets.add(preset);
                }
            }
        } catch (IOException e) {
            throw new RuntimeException(e);
        }
        return presets;
    }

    // Look for all files in the project named "something.texc_json"
    // and parse them into TextureCompressorPreset files that gets installed into
    // the texture compressor handler.
    private void installTextureCompressorPresets() throws IOException, CompileExceptionError {
        ArrayList<String> paths = new ArrayList<>();
        resourceWalker.findResourcePathsByExtension("", ".texc_json", paths);

        for (String p : paths) {
            IResource r = getResource(p);

            if (r.isFile()) {
                ArrayList<TextureCompressorPreset> presets = parseTextureCompressorPresetFromJSON(r.getPath(), r.getContent());
                for (TextureCompressorPreset preset : presets) {
                    logger.info("Installing texture compression preset from file: " + r.getPath());
                    TextureCompression.registerPreset(preset);
                }
            }
        }
    }

    private void transpileLua(IProgress progress) throws CompileExceptionError, IOException {
        try (progress) {
            List<ILuaTranspiler> transpilers = PluginScanner.getOrCreatePlugins("com.defold.extension.pipeline", ILuaTranspiler.class);
            if (transpilers != null) {
                progress.message(IProgress.Message.TranspilingToLua.INSTANCE);
                var split = progress.split(transpilers.size());
                for (ILuaTranspiler transpiler : transpilers) {
                    IResource buildFileResource = getResource(transpiler.getBuildFileResourcePath());
                    if (buildFileResource.exists()) {
                        String ext = "." + transpiler.getSourceExt();
                        ArrayList<String> sourcePaths = new ArrayList<>();
                        resourceWalker.findResourcePathsByExtension("", ext, sourcePaths);
                        ArrayList<IResource> sources = new ArrayList<>(sourcePaths.size());
                        for (String sourcePath : sourcePaths) {
                            sources.add(fileSystem.get(sourcePath));
                        }
                        if (!sources.isEmpty()) {
                            // We transpile to lua from the project dir only if all the source code files exist on disc. Since
                            // some source file may come as dependencies in zip archives, the transpiler will not be able to
                            // transpile them. In this situation, we extract all source files to a temporary folder. Similar
                            // logic is implemented in editor in editor.code.transpilers/produce-build-output function
                            boolean useProjectDir = buildFileResource instanceof DefaultResource && sources.stream().allMatch(s -> s instanceof DefaultResource);
                            File sourceDir;
                            if (useProjectDir) {
                                sourceDir = new File(rootDirectory);
                            } else {
                                sourceDir = Files.createTempDirectory("tr-" + transpiler.getClass().getSimpleName()).toFile();
                                buildFileResource.getContent();
                                File buildFile = new File(sourceDir, buildFileResource.getPath());
                                Path buildFilePath = buildFile.toPath();
                                Files.write(buildFilePath, buildFileResource.getContent());
                                Files.setLastModifiedTime(buildFilePath, FileTime.fromMillis(buildFileResource.getLastModified()));
                                for (IResource source : sources) {
                                    Path sourcePath = new File(sourceDir, source.getPath()).toPath();
                                    Files.write(sourcePath, source.getContent());
                                    Files.setLastModifiedTime(sourcePath, FileTime.fromMillis(source.getLastModified()));
                                }
                            }
                            File outputDir = new File(rootDirectory, "build/tr/" + transpiler.getClass().getSimpleName());
                            Files.createDirectories(outputDir.toPath());
                            try {
                                List<ILuaTranspiler.Issue> issues = transpiler.transpile(new File(getPluginsDirectory()), sourceDir, outputDir);
                                List<ILuaTranspiler.Issue> errors = issues.stream().filter(issue -> issue.severity == ILuaTranspiler.Severity.ERROR).toList();
                                if (!errors.isEmpty()) {
                                    MultipleCompileException exception = new MultipleCompileException("Transpilation failed", null);
                                    errors.forEach(issue -> exception.addIssue(issue.severity.ordinal(), getResource(issue.resourcePath), issue.message, issue.lineNumber));
                                    throw exception;
                                } else {
                                    issues.forEach(issue -> {
                                        Level level = switch (issue.severity) {
                                            case INFO -> Level.INFO;
                                            case WARNING -> Level.WARNING;
                                            default -> throw new IllegalStateException();
                                        };
                                        logger.log(level, issue.resourcePath + ":" + issue.lineNumber + ": " + issue.message);
                                    });
                                }
                                DefaultFileSystem fs = new DefaultFileSystem();
                                fs.setRootDirectory(outputDir.toString());
                                ArrayList<String> results = new ArrayList<>();
                                fs.walk("", new FileSystemWalker() {
                                    @Override
                                    public void handleFile(String path, Collection<String> results) {
                                        if (path.endsWith(".lua")) {
                                            results.add(path);
                                        }
                                    }
                                }, results);
                                fileSystem.addMountPoint(new FileSystemMountPoint(fileSystem, fs));
                            } catch (Exception e) {
                                throw new CompileExceptionError(buildFileResource, 1, "Transpilation failed", e);
                            } finally {
                                if (!useProjectDir) {
                                    FileUtils.deleteDirectory(sourceDir);
                                }
                            }
                        }
                    }
                    split.worked();
                }
            }
        }
    }

    private List<TaskResult> createAndRunTasks(IProgress progress, AtomicBoolean remoteBuildFailed) throws IOException, CompileExceptionError {
        try (progress) {
            var split = progress.split(3);

            try (var readTasksProgress = split.subtask()) {
                readTasksProgress.message(IProgress.Message.ReadingTasks.INSTANCE);
                TimeProfiler.start("ensureBobInitialized");
                Bob.ensureBobInitialized();
                TimeProfiler.stop();
                TimeProfiler.start("Create tasks");
                BundleHelper.throwIfCanceled(progress, remoteBuildFailed);
                ResourceUtil.clearMinifiedPaths();
                syncDependencyMetadataToBuildDirectory();
                createTasks();
                validateBuildResourceMapping();
                TimeProfiler.addData("TasksCount", tasks.size());
                TimeProfiler.stop();
            }

            BundleHelper.throwIfCanceled(progress, remoteBuildFailed);

            progress.message(IProgress.Message.Building.INSTANCE);
            List<TaskResult> result = runTasks(split.subtask(), remoteBuildFailed);

            BundleHelper.throwIfCanceled(progress, remoteBuildFailed);

            try (var reportProgress = split.subtask()) {
                if ((hasOption("build-report-json") || hasOption("build-report-html")) && !anyFailing(result)) {
                    reportProgress.message(IProgress.Message.GeneratingReport.INSTANCE);
                    TimeProfiler.start("Generating build size report");
                    try {
                        generateBuildReports();
                    } finally {
                        TimeProfiler.stop();
                    }
                }
            }

            return result;
        }
    }

    private void generateBuildReports() throws IOException {
        ReportGenerator report = new ReportGenerator(this);
        String resources = report.generateResourceReportJSON();
        for (String format : List.of("json", "html")) {
            String option = "build-report-" + format;
            if (!hasOption(option)) continue;
            Path destination = Path.of(option(option, "report." + format)).toAbsolutePath();
            Files.createDirectories(destination.getParent());
            Files.writeString(destination, format.equals("html") ? report.generateHTML(resources) : resources);
        }
        if (!com.dynamo.bob.archive.packages.PackageBuilder.manifestPath(this).isEmpty()) {
            com.dynamo.bob.archive.packages.PackageArtifacts.recordReportOutputs(this, ReportGenerator.outputPaths(this));
        }
    }

    private void generateBundleReport() throws IOException {
        ReportGenerator report = new ReportGenerator(this, true);
        Path destination = Path.of(option("bundle-report-html", "bundle-report.html")).toAbsolutePath();
        Files.createDirectories(destination.getParent());
        Files.writeString(destination, report.generateHTML(report.generateResourceReportJSON()));
        com.dynamo.bob.archive.packages.PackageArtifacts.recordReportOutputs(this, List.of(destination, TimeProfiler.outputPath(destination)));
    }

    private void clean(IProgress progress, State state) {
        try (progress) {
            progress.message(IProgress.Message.Cleaning.INSTANCE);
            List<String> paths = state.getPaths();
            var split = progress.split(paths.size());
            for (String path : paths) {
                File f = new File(path);
                if (f.exists()) {
                    state.removeSignature(path);
                    f.delete();
                    BundleHelper.throwIfCanceled(progress);
                }
                split.worked();
            }
            getMinifiedPathsResource().remove();
        }
    }

    private void distClean(IProgress progress) throws IOException {
        try (progress) {
            progress.message(IProgress.Message.Cleaning.INSTANCE);
            BundleHelper.throwIfCanceled(progress);
            FileUtils.deleteDirectory(new File(FilenameUtils.concat(rootDirectory, buildDirectory)));
        }
    }

    private void syncDependencyMetadataToBuildDirectory() throws IOException {
        File buildMetadataFile = new File(FilenameUtils.concat(
                FilenameUtils.concat(rootDirectory, buildDirectory),
                DependencyMetadata.OUTPUT_PATH));

        boolean includeDependenciesMetadata = projectProperties.getBooleanValue("project", "dependencies_metadata", false);
        File sourceMetadataFile = new File(getLibPath(), DependencyMetadata.DATA_FILE_NAME);
        if (!includeDependenciesMetadata || !sourceMetadataFile.exists()) {
            Files.deleteIfExists(buildMetadataFile.toPath());
            return;
        }

        File buildMetadataParent = buildMetadataFile.getParentFile();
        if (buildMetadataParent != null) {
            Files.createDirectories(buildMetadataParent.toPath());
        }
        DependencyMetadata.minifyJson(sourceMetadataFile.toPath(), buildMetadataFile.toPath());
    }

    private List<TaskResult> doBuild(IProgress progress, String... commands) throws Throwable {
        try (progress) {
            TimeProfiler.start("Prepare cache");
            resourceCache.init(getLocalResourceCacheDirectory(), getRemoteResourceCacheDirectory());
            resourceCache.setRemoteAuthentication(getRemoteResourceCacheUser(), getRemoteResourceCachePass());
            fileSystem.loadCache();
            IResource stateResource = fileSystem.get(FilenameUtils.concat(buildDirectory, "_BobBuildState_"));
            state = State.load(stateResource);
            TimeProfiler.stop();
            List<TaskResult> result = new ArrayList<TaskResult>();

            BundleHelper.throwIfCanceled(progress);

            progress.message(IProgress.Message.Working.INSTANCE);
            boolean generateBundleReport = hasOption("bundle-report-html")
                    && BundleHelper.isArchiveIncluded(this) && Arrays.asList(commands).contains("bundle");
            var split = progress.split(commands.length + 1L + (generateBundleReport ? 1L : 0L));
            // The CLI has already loaded providers for option validation. Direct builds start here.
            if (pipelineScanner == null || pipelineClassesScanned) {
                registerPipelinePlugins();
            }
            // Builder parameter digests must use the final options.
            configurePreBuildProjectOptions();
            {
                TimeProfiler.start("scanJavaClasses");
                try (var readClassesProgress = split.subtask()) {
                    readClassesProgress.message(IProgress.Message.ReadingClasses.INSTANCE);
                    scanPipelineClasses();
                }
                TimeProfiler.stop();
            }

            List<IPlugin> plugins = new ArrayList<>();
            for (Class<? extends IPlugin> klass : pluginClasses) {
                IPlugin plugin = klass.getConstructor().newInstance();
                plugin.init(this);
                plugins.add(plugin);
            }

            boolean texture_compress = this.option("texture-compression", "false").equals("true");
            if (texture_compress) {
                registerTextureCompressors();
            }

            boolean experimental_path_minification = hasOption("experimental-path-minification");

            ResourceUtil.enableMinification(experimental_path_minification);
            ResourceUtil.setBuildDirectory(buildDirectory);
            ResourceUtil.disableMinify(".luac");
            ResourceUtil.disableMinify(".scriptc");
            ResourceUtil.disableMinify(".render_scriptc");
            ResourceUtil.disableMinify(".gui_scriptc");
            ResourceUtil.disableMinify(".collectionc");

            loop:
            for (String command : commands) {
                try (var commandProgress = split.subtask()) {
                    BundleHelper.throwIfCanceled(progress);
                    TimeProfiler.start(command);
                    switch (command) {
                        case "build": {
                            TimeProfiler.start("PrepExtensions");
                            ExtenderUtil.checkProjectForDuplicates(this); // Throws if there are duplicate files in the project (i.e. library and local files conflict)
                            final String[] platforms = getPlatformStrings();
                            Future<Void> remoteBuildFuture = null;
                            // Get or build engine binary
                            boolean shouldBuildRemoteEngine = ExtenderUtil.hasNativeExtensions(this, getPlatform());
                            boolean shouldBuildProject = shouldBuildEngine() && BundleHelper.isArchiveIncluded(this);
                            TimeProfiler.stop();
                            // setup 10%, then engine and resources: 30%/60% with a remote engine build, 10%/80% without
                            IProgress.ISplit buildPhases = commandProgress.split(10);
                            int engineParts = shouldBuildRemoteEngine ? 3 : 1;

                            if (shouldBuildProject) {
                                try (IProgress setupProgress = buildPhases.subtask(1)) {
                                    // do this before buildRemoteEngine to prevent concurrent modification exception, since
                                    // lua transpilation adds new mounts with compiled Lua that buildRemoteEngine iterates over
                                    // when sending to extender
                                    TimeProfiler.start("transpileLua");
                                    transpileLua(setupProgress);
                                    TimeProfiler.stop();

                                    TimeProfiler.start("installTextureCompressorPresets");
                                    installTextureCompressorPresets();
                                    TimeProfiler.stop();
                                }
                            } else {
                                buildPhases.worked(1);
                            }

                            TimeProfiler.start("PrepEngine");
                            TimeProfiler.addData("shouldBuildRemoteEngine", shouldBuildRemoteEngine);
                            AtomicBoolean remoteBuildFailed = new AtomicBoolean(false);
                            IProgress engineProgress = buildPhases.subtask(engineParts);
                            // Resource building owns the message until we start waiting for the engine
                            Progress.Deferred remoteEngineProgress = null;
                            if (shouldBuildRemoteEngine) {
                                remoteEngineProgress = Progress.deferMessages(engineProgress);
                                remoteBuildFuture = buildRemoteEngine(remoteEngineProgress, executor, remoteBuildFailed);
                            } else {
                                // Remove the remote built executables in the build folder, they're still in the cache
                                var engineSplit = engineProgress.split(2);
                                cleanEngines(engineSplit.subtask(), platforms);
                                if (hasOption("with-symbols")) {
                                    EngineArtifactsProvider.downloadSymbols(this, engineSplit.subtask());
                                } else {
                                    engineSplit.worked();
                                }
                            }
                            TimeProfiler.stop();
                            boolean resourceBuildingFailed = false;
                            try (IProgress resourceProgress = buildPhases.subtask(9 - engineParts)) {
                                if (shouldBuildProject) {
                                    result = createAndRunTasks(resourceProgress, remoteBuildFailed);
                                }
                            } catch (Exception e) {
                                if (!remoteBuildFailed.get()) {
                                    resourceBuildingFailed = true;
                                    throw e;
                                }
                            } finally {
                                if (remoteBuildFuture != null && !resourceBuildingFailed) {
                                    // get the result from the remote build and catch
                                    // if an exception was thrown in buildRemoteEngine() the
                                    // original exception is included in the ExecutionException
                                    try {
                                        remoteEngineProgress.releaseMessages();
                                        remoteBuildFuture.get();
                                    } catch (ExecutionException | InterruptedException e) {
                                        Throwable cause = e.getCause();
                                        if ((cause instanceof MultipleCompileException)
                                                || (cause instanceof CompileExceptionError)) {
                                            throw cause;
                                        } else {
                                            throw new CompileExceptionError(cause);
                                        }
                                    }
                                }
                                if (anyFailing(result)) {
                                    break loop;
                                }
                            }
                            if (shouldBuildProject) {
                                IResource mapping = getMinifiedPathsResource();
                                if (!experimental_path_minification) {
                                    mapping.remove();
                                }
                                if (gameProjectBuilder != null) {
                                    BundleHelper.throwIfCanceled(progress);
                                    gameProjectBuilder.saveBuildGraph(experimental_path_minification ? mapping : null);
                                } else if (experimental_path_minification) {
                                    // A partial build has no graph to certify its new mappings.
                                    mapping.setContent(MinifyPathCollector.toJson(ResourceUtil.snapshotMinifiedPaths(), Map.of()));
                                }
                            }
                            break;
                        }
                        case "clean": {
                            clean(commandProgress, state);
                            break;
                        }
                        case "distclean": {
                            distClean(commandProgress);
                            break;
                        }
                        case "bundle": {
                            bundle(commandProgress);
                            break;
                        }
                        default:
                            break;
                    }
                    TimeProfiler.stop();
                }
            }

            if (generateBundleReport && !anyFailing(result)) {
                try (var reportProgress = split.subtask()) {
                    BundleHelper.throwIfCanceled(reportProgress);
                    reportProgress.message(IProgress.Message.GeneratingReport.INSTANCE);
                    TimeProfiler.start("Generating bundle size report");
                    try {
                        generateBundleReport();
                    } finally {
                        TimeProfiler.stop();
                    }
                }
            }

            for (IPlugin plugin : plugins) {
                plugin.exit(this);
            }
            plugins.clear();

            TimeProfiler.start("Save cache");
            state.save(stateResource);
            fileSystem.saveCache();
            TimeProfiler.stop();
            return result;
        }
    }




    @SuppressWarnings({ "rawtypes", "unchecked" })
    private List<TaskResult> runTasks(IProgress progress, AtomicBoolean remoteBuildFailed) throws IOException, CompileExceptionError {
        try (progress) {
            // tasks are now built in parallel which means that we no longer want
            // to use all the cores just for texture generation
            TextureGenerator.maxThreads = getHalfThreads();

            List<Task> selectedTasks = getTasks();
            TaskBuilder taskBuilder = new TaskBuilder(selectedTasks, this);

            // Retain flags for earlier package builds and refresh declarations for every selected task, including cached ones.
            outputs.clear();
            if (gameProjectBuilder != null) {
                outputs.putAll(gameProjectBuilder.previousOutputFlags());
            }
            for (Task task : selectedTasks) {
                List<IResource> taskOutputs = task.getOutputs();
                for (int outputIndex = 0; outputIndex < taskOutputs.size(); ++outputIndex) {
                    IResource res = taskOutputs.get(outputIndex);
                    outputs.put(res.getAbsPath(), task.getOutputFlags(outputIndex));
                }
            }

            // build all tasks and make sure no new tasks were created while building
            tasks.clear();
            List<TaskResult> result = taskBuilder.build(progress, remoteBuildFailed);
            if (!tasks.isEmpty()) {
                throw new CompileExceptionError("New tasks were created while tasks were building");
            }

            return result;
        }
    }

    /**
     * Set files to compile
     * @param inputs list of input files
     */
    public void setInputs(List<String> inputs) {
        this.inputs = new ArrayList<String>(inputs);
    }

    public Map<String, Set<Task.OutputFlags>> getOutputs() {
        return Collections.unmodifiableMap(outputs);
    }

    public Set<Task.OutputFlags> getOutputFlags(String resourcePath) {
        return outputs.get(resourcePath);
    }

    /// Set URIs of libraries to use.
    /// @param libUrls list of library URIs
    public void setLibUrls(List<URI> libUrls) {
        this.libUrls = libUrls;
    }

    /// Resolve (i.e. download from server) the stored lib URLs.
    public List<Library.Result> resolveLibUrls(IProgress progress) throws LibraryException {
        try (progress) {
            List<Library.Result> resolvedLibs = Library.fetch(libUrls, Paths.get(getLibPath()), this.options.get("email"), this.options.get("auth"), progress);
            for (var dependency : resolvedLibs) {
                if (dependency.problem() != null) {
                    throw new LibraryException(libraryResultMessage(dependency));
                }
            }
            return resolvedLibs;
        }
    }

    private static String libraryResultMessage(Library.Result dependency) {
        return switch (dependency.problem()) {
            case Library.Problem.Missing _ -> "Missing library " + dependency.uri();
            case Library.Problem.FetchFailed _ -> "Failed to fetch library " + dependency.uri();
            case Library.Problem.FailedHTTPRequest(var status) -> "Failed to fetch library " + dependency.uri() + ": HTTP " + status;
            case Library.Problem.HttpConnectTimeout _ -> "Failed to fetch library " + dependency.uri() + ": HTTP connect timed out";
            case Library.Problem.InvalidArchive _ -> "The library " + dependency.uri() + " is not a valid Defold archive";
            case Library.Problem.DefoldMinVersion(var required) -> "The library " + dependency.uri() + " requires Defold " + required + " or newer";
            case Library.Problem.InstallFailed _ -> "Failed to install library " + dependency.uri();
        };
    }

    List<URI> getLibUris() {
        return libUrls;
    }

    /**
     * Set option
     * @param key option key
     * @param value option value
     */
    public void setOption(String key, String value) {
        options.put(key, value);
    }

    /**
     * Get option
     * @param key key to get option for
     * @param defaultValue default value
     * @return mapped value or default value is key doesn't exists
     */
    public String option(String key, String defaultValue) {
        String v = options.get(key);
        if (v != null)
            return v;
        else
            return defaultValue;
    }

    /**
     * Check if an option exists
     * @param key option key to check if it exists
     * @return true if the option exists
     */
    public boolean hasOption(String key) {
        return options.containsKey(key);
    }

    /**
     * Get a map of all options
     * @return A map of options
     */
    public Map<String, String> getOptions() {
        return options;
    }

    /**
     * Get the project build state
     * @return The project build state
     */
    public State getState() {
        return state;
    }

    /**
     * Get the resource cache for this project
     * @return The project resource cache
     */
    public ResourceCache getResourceCache() {
        return resourceCache;
    }

    public IResource getResource(String path) {
        return fileSystem.get(FilenameUtils.normalize(path, true));
    }

    public IResource getResource(String category, String key, boolean mustExist) throws IOException {
        IResource resource = null;
        String val = this.projectProperties.getStringValue(category, key);
        if (val != null && val.trim().length() > 0) {
            resource = this.getResource(val);
        }
        if (mustExist) {
            if (resource == null) {
                throw new IOException(String.format("Resource is null: %s.%s = '%s'", category, key, val == null ? "null" : val));
            }
            if (!resource.exists()) {
                throw new IOException(String.format("Resource does not exist: %s.%s = '%s'", category, key, resource.getPath()));
            }
        }
        return resource;
    }

    public IResource getResource(String category, String key) throws IOException {
        return getResource(category, key, true);
    }

    public IResource getGameProjectResource() {
        return getResource("/game.project");
    }

    public IResource getGeneratedResource(long hash, String suffix) {
        Map<Long, IResource> submap = hashToResource.get(suffix);
        if (submap == null)
            return null;
        return submap.get(hash);
    }

    public IResource createGeneratedResource(long hash, String suffix) {
        return createGeneratedResource(null, hash, suffix);
    }

    public IResource createGeneratedResource(String prefix, long hash, String suffix) {
        Map<Long, IResource> submap = hashToResource.get(suffix);
        if (submap == null) {
            submap = new HashMap<>();
            hashToResource.put(suffix, submap);
        }

        if (prefix == null) {
            prefix = "";
        }

        if (!prefix.isEmpty()) {
            prefix = "_" + prefix;
        }

        IResource genResource = fileSystem.get(String.format("_generated%s_%x.%s", prefix, hash, suffix)).output();
        submap.put(hash, genResource);
        return genResource;
    }

    public static String stripLeadingSlash(String path) {
        while (path.length() > 0 && path.charAt(0) == '/') {
            path = path.substring(1);
        }
        return path;
    }

    public static String stripLeadingAndTrailingSlashes(String path) {
        int start = 0;
        int end = path.length();

        while (start < end && path.charAt(start) == '/') {
            start++;
        }
        while (end > start && path.charAt(end - 1) == '/') {
            end--;
        }

        return start == 0 && end == path.length() ? path : path.substring(start, end);
    }

    public static int getDefaultMaxCpuThreads() {
        int maxThreads = 1;
        int availableProcessors = Runtime.getRuntime().availableProcessors();
        if (availableProcessors > 4) {
            maxThreads = availableProcessors - 2;
        } else if (availableProcessors > 1) {
            maxThreads = availableProcessors - 1;
        }
        return maxThreads;
    }

    public void findResourcePaths(String _path, Collection<String> result) {
        resourceWalker.findResourcePathsByExtension(_path, null, result);
    }

    // Finds the first level of directories in a path
    public void findResourceDirs(String _path, Collection<String> result) {
        resourceWalker.findResourceDirs(_path, result);
    }

    public List<Task> getTasks() {
        return Collections.unmodifiableList(new ArrayList(this.tasks.values()));
    }

    /** Remove a redundant task during discovery, before task validation and execution. */
    public void removeTask(Task task) {
        tasks.values().remove(task);
    }
}
