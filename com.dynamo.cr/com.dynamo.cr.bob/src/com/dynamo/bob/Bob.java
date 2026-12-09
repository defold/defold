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

package com.dynamo.bob;

import com.dynamo.bob.archive.EngineVersion;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.logging.LogHelper;
import com.dynamo.bob.logging.Logger;
import com.dynamo.bob.util.BobProjectProperties;
import com.dynamo.bob.util.BobTempDirectory;
import com.dynamo.bob.util.BuildInputDataCollector;
import com.dynamo.bob.util.Library;
import com.dynamo.bob.util.Library.Result;
import com.dynamo.bob.util.PackedResources;
import com.dynamo.bob.util.ReportGenerator;
import com.dynamo.bob.util.TimeProfiler;
import com.dynamo.bob.util.TimeProfiler.ReportFormat;
import org.apache.commons.cli.CommandLine;
import org.apache.commons.cli.CommandLineParser;
import org.apache.commons.cli.HelpFormatter;
import org.apache.commons.cli.Option;
import org.apache.commons.cli.Options;
import org.apache.commons.cli.ParseException;
import org.apache.commons.cli.PosixParser;
import org.apache.commons.io.FileUtils;
import org.apache.commons.io.IOUtils;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.net.URI;
import java.net.URISyntaxException;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.AccessDeniedException;
import java.nio.file.FileAlreadyExistsException;
import java.nio.file.FileSystemException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.logging.Level;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

import static com.dynamo.bob.Bob.CommandLineOption.ArgCount.MANY;
import static com.dynamo.bob.Bob.CommandLineOption.ArgCount.ONE;
import static com.dynamo.bob.Bob.CommandLineOption.ArgCount.ZERO;
import static com.dynamo.bob.Bob.CommandLineOption.ArgType.ABS_OR_CWD_REL_PATH;

public class Bob {
    private static final Logger logger = Logger.getLogger(Bob.class.getName());

    public static final String VARIANT_DEBUG = "debug";
    public static final String VARIANT_RELEASE = "release";
    public static final String VARIANT_HEADLESS = "headless";

    public static final String ARTIFACTS_URL = "https://d.defold.com/archive/";

    private static File rootFolder = null;

    public static class OptionValidationException extends Exception {
        public final int exitCode;

        public OptionValidationException(int exitCode) {
            this.exitCode = exitCode;
        }
    }

    public static class InvocationResult {
        public final boolean success;
        public final List<TaskResult> taskResults;

        public InvocationResult(boolean success, List<TaskResult> taskResults) {
            this.success = success;
            this.taskResults = taskResults;
        }
    }

    public Bob() {
    }

    // Registers a shutdown hook to delete the temp folder
    public static void registerShutdownHook() {
        final File tmpDirFile = rootFolder;

        // Add shutdown hook; creates a runnable that will recursively delete files in the temp directory.
        Runtime.getRuntime().addShutdownHook(new Thread(
          new Runnable() {
            @Override
            public void run() {
                try {
                    FileUtils.deleteDirectory(tmpDirFile);
                } catch (IOException e) {
                    // DE 20181012
                    // DEF-3533 Building with Bob causes exception when cleaning temp directory
                    // Failing to delete the files is not fatal, but not 100% clean.
                    // On Win32 we fail to delete dlls that are loaded since the OS locks them and this code runs before
                    // the dlls are unloaded.
                    // There is no explicit API to unload DLLs in Java/JNI, to accomplish this we need to do the
                    // class loading for the native functions differently and use a more indirect calling convention for
                    // com.defold.libs.TexcLibrary.
                    // See https://web.archive.org/web/20140704120535/http://www.codethesis.com/blog/unload-java-jni-dll
                    //
                    // For now we just issue a warning that we don't fully clean up.
                    System.out.println("Warning: Failed to clean up temp directory '" + tmpDirFile.getAbsolutePath() + "'");
                }
                finally {
                    try {
                        PackedResources.reset();
                    } catch (IOException e) {
                        throw new RuntimeException(e);
                    }
                }
            }
        }));
      }

    public static void init() {
        if (rootFolder != null) {
            return;
        }
        TimeProfiler.start("Create root folder");
        try {
            String envRootFolder = System.getenv("DM_BOB_ROOTFOLDER");
            if (envRootFolder != null) {
                rootFolder = new File(envRootFolder);
                if (!rootFolder.exists()) {
                    rootFolder.mkdirs();
                }
                if (!rootFolder.isDirectory()) {
                    throw new IOException(String.format("Error when specifying DM_BOB_ROOTFOLDER: %s is not a directory!", rootFolder.getAbsolutePath()));
                }
                System.out.println("env DM_BOB_ROOTFOLDER=" + rootFolder);
            } else {
                rootFolder = Files.createTempDirectory(null).toFile();
                // Make sure we remove the temp folder on exit
                registerShutdownHook();
            }
        } catch (Exception e) {
            throw new RuntimeException(e);
        }
        TimeProfiler.stop();
    }

    public static void ensureBobInitialized() {
        init();
        PackedResources.unpackAllLibsAsync(Platform.getHostPlatform());
        PackedResources.waitForuUpackAllLibsAsync();
    }

    public static File getRootFolder() {
        return rootFolder;
    }

    private static File resolveArchiveEntry(File toFolder, String entryName) throws IOException {
        File canonicalFolder = toFolder.getCanonicalFile();
        File dstFile = new File(canonicalFolder, entryName).getCanonicalFile();
        if (!dstFile.toPath().startsWith(canonicalFolder.toPath())) {
            throw new IOException(String.format("Archive entry '%s' resolves outside of '%s'", entryName, canonicalFolder.getAbsolutePath()));
        }
        return dstFile;
    }

    public static void extractToFolder(final URL url, File toFolder) throws IOException {
        TimeProfiler.start("extractToFolder %s", toFolder.toString());
        TimeProfiler.addData("url", url.toString());
        ZipInputStream zipStream = new ZipInputStream(new BufferedInputStream(url.openStream()));

        try{
            ZipEntry entry = zipStream.getNextEntry();
            while (entry != null)
            {
                if (!entry.isDirectory()) {

                    File dstFile = resolveArchiveEntry(toFolder, entry.getName());
                    dstFile.getParentFile().mkdirs();

                    OutputStream fileStream = null;

                    try {
                        final byte[] buf;
                        int i;

                        fileStream = new FileOutputStream(dstFile);
                        buf = new byte[1024];
                        i = 0;

                        while((i = zipStream.read(buf)) != -1) {
                            fileStream.write(buf, 0, i);
                        }
                    } finally {
                        IOUtils.closeQuietly(fileStream);
                    }
                    logger.fine("Extracted '%s' from '%s' to '%s'", entry.getName(), url, dstFile.getAbsolutePath());
                }

                entry = zipStream.getNextEntry();
            }
        } finally {
            IOUtils.closeQuietly(zipStream);
        }
        TimeProfiler.stop();
    }

    public static void extract(final URL url, File toFolder) throws IOException {
        extractToFolder(url, toFolder);
    }

    public static void atomicExtractDirectory(final URL url, File toFolder, String directoryName) throws IOException {
        File target = new File(toFolder, directoryName);
        if (target.exists()) {
            return;
        }

        toFolder.mkdirs();
        File tmpFolder = new File(toFolder, String.format(".%s_%d", directoryName, System.nanoTime()));
        try {
            extractToFolder(url, tmpFolder);
            File extracted = new File(tmpFolder, directoryName);
            if (!extracted.isDirectory()) {
                throw new IOException(String.format("Archive '%s' did not contain directory '%s'", url, directoryName));
            }

            try {
                move(extracted, target);
            } catch (FileAlreadyExistsException e) {
                // Another process completed the same extraction first.
            }
        } finally {
            FileUtils.deleteDirectory(tmpFolder);
        }
    }

    public static String getPath(String path) {
        init();
        File f = new File(rootFolder, path);
        if (!f.exists()) {
            throw new RuntimeException(String.format("location %s not found", f));
        }
        return f.getAbsolutePath();
    }

    private static List<String> getExes(Platform platform, String name) throws IOException {
        String[] exeSuffixes = platform.getExeSuffixes();
        List<String> exes = new ArrayList<String>();
        for (String exeSuffix : exeSuffixes) {
            exes.add(getExeWithExtension(platform, name, exeSuffix));
        }
        return exes;
    }

    public static String getExe(Platform platform, String name) throws IOException {
        List<String> exes = getExes(platform, name);
        if (exes.size() > 1) {
            throw new IOException("More than one alternative when getting binary executable for platform: " + platform);
        }
        return exes.get(0);
    }

    // https://stackoverflow.com/a/30755071/468516
    private static final String ENOTEMPTY = "Directory not empty";
    private static void move(final File source, final File target) throws FileAlreadyExistsException, IOException {
        try {
            Files.move(source.toPath(), target.toPath(), StandardCopyOption.ATOMIC_MOVE);

        } catch (AccessDeniedException e) {
            // directory move collision on Windows
            throw new FileAlreadyExistsException(source.toString(), target.toString(), e.getMessage());

        } catch (FileSystemException e) {
            if (ENOTEMPTY.equals(e.getReason())) {
                // directory move collision on Unix
                throw new FileAlreadyExistsException(source.toString(), target.toString(), e.getMessage());
            } else {
                // other problem
                throw e;
            }
        }
    }

    public static void atomicCopy(URL source, File target, boolean executable) throws IOException {
        if (target.exists()) {
            return;
        }

        long t = System.nanoTime();
        File tmp = new File(target.getParent(), String.format("%s_%d", target.getName(), t));
        FileUtils.copyURLToFile(source, tmp);
        tmp.setExecutable(executable);

        try {
            move(tmp, target);
        } catch (FileAlreadyExistsException e) {
            // pass
            tmp.delete();
        }
    }

    private static String getExeWithExtension(Platform platform, String name, String extension) throws IOException {
        init();
        PackedResources.waitForuUpackAllLibsAsync();
        TimeProfiler.start("getExeWithExtension %s.%s", name, extension);
        String exeName = platform.getPair() + "/" + platform.getExePrefix() + name + extension;
        File f = new File(rootFolder, exeName);
        if (!f.exists()) {
            URL url = Bob.class.getResource("/libexec/" + exeName);
            if (url == null) {
                throw new RuntimeException(String.format("/libexec/%s could not be found locally, create an application manifest to build the engine remotely.", exeName));
            }

            atomicCopy(url, f, true);
        }
        TimeProfiler.addData("path", f.getAbsolutePath());
        TimeProfiler.stop();
        return f.getAbsolutePath();
    }

    private static String getOptionalExeWithExtension(Platform platform, String name, String extension) throws IOException {
        init();
        PackedResources.waitForuUpackAllLibsAsync();
        TimeProfiler.start("getOptionalExeWithExtension %s.%s", name, extension);
        String exeName = platform.getPair() + "/" + platform.getExePrefix() + name + extension;
        File f = new File(rootFolder, exeName);
        if (!f.exists()) {
            URL url = Bob.class.getResource("/libexec/" + exeName);
            if (url == null) {
                TimeProfiler.stop();
                return null;
            }

            atomicCopy(url, f, true);
        }
        TimeProfiler.addData("path", f.getAbsolutePath());
        TimeProfiler.stop();
        return f.getAbsolutePath();
    }

    public static String getLibExecPath(String filename) throws IOException {
        init();
        TimeProfiler.start("getLibExecPath %s", filename);
        File f = new File(rootFolder, filename);
        if (!f.exists()) {
            URL url = Bob.class.getResource("/libexec/" + filename);
            if (url == null) {
                throw new RuntimeException(String.format("/libexec/%s not found", filename));
            }

            atomicCopy(url, f, false);
        }
        TimeProfiler.addData("path", f.getAbsolutePath());
        TimeProfiler.stop();
        return f.getAbsolutePath();
    }

    public static String getHostExeOnce(String exeName, String currentExe) throws IOException {
        if (currentExe != null && Files.exists(Path.of(currentExe))) {
            return currentExe;
        }
        return Bob.getExe(Platform.getHostPlatform(), exeName);
    }

    public static String getOptionalHostExeOnce(String exeName, String currentExe) throws IOException {
        if (currentExe != null && Files.exists(Path.of(currentExe))) {
            return currentExe;
        }

        Platform platform = Platform.getHostPlatform();
        String[] exeSuffixes = platform.getExeSuffixes();
        for (String exeSuffix : exeSuffixes) {
            String exe = getOptionalExeWithExtension(platform, exeName, exeSuffix);
            if (exe != null) {
                return exe;
            }
        }
        return null;
    }

    public static List<File> getDefaultDmengineFiles(Platform platform, String variant) throws IOException {
        return EngineArtifactsProvider.getDefaultDmengineFiles(platform, variant);
    }

    // Used by JNI tools, see ModelImporterJni.java, ShadercJni.java and TexcLibraryJni.java in engine folder
    public static File getSharedLib(String name) throws IOException {
        init();
        TimeProfiler.start("getSharedLib %s", name);
        Platform platform = Platform.getHostPlatform();
        String libName = platform.getPair() + "/" + platform.getLibPrefix() + name + platform.getLibSuffix();
        File f = new File(rootFolder, libName);
        if (!f.exists()) {
            URL url = Bob.class.getResource("/lib/" + libName);
            if (url == null) {
                throw new RuntimeException(String.format("/lib/%s not found", libName));
            }

            atomicCopy(url, f, true);
        }
        TimeProfiler.stop();
        return f;
    }

    static void addToPath(String variable, String path) {
        String newPath = null;

        // Check if jna.library.path is set externally.
        if (System.getProperty(variable) != null) {
            newPath = System.getProperty(variable);
        }

        if (newPath == null) {
            // Set path where model_shared library is found.
            newPath = path;
        } else {
            // Append path where model_shared library is found.
            newPath += File.pathSeparator + path;
        }

        // Set the concatenated jna.library path
        System.setProperty(variable, newPath);
    }
    // Used by JNI tools, see ModelImporterJni.java, ShadercJni.java and TexcLibraryJni.java in engine folder
    static public void addToPaths(String dir) {
        addToPath("jni.library.path", dir);
        addToPath("jna.library.path", dir);
        addToPath("java.library.path", dir);
    }

    public static final class CommandLineOption {
        public final String shortOpt;
        public final String longOpt;
        public final ArgCount argCount;
        public final ArgType argType;
        public final String description;

        public CommandLineOption(String shortOpt, String longOpt, ArgCount argCount, ArgType argType, String description) {
            this.shortOpt = shortOpt;
            this.longOpt = longOpt;
            this.argCount = argCount;
            this.argType = argType;
            this.description = description;
        }

        public enum ArgCount {ZERO, ONE, MANY}

        public enum ArgType {UNSPECIFIED, ABS_OR_CWD_REL_PATH}
    }

    private static CommandLineOption opt(String shortOpt, String longOpt, CommandLineOption.ArgCount argCount, CommandLineOption.ArgType argType, String description) {
        if (argCount == MANY) {
            description = description + ". More than one occurrence is allowed";
        }
        return new CommandLineOption(shortOpt, longOpt, argCount, argType, description);
    }

    private static CommandLineOption opt(String shortOpt, String longOpt, CommandLineOption.ArgCount argCount, String description) {
        return opt(shortOpt, longOpt, argCount, CommandLineOption.ArgType.UNSPECIFIED, description);
    }

    public static List<CommandLineOption> getCommandLineOptions() {
        return List.of(
                opt("r", "root", ONE, ABS_OR_CWD_REL_PATH, "Build root directory. Default is current directory"),
                opt("o", "output", ONE, "Output directory. Default is \"build/default\""),
                opt("i", "input", ONE, "DEPRECATED! Use --root instead"),
                opt(null, "build-input", MANY, "Project resource path to build instead of game.project. May be specified more than once"),
                opt(null, "build-input-file", MANY, ABS_OR_CWD_REL_PATH, "File containing project resource paths to build instead of game.project. May be specified more than once"),
                opt("v", "verbose", ZERO, "Verbose output"),
                opt("h", "help", ZERO, "This help message"),
                opt("a", "archive", ZERO, "DEPRECATED! Ignored; use the bundle command to create archives"),
                opt(null, "all-packages", ZERO, "Build or bundle Base and all external packages"),
                opt(null, "package", MANY, "Package name to build or bundle; use base for the application"),
                opt("ea", "exclude-archive", ZERO, "Exclude resource archives from application bundle. Use this to create an empty Defold application for use as a build target"),
                opt("e", "email", ONE, "User email"),
                opt("u", "auth", ONE, "User auth token"),

                opt("p", "platform", ONE, "Platform (when building and bundling)"),
                opt("bo", "bundle-output", ONE, ABS_OR_CWD_REL_PATH,"Bundle output directory"),
                opt("bf", "bundle-format", ONE, "Which formats to create the application bundle in. Comma separated list. (Android: 'apk' and 'aab')"),
                opt(null, "bundle-report-html", ONE, ABS_OR_CWD_REL_PATH, "Filepath where to save a standalone archive package report after bundling"),

                opt("mp", "mobileprovisioning", ONE, ABS_OR_CWD_REL_PATH, "mobileprovisioning profile (iOS)"),
                opt(null, "identity", ONE, "Sign identity (iOS)"),

                opt("ce", "certificate", ONE, "DEPRECATED! Use --keystore instead"),
                opt("pk", "private-key", ONE, "DEPRECATED! Use --keystore instead"),

                opt("ks", "keystore", ONE, "Deployment keystore used to sign APKs (Android)"),
                opt("ksp", "keystore-pass", ONE, "Password of the deployment keystore (Android)"),
                opt("ksa", "keystore-alias", ONE, "The alias of the signing key+cert you want to use (Android)"),
                opt("kp", "key-pass", ONE, "Password of the deployment key if different from the keystore password (Android)"),

                opt("d", "debug", ZERO, "DEPRECATED! Use --variant=debug instead"),
                opt(null, "variant", ONE, "Specify debug, release or headless version of dmengine (when bundling)"),
                opt(null, "strip-executable", ZERO, "Strip the dmengine of debug symbols (when bundling iOS or Android)"),
                opt(null, "with-symbols", ZERO, "Generate the symbol file (if applicable)"),

                opt("tp", "texture-profiles", ONE, "DEPRECATED! Use --texture-compression instead"),
                opt("tc", "texture-compression", ZERO, "Use texture compression as specified in texture profiles"),

                opt(null, "exclude-build-folder", ONE, "DEPRECATED! Use '.defignore' file instead"),

                opt("br", "build-report", ONE, ABS_OR_CWD_REL_PATH, "DEPRECATED! Use --build-report-json instead"),
                opt("brjson", "build-report-json", ONE, ABS_OR_CWD_REL_PATH, "Filepath where to save a build report as JSON"),
                opt("brhtml", "build-report-html", ONE, ABS_OR_CWD_REL_PATH, "Filepath where to save a build report as HTML"),
                opt(null, "download-size-report", ONE, ABS_OR_CWD_REL_PATH, "Filepath where to save the estimated Google Play download size as JSON (Android)"),

                opt(null, "build-server", ONE, "The build server (when using native extensions)"),
                opt(null, "build-server-header", MANY, "Additional build server header to set"),
                opt(null, "use-async-build-server", ZERO, "DEPRECATED! Asynchronous build is now the default"),
                opt(null, "defoldsdk", ONE, "What version of the defold sdk (sha1) to use"),
                opt(null, "binary-output", ONE, ABS_OR_CWD_REL_PATH, "Location where built engine binary will be placed. Default is \"<build-output>/<platform>/\""),

                opt(null, "use-vanilla-lua", ZERO, "DEPRECATED! Use --use-uncompressed-lua-source instead"),
                opt(null, "use-uncompressed-lua-source", ZERO, "Use uncompressed and unencrypted Lua source code instead of byte code"),
                opt(null, "use-lua-bytecode-delta", ZERO, "Use byte code delta compression when building for multiple architectures"),
                opt(null, "archive-resource-padding", ONE, "The alignment of the resources in the game archive. Default is 4"),

                opt("l", "liveupdate", ONE, "DEPRECATED! Use --all-packages or --package instead"),

                opt(null, "with-sha1", ZERO, "Generate (and verify) sha1 signatures from build artifacts (when bunding for web)"),

                opt("ar", "architectures", ONE, "Comma separated list of architectures to include for the platform"),

                opt(null, "settings", MANY, ABS_OR_CWD_REL_PATH, "Path to a game project settings file. The settings files are applied left to right"),

                opt(null, "version", ZERO, "Prints the version number to the output"),

                opt(null, "build-artifacts", ONE, "If left out, will default to build the engine. Choices: 'engine', 'plugins', 'library'. Comma separated list"),
                opt(null, "ne-build-dir", MANY, ABS_OR_CWD_REL_PATH, "Specify a folder with includes or source, to build a specific library"),
                opt(null, "ne-output-name", ONE, "Specify a library target name"),

                opt(null, "resource-cache-local", ONE, ABS_OR_CWD_REL_PATH, "Path to local resource cache"),
                opt(null, "resource-cache-remote", ONE, "URL to remote resource cache"),
                opt(null, "resource-cache-remote-user", ONE, "Username to authenticate access to the remote resource cache"),
                opt(null, "resource-cache-remote-pass", ONE, "Password/token to authenticate access to the remote resource cache"),

                opt(null, "max-cpu-threads", ONE, "Max count of threads that bob.jar can use"),

                // experimental features
                opt(null, "experimental-path-minification", ZERO, "Minimizes resource path names in order to save bundle size."),

                // debug options
                opt(null, "debug-ne-upload", ZERO, "Outputs the files sent to build server as upload.zip"),
                opt(null, "debug-output-spirv", ONE, "Force build SPIR-V shaders"),
                opt(null, "debug-output-wgsl", ONE, "Force build WGSL shaders"),
                opt(null, "debug-output-hlsl", ONE, "Force build HLSL shaders"),
                opt(null, "debug-output-msl", ONE, "Force build Metal shaders"),
                opt(null, "debug-output-glsl", ONE, "Force build GLSL shaders")
        );
    }

    private static String[] migrateInvalidArguments(String[] args) {
        ArrayList<String> migratedArguments = new ArrayList<>();
        for (String arg : args) {
            // Migrate texture compression argument. Deprecated in 1.9.7 (https://github.com/defold/defold/pull/10000)
            boolean argIsTextureCompression = arg.startsWith("--tc") || arg.startsWith("--texture-compression");
            if (argIsTextureCompression && arg.contains("=false")) {
                System.out.println("Warning: --texture-compression and --tc no longer accepts an argument. To disable texture compression, remove the argument.");
            } else {
                migratedArguments.add(arg);
            }
        }
        return migratedArguments.toArray(new String[0]);
    }

    private static CommandLine parse(String[] args) throws OptionValidationException {
        Options options = new Options();
        getCommandLineOptions().forEach(opt -> options.addOption(opt.shortOpt, opt.longOpt, opt.argCount != ZERO, opt.description));

        CommandLineParser parser = new PosixParser();
        CommandLine cmd;

        args = migrateInvalidArguments(args);

        try {
            cmd = parser.parse(options, args);
        } catch (ParseException e) {
            System.err.println(e.getMessage());
            throw new OptionValidationException(5);
        }
        if (cmd.hasOption("h")) {
            HelpFormatter helpFormatter = new HelpFormatter();
            helpFormatter.printHelp("bob [options] [commands]", options);
            return null;
        }
        if (cmd.hasOption("ce") || cmd.hasOption("pk")) {
            System.out.println("Android signing using certificate and private key is no longer supported. You must use keystore signing.");
            HelpFormatter helpFormatter = new HelpFormatter( );
            helpFormatter.printHelp("bob [options] [commands]", options);
            throw new OptionValidationException(1);
        }

        return cmd;
    }

    private static List<String> getBuildInputs(CommandLine cmd, String rootDirectory) throws IOException {
        List<String> inputs = new ArrayList<>();

        if (cmd.hasOption("build-input")) {
            for (String input : cmd.getOptionValues("build-input")) {
                addBuildInput(inputs, input);
            }
        }

        if (cmd.hasOption("build-input-file")) {
            for (String filepath : cmd.getOptionValues("build-input-file")) {
                Path path = Paths.get(filepath);
                if (!path.isAbsolute()) {
                    path = Paths.get(rootDirectory).resolve(path);
                }
                for (String line : Files.readAllLines(path, StandardCharsets.UTF_8)) {
                    int comment = line.indexOf('#');
                    if (comment != -1) {
                        line = line.substring(0, comment);
                    }
                    addBuildInput(inputs, line);
                }
            }
        }

        return inputs;
    }

    private static void addBuildInput(List<String> inputs, String input) {
        input = input.trim();
        if (!input.isEmpty()) {
            inputs.add(input);
        }
    }

    private static Project createProject(ClassLoader classLoader, String rootDirectory, String buildDirectory, String email, String auth) throws IOException {
        Project project = new Project(classLoader, new DefaultFileSystem(), rootDirectory, buildDirectory, new BobTempDirectory());
        project.setOption("email", email);
        project.setOption("auth", auth);

        return project;
    }

    public static String logExceptionToString(int severity, IResource res, int line, String message)
    {
        String resourceString = "unspecified";
        if (res != null) {
            resourceString = res.toString();
        }
        String strSeverity = "ERROR";
        if (severity == MultipleCompileException.Info.SEVERITY_INFO)
            strSeverity = "INFO";
        else if (severity == MultipleCompileException.Info.SEVERITY_WARNING)
            strSeverity = "WARNING";
        return String.format("%s: %s:%d: '%s'\n", strSeverity, resourceString, line, message);
    }

    private static void setupProject(Project project, boolean resolveLibraries, IProgress progress) throws IOException, LibraryException, CompileExceptionError {
        try (progress) {
            project.loadProjectFile(false);
            BobProjectProperties projectProperties = project.getProjectProperties();
            String[] dependencies = projectProperties.getStringArrayValue("project", "dependencies");
            project.setLibUrls(Arrays.stream(dependencies).map(URI::create).toList());
            List<Result> resolvedDependencies;
            if (resolveLibraries) {
                TimeProfiler.start("Resolve libs");
                resolvedDependencies = project.resolveLibUrls(progress);
                TimeProfiler.stop();
            } else {
                resolvedDependencies = Library.cached(project.getLibUris(), Paths.get(project.getLibPath()));
            }
            project.mount(new ClassLoaderResourceScanner(), resolvedDependencies);
        }
    }

    private static void validateChoices(String optionName, String value, List<String> validChoices) throws OptionValidationException {
        if (!validChoices.contains(value)) {
            System.out.printf("%s option must be one of: ", optionName);
            for (String choice : validChoices) {
                System.out.printf("%s, ", choice);
            }
            System.out.print("\n");
            throw new OptionValidationException(1);
        }
    }

    private static void validateChoicesList(Project project, String optionName, String[] validChoices) throws OptionValidationException {
        String str = project.option(optionName, "");
        String[] values = str.split(",");
        for (String value : values) {
            validateChoices(optionName, value, Arrays.asList(validChoices));
        }
    }

    public static boolean isPowerOfTwo(int x)
    {
        // First x in the below expression is
        // for the case when x is 0
        return x != 0 && ((x & (x - 1)) == 0);
    }

    private static StringBuilder parseMultipleException(MultipleCompileException e, boolean verbose) {
        StringBuilder errors = new StringBuilder();
        errors.append("\n");
        for (MultipleCompileException.Info info : e.issues)
        {
            errors.append(logExceptionToString(info.getSeverity(), info.getResource(), info.getLineNumber(), info.getMessage())).append("\n");
        }

        String msg = String.format("For the full log, see %s (or add -v)\n", e.getLogPath());
        errors.append(msg);

        if (verbose) {
            errors.append("\nFull log: \n").append(e.getRawLog()).append("\n");
        }
        return errors;
    }

    public static boolean isCause(Class<? extends Throwable> expected, Throwable exc) {
       return expected.isInstance(exc) || (exc != null && isCause(expected, exc.getCause()));
    }

    private static void reserveReportPath(Map<Path, String> destinations, Path path, String description)
            throws IOException, OptionValidationException {
        Path canonicalPath = path.toFile().getCanonicalFile().toPath();
        String previous = destinations.putIfAbsent(canonicalPath, description);
        if (previous != null) {
            System.err.printf("Report output path '%s' is used by %s and %s. Choose different report filenames.%n",
                    canonicalPath, previous, description);
            throw new OptionValidationException(1);
        }
    }

    private static void addReport(Map<Path, String> destinations, Map<Path, ReportFormat> timingReports,
                                  String option, String filename, ReportFormat format, boolean includeExcluded)
            throws IOException, OptionValidationException {
        if (filename == null) {
            return;
        }
        Path report = Path.of(filename).toAbsolutePath();
        reserveReportPath(destinations, report, option);
        if (includeExcluded) {
            reserveReportPath(destinations, ReportGenerator.excludedOutputPath(report), "the excluded report for " + option);
        }
        reserveReportPath(destinations, TimeProfiler.outputPath(report), "the timing report for " + option);
        timingReports.put(report, format);
    }

    /**
     * Common entry point for both editor and bob
     * @param classLoader may be null
     */
    public static InvocationResult invoke(ClassLoader classLoader, IProgress progress, Map<String, String> internalOptions, String[] args) throws IOException, CompileExceptionError, LibraryException, OptionValidationException {
        try (progress) {
            System.setProperty("java.awt.headless", "true");
            System.setProperty("file.encoding", "UTF-8");

            String cwd = new File(".").getAbsolutePath();

            BuildInputDataCollector.setArgs(args);
            CommandLine cmd = parse(args);
            if (cmd == null) { // nothing to do: requested to print help
                return new InvocationResult(true, Collections.emptyList());
            }
            if (cmd.hasOption("version")) {
                System.out.printf("bob.jar version: %s  sha1: %s  built: %s  channel: %s%n", EngineVersion.version, EngineVersion.sha1, EngineVersion.timestamp, EngineVersion.channel);
                return new InvocationResult(true, Collections.emptyList());
            }
            String buildDirectory = getOptionsValue(cmd, 'o', "build/default");
            String rootDirectory = getOptionsValue(cmd, 'r', cwd);

            Map<String, String> projectOptions = new LinkedHashMap<>();
            if (cmd.hasOption("build-report")) {
                System.out.println("--build-report option is deprecated. Use --build-report-json instead.");
                String path = cmd.getOptionValue("build-report", "report.json");
                if (path.endsWith(".json")) {
                    projectOptions.put("build-report-json", path);
                } else if (path.endsWith(".html")) {
                    projectOptions.put("build-report-html", path);
                }
            }
            for (Option option : cmd.getOptions()) {
                String name = option.getLongOpt();
                projectOptions.put(name, option.hasArg() ? cmd.getOptionValue(name) : "true");
            }
            if (internalOptions != null) {
                projectOptions.putAll(internalOptions);
            }

            List<String> requestedCommands = Arrays.asList(cmd.getArgs());
            boolean hasBuildCommand = requestedCommands.isEmpty() || requestedCommands.contains("build");
            Map<Path, String> reportDestinations = new LinkedHashMap<>();
            Map<Path, ReportFormat> timingReports = new LinkedHashMap<>();
            if (hasBuildCommand) {
                addReport(reportDestinations, timingReports, "--build-report-json", projectOptions.get("build-report-json"), ReportFormat.JSON, true);
                addReport(reportDestinations, timingReports, "--build-report-html", projectOptions.get("build-report-html"), ReportFormat.HTML, true);
            }
            String excludeArchive = projectOptions.get("exclude-archive");
            if (requestedCommands.contains("bundle") && (excludeArchive == null || excludeArchive.equals("false"))) {
                addReport(reportDestinations, timingReports, "--bundle-report-html", projectOptions.get("bundle-report-html"), ReportFormat.HTML, false);
            }

            init();
            PackedResources.unpackAllLibsAsync(Platform.getHostPlatform());

            if (!timingReports.isEmpty()) {
                TimeProfiler.init(timingReports);
            }

            Project project = null;
            try {
                TimeProfiler.start("ParseCommandLine");
                if (cmd.hasOption("debug") && cmd.hasOption("variant")) {
                    System.out.println("-d (--debug) option is deprecated and can't be set together with option --variant");
                    throw new OptionValidationException(1);
                }

                if (cmd.hasOption("debug") && cmd.hasOption("strip-executable")) {
                    System.out.println("-d (--debug) option is deprecated and can't be set together with option --strip-executable");
                    throw new OptionValidationException(1);
                }

                if (cmd.hasOption("exclude-build-folder")) {
                    // Deprecated in 1.5.1. Just a message for now.
                    System.out.println("--exclude-build-folder option is deprecated. Use '.defignore' file instead");
                }

                if (cmd.hasOption("input")) {
                    System.out.println("-i (--input) option is deprecated. Use --root instead.");
                    throw new OptionValidationException(1);
                }

                String[] commands = cmd.getArgs();
                if (commands.length == 0) {
                    commands = new String[]{"build"};
                }

                boolean shouldResolveLibs = false;
                for (String command : commands) {
                    if (command.equals("resolve")) {
                        shouldResolveLibs = true;
                        break;
                    }
                }

                boolean verbose = cmd.hasOption('v');

                LogHelper.setVerboseLogging(verbose);  // It doesn't iterate over all loggers (including the bob logger)
                LogHelper.configureLogger(logger);     // It was created before the log helper was set to be verbose

                String email = getOptionsValue(cmd, 'e', null);
                String auth = getOptionsValue(cmd, 'u', null);
                project = createProject(classLoader, rootDirectory, buildDirectory, email, auth);
                EngineArtifactsProvider.setCacheBase(new File(project.getBuildCachePath()));

                if (cmd.hasOption("settings")) {
                    for (String filepath : cmd.getOptionValues("settings")) {
                        project.addPropertyFile(filepath);
                    }
                }

                if (cmd.hasOption("ne-build-dir")) {
                    for (String filepath : cmd.getOptionValues("ne-build-dir")) {
                        project.addEngineBuildDir(filepath);
                    }
                }

                List<String> buildInputs = getBuildInputs(cmd, rootDirectory);
                if (!buildInputs.isEmpty()) {
                    project.setInputs(buildInputs);
                }

                if (cmd.hasOption("build-server-header")) {
                    for (String header : cmd.getOptionValues("build-server-header")) {
                        project.addBuildServerHeader(header);
                    }
                }
                TimeProfiler.stop();

                var split = progress.split(commands.length + 1L); // + 1 for setup

                TimeProfiler.start("setupProject");
                // resolves libraries and finds all sources
                setupProject(project, shouldResolveLibs, split.subtask());
                TimeProfiler.stop();

                TimeProfiler.start("setOptions");
                if (!cmd.hasOption("defoldsdk")) {
                    project.setOption("defoldsdk", EngineVersion.sha1);
                }

                if (cmd.hasOption("use-vanilla-lua")) {
                    System.out.println("--use-vanilla-lua option is deprecated. Use --use-uncompressed-lua-source instead.");
                    project.setOption("use-uncompressed-lua-source", "true");
                }

                if (cmd.hasOption("max-cpu-threads")) {
                    try {
                        Integer.parseInt(cmd.getOptionValue("max-cpu-threads"));
                    } catch (NumberFormatException ex) {
                        System.out.println("`--max-cpu-threads` expects integer value.");
                        ex.printStackTrace();
                        throw new OptionValidationException(1);
                    }
                }

                projectOptions.forEach(project::setOption);

                // Get and set architectures list.
                Platform platform = project.getPlatform();
                String[] architectures = platform.getArchitectures().getDefaultArchitectures();
                List<String> availableArchitectures = Arrays.asList(platform.getArchitectures().getArchitectures());

                if (cmd.hasOption("architectures")) {
                    architectures = cmd.getOptionValue("architectures").split(",");
                }

                if (architectures.length == 0) {
                    System.out.printf("ERROR! --architectures cannot be empty. Available architectures: %s%n", String.join(", ", availableArchitectures));
                    throw new OptionValidationException(1);
                }

                // Remove duplicates and make sure they are all supported for
                // selected platform.
                Set<String> uniqueArchitectures = new HashSet<String>();
                for (String architecture : architectures) {
                    if (!availableArchitectures.contains(architecture)) {
                        System.out.printf("ERROR! %s is not a supported architecture for %s platform. Available architectures: %s%n", architecture, platform.getPair(), String.join(", ", availableArchitectures));
                        throw new OptionValidationException(1);
                    }
                    uniqueArchitectures.add(architecture);
                }

                project.setOption("architectures", String.join(",", uniqueArchitectures));

                if (cmd.hasOption("archive")) {
                    System.out.println("WARNING: --archive is deprecated and ignored. Use the bundle command to create archives.");
                }
                if (cmd.hasOption("liveupdate")) {
                    System.out.println("WARNING: --liveupdate is deprecated. Use --all-packages or --package instead.");
                }
                if (cmd.hasOption("package")) {
                    if (cmd.hasOption("all-packages") || cmd.hasOption("build-input") || cmd.hasOption("build-input-file")) {
                        System.out.println("ERROR: --package cannot be combined with --all-packages, --build-input or --build-input-file.");
                        throw new OptionValidationException(1);
                    }
                    project.setOption("package", String.join(",", cmd.getOptionValues("package")));
                }
                boolean splitPackages = cmd.hasOption("package") || cmd.hasOption("all-packages")
                        || getOptionsValue(cmd, 'l', "no").equals("yes");
                project.setOption("liveupdate", Boolean.toString(splitPackages));

                if (!cmd.hasOption("variant")) {
                    if (cmd.hasOption("debug")) {
                        System.out.println("WARNING option 'debug' is deprecated, use options 'variant' and 'strip-executable' instead.");
                        project.setOption("variant", VARIANT_DEBUG);
                    } else {
                        project.setOption("variant", VARIANT_RELEASE);
                        project.setOption("strip-executable", "true");
                    }
                }

                String variant = project.option("variant", VARIANT_RELEASE);
                if (!(variant.equals(VARIANT_DEBUG) || variant.equals(VARIANT_RELEASE) || variant.equals(VARIANT_HEADLESS))) {
                    System.out.printf("--variant option must be one of %s, %s, or %s%n", VARIANT_DEBUG, VARIANT_RELEASE, VARIANT_HEADLESS);
                    throw new OptionValidationException(1);
                }

                if (cmd.hasOption("texture-profiles")) {
                    // If user tries to set (deprecated) texture-profiles, warn user and set texture-compression instead
                    System.out.println("WARNING option 'texture-profiles' is deprecated, use option 'texture-compression' instead.");
                    String texCompression = cmd.getOptionValue("texture-profiles");
                    if (cmd.hasOption("texture-compression")) {
                        texCompression = "true";
                    }
                    project.setOption("texture-compression", texCompression);
                }

                if (cmd.hasOption("archive-resource-padding")) {
                    String resourcePaddingStr = cmd.getOptionValue("archive-resource-padding");
                    int resourcePadding;
                    try {
                        resourcePadding = Integer.parseInt(resourcePaddingStr);
                    } catch (Exception e) {
                        System.out.printf("Could not parse --archive-resource-padding='%s' into a valid integer\n", resourcePaddingStr);
                        throw new OptionValidationException(1);
                    }

                    if (!isPowerOfTwo(resourcePadding)) {
                        System.out.printf("Argument --archive-resource-padding='%s' isn't a power of two\n", resourcePaddingStr);
                        throw new OptionValidationException(1);
                    }

                    project.setOption("archive-resource-padding", resourcePaddingStr);
                }

                if (project.hasOption("build-artifacts")) {
                    String[] validArtifacts = {"engine", "plugins", "library"};
                    validateChoicesList(project, "build-artifacts", validArtifacts);
                }
                TimeProfiler.stop();

                boolean ret = true;
                StringBuilder errors = new StringBuilder();

                List<TaskResult> result = new ArrayList<>();
                try {
                    result = project.build(split.subtask(commands.length), commands);
                } catch (MultipleCompileException e) {
                    errors = parseMultipleException(e, verbose);
                    ret = false;
                } catch (CompileExceptionError e) {
                    ret = false;
                    if (isCause(MultipleCompileException.class, e)) {
                        errors = parseMultipleException((MultipleCompileException) e.getCause(), verbose);
                    } else {
                        throw e;
                    }
                }
                for (TaskResult taskResult : result) {
                    if (!taskResult.isOk()) {
                        ret = false;
                        String message = taskResult.getMessage();
                        if (message == null || message.isEmpty()) {
                            if (taskResult.getException() != null) {
                                message = taskResult.getException().getMessage();
                            } else {
                                message = "undefined";
                            }
                        }
                        errors.append(String.format("ERROR %s%s %s\n", taskResult.getTask().input(0),
                                (taskResult.getLineNumber() != -1) ? String.format(":%d", taskResult.getLineNumber()) : "",
                                message));
                        if (verbose) {
                            if (taskResult.getException() != null) {
                                errors.append("  ")
                                        .append(taskResult.getException().toString())
                                        .append("\n");
                                StackTraceElement[] elements = taskResult
                                        .getException().getStackTrace();
                                for (StackTraceElement element : elements) {
                                    errors.append("  ").append(element.toString())
                                            .append("\n");
                                }
                            }
                        }
                    }
                }
                if (!ret) {
                    System.out.println("\nThe build failed for the following reasons:");
                    System.out.println(errors);
                }
                return new InvocationResult(ret, result);
            } finally {
                if (project != null) {
                    project.dispose();
                }
                TimeProfiler.createReport();
            }
        }
    }

    private static void logErrorAndExit(Exception e) {
        String message = e.getMessage();
        logger.severe(message != null ? message : e.toString());
        Throwable cause = e.getCause();
        if (cause != null) {
            for (int i = 0; cause != null; ++i) {
                logger.severe("Cause:%d: %s", i, cause.toString());
                StackTraceElement[] stackTrace = cause.getStackTrace();
                for (StackTraceElement element : stackTrace) {
                    logger.severe(element.toString());
                }
                cause = cause.getCause();
            }
        } else {
            StackTraceElement[] stackTrace = e.getStackTrace();
            for (StackTraceElement element : stackTrace) {
                logger.severe(element.toString());
            }
        }
        logger.severe(message != null ? message : e.toString(), e);
        System.exit(1);
    }

    public static void main(String[] args) throws IOException, CompileExceptionError, URISyntaxException, LibraryException {
        try {
            boolean success = invoke(null, Progress.console(), null, args).success;
            System.exit(success ? 0 : 1);
        } catch (OptionValidationException e) {
            System.exit(e.exitCode);
        } catch (CompileExceptionError e) {
            if (e.getResource() != null && e.getCause() == null && !logger.isLoggable(Level.FINE)) {
                System.err.print(logExceptionToString(MultipleCompileException.Info.SEVERITY_ERROR,
                        e.getResource(), e.getLineNumber(), e.getMessage()));
                System.exit(1);
            } else {
                logErrorAndExit(e);
            }
        } catch (Exception e) {
            logErrorAndExit(e);
        }
    }

    private static String getOptionsValue(CommandLine cmd, char o, String defaultValue) {
        String value = defaultValue;

        if (cmd.hasOption(o)) {
            value = cmd.getOptionValue(o);
        }
        return value;
    }
}
