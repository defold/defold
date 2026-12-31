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

package com.dynamo.bob.bundle;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.BufferedWriter;
import java.io.FileWriter;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Enumeration;
import java.util.Hashtable;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.HashSet;
import java.security.KeyStore;

import org.apache.commons.io.FileUtils;
import org.apache.commons.io.FilenameUtils;

import com.dynamo.bob.Bob;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Platform;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.pipeline.ExtenderUtil;
import com.dynamo.bob.pipeline.ShaderCompilers;
import com.dynamo.bob.logging.Logger;
import com.dynamo.bob.util.BobProjectProperties;
import com.dynamo.bob.util.Exec.Result;
import com.dynamo.bob.util.TimeProfiler;

import com.dynamo.bob.tools.AndroidTools;
import com.dynamo.bob.tools.ToolsHelper;

@BundlerParams(platforms = {"armv7-android", "arm64-android", "x86_64-android"})
public class AndroidBundler implements IBundler {
    private static Logger logger = Logger.getLogger(AndroidBundler.class.getName());

    private static final String VKQUALITY_DATA_FILE = "vkqualitydata.vkq";

    private static Hashtable<Platform, String> platformToLibMap = new Hashtable<Platform, String>();
    static {
        platformToLibMap.put(Platform.Armv7Android, "armeabi-v7a");
        platformToLibMap.put(Platform.Arm64Android, "arm64-v8a");
        platformToLibMap.put(Platform.X86_64Android, "x86_64");
    }

    private void logResourceMap(Map<String, IResource> map) {
        for (String key : map.keySet()) {
            IResource value = map.get(key);
            logger.info("key = " + key + " value = " + value);
        }
    }

    private File createDir(File parent, String child) throws IOException {
        File dir = new File(parent, child);
        dir.mkdirs();
        return dir;
    }

    private File createDir(String parent, String child) throws IOException {
        return createDir(new File(parent), child);
    }

    private String readFile(String path) throws IOException {
        byte[] encoded = Files.readAllBytes(Paths.get(path));
        return new String(encoded, StandardCharsets.UTF_8);
    }

    private void createFile(String path, String content) throws IOException {
        FileUtils.writeStringToFile(new File(path), content);
    }

    /**
     * Get keystore. If none is provided a debug keystore will be generated in the project root and used
     * when bundling.
     * https://stackoverflow.com/a/4055893/1266551
     */
    private String getKeystore(Project project) throws IOException {
        String keystore = project.option("keystore", "");
        if (keystore.length() == 0) {
            File keystoreFile = new File(project.getRootDirectory(), "debug.keystore");
            keystore = keystoreFile.getAbsolutePath();
            String keystoreAlias = "androiddebugkey";
            String keystorePassword = "android";
            String keystorePasswordFile = new File(project.getRootDirectory(), "debug.keystore.pass.txt").getAbsolutePath();
            if (!keystoreFile.exists()) {
                AndroidTools.exec(ToolsHelper.getJavaBinFile("keytool"),
                        "-genkey",
                        "-v",
                        "-noprompt",
                        "-dname", "CN=Android, OU=Debug, O=Android, L=Unknown, ST=Unknown, C=US",
                        "-keystore", keystore,
                        "-storepass", keystorePassword,
                        "-alias", keystoreAlias,
                        "-keyalg", "RSA",
                        "-validity", "14000");
                createFile(keystorePasswordFile, keystorePassword);
            }

            project.setOption("keystore", keystore);
            project.setOption("keystore-pass", keystorePasswordFile);
            project.setOption("keystore-alias", keystoreAlias);
        }
        return keystore;
    }


    /**
     * Get keystore password. This loads the keystore password file and returns
     * the password stored in the file.
     */
    private String getKeystorePassword(Project project) throws IOException, CompileExceptionError {
        return readFile(getKeystorePasswordFile(project)).trim();
    }

    /**
     * Get keystore password file.
     */
    private String getKeystorePasswordFile(Project project) throws IOException, CompileExceptionError {
        String keystorePassword = project.option("keystore-pass", "");
        if (keystorePassword.length() == 0) {
            throw new CompileExceptionError("No keystore password");
        }
        return keystorePassword;
    }

    /**
     * Get keystore alias. The keystore alias can either be a keystore alias
     * provided as a project option or the first alias in the keystore.
     */
    private String getKeystoreAlias(Project project) throws IOException, CompileExceptionError {
        String keystorePath = getKeystore(project);
        String keystorePassword = getKeystorePassword(project);
        String alias = project.option("keystore-alias", "");
        if (alias.length() == 0) {
            try (FileInputStream is = new FileInputStream(keystorePath)) {
                KeyStore keystore = KeyStore.getInstance(KeyStore.getDefaultType());
                keystore.load(is, keystorePassword.toCharArray());
                Enumeration<String> enumeration = keystore.aliases();
                alias = enumeration.nextElement();
            } catch (Exception e) {
                throw new CompileExceptionError("Unable to find keystore alias", e);
            }
        }
        return alias;
    }

    /**
     * Get key password. This loads the key password file and returns
     * the password stored in the file.
     */
    private String getKeyPassword(Project project) throws IOException, CompileExceptionError {
        return readFile(getKeyPasswordFile(project)).trim();
    }

    /**
     * Get key password file. Uses the keystore password file if none specified
     */
    private String getKeyPasswordFile(Project project) throws IOException, CompileExceptionError {
        String keyPassword = project.option("key-pass", "");
        if (keyPassword.length() == 0) {
            return getKeystorePasswordFile(project);
        }
        return keyPassword;
    }

    private String getProjectTitle(Project project) {
        BobProjectProperties projectProperties = project.getProjectProperties();
        String title = projectProperties.getStringValue("project", "title", "Unnamed");
        return title;
    }

    private String getBinaryNameFromProject(Project project) {
        String title = getProjectTitle(project);
        String exeName = BundleHelper.projectNameToBinaryName(title);
        return exeName;
    }

    private List<Platform> getArchitectures(Project project) {
        return Platform.getArchitecturesFromString(project.option("architectures", ""), Platform.Armv7Android);
    }

    private Platform getFirstPlatform(Project project) {
        return getArchitectures(project).get(0);
    }

    private void stripBinary(Project project, File binary, ICanceled canceled) throws IOException, CompileExceptionError {
        final boolean strip_executable = project.hasOption("strip-executable");
        if (strip_executable) {
            // llvm-strip reads every Android ABI, so a single tool covers armv7/arm64/x86_64
            String stripToolName = "strip_android";
            String stripTool = Bob.getExe(Platform.getHostPlatform(), stripToolName);
            AndroidTools.exec(stripTool, binary.getAbsolutePath());
            BundleHelper.throwIfCanceled(canceled);
        }
    }

    /**
     * Copy an engine binary to a destination file
     */
    private void copyEngineBinary(Project project, Platform architecture, File dest, ICanceled canceled) throws IOException, CompileExceptionError {
        // vanilla or extender exe?
        List<File> bundleExe = ExtenderUtil.getNativeExtensionEngineBinaries(project, architecture);
        if (bundleExe == null) {
            final String variant = project.option("variant", Bob.VARIANT_RELEASE);
            bundleExe = Bob.getDefaultDmengineFiles(architecture, variant);
        }

        // copy the exe
        File exe = bundleExe.get(0);
        FileUtils.copyFile(exe, dest);
        BundleHelper.throwIfCanceled(canceled);
    }

    /**
     * Get a list of assets from the build server to include in the aab.
     * The assets originate from resolved gradle dependencies (.aar files)
     */
    private ArrayList<File> getExtenderAssets(Project project) throws IOException {
        final String extenderExeDir = project.getBinaryOutputDirectory();
        ArrayList<File> assets = new ArrayList<File>();
        for (Platform architecture : getArchitectures(project)) {
            File assetsDir = new File(FilenameUtils.concat(extenderExeDir, FilenameUtils.concat(architecture.getExtenderPair(), "assets")));
            if (assetsDir.exists()) {
                for (String file : assetsDir.list()) {
                    assets.add(new File(assetsDir, file));
                }
            }
        }
        return assets;
    }

    /**
     * Get a list of dex files to include in the aab
     */
    private ArrayList<File> getClassesDex(Project project) throws IOException {
        ArrayList<File> classesDex = new ArrayList<>();
        boolean hasExtensions = ExtenderUtil.hasNativeExtensions(project, getFirstPlatform(project));

        final String extenderExeDir = project.getBinaryOutputDirectory();
        for (Platform architecture : getArchitectures(project)) {
            if (!hasExtensions) {
                if (classesDex.isEmpty()) {
                    classesDex.add(new File(Bob.getPath("lib/classes.dex")));
                }
            } else {
                logger.info("Using extender binary for architecture: " + architecture.toString());
                if (classesDex.isEmpty()) {
                    int i = 1;
                    while (true) {
                        String name = i == 1 ? "classes.dex" : String.format("classes%d.dex", i);
                        ++i;

                        File f = new File(FilenameUtils.concat(extenderExeDir, FilenameUtils.concat(architecture.getExtenderPair(), name)));
                        if (!f.exists())
                            break;
                        classesDex.add(f);
                    }
                }
            }
        }
        return classesDex;
    }

    private File getMetaInfFolder(Project project) throws IOException {
        List<File> result = new ArrayList<>();
        final String binDir = project.getBinaryOutputDirectory();
        // take here only one platform because for META-INF doesn't matter which platform is used for build native part
        Platform platform = getFirstPlatform(project);
        String archFolder = FilenameUtils.concat(binDir, platform.getExtenderPair());
        return Path.of(archFolder, "META-INF").toFile();
    }

    private List<String> trim(List<String> strings) {
        strings.replaceAll(String::trim);
        return strings;
    }

    private void copyBundleResources(Project project, File outDir) throws CompileExceptionError {
        List<String> bundleResourcesPaths = trim(Arrays.asList(project.getProjectProperties().getStringValue("project", "bundle_resources", "").split(",")));
        List<String> bundleExcludeList = trim(Arrays.asList(project.getProjectProperties().getStringValue("project", "bundle_exclude_resources", "").split(",")));

        Set<String> set = new HashSet<>();
        set.addAll(Arrays.asList(Platform.Armv7Android.getExtenderPaths()));
        set.addAll(Arrays.asList(Platform.Arm64Android.getExtenderPaths()));
        set.addAll(Arrays.asList(Platform.X86_64Android.getExtenderPaths()));
        List<String> platformFolders = new ArrayList<String>(set);

        for (String bundleResourcesPath : bundleResourcesPaths) {
            if (bundleResourcesPath.length() > 0) {
                for (String platformFolder : platformFolders) {
                    String platformPath = FilenameUtils.concat(bundleResourcesPath, platformFolder + "/res/");
                    if (ExtenderUtil.isAndroidAssetDirectory(project, platformPath)) {
                        Map<String, IResource> projectBundleResources = ExtenderUtil.collectResources(project, platformPath, bundleExcludeList);
                        ExtenderUtil.storeResources(outDir, projectBundleResources);
                    }
                }
            }
        }
    }

    private File getRequiredBobFile(String path) throws CompileExceptionError {
        try {
            return new File(Bob.getPath(path));
        } catch (RuntimeException e) {
            throw new CompileExceptionError("Required Android bundle file '" + path + "' is missing from Bob", e);
        }
    }

    public static boolean usesVkQuality(Project project) {
        String shaderAdapters = project.option(ShaderCompilers.SHADER_ADAPTERS_OPTION, null);
        if (shaderAdapters == null) {
            return true;
        }
        boolean hasVulkanAdapter = false;
        boolean hasOpenGlesAdapter = false;
        for (String shaderAdapter : shaderAdapters.split(",")) {
            String adapter = shaderAdapter.trim();
            if (ShaderCompilers.SHADER_ADAPTER_VULKAN.equals(adapter)) {
                hasVulkanAdapter = true;
            } else if (ShaderCompilers.SHADER_ADAPTER_OPENGLES.equals(adapter)) {
                hasOpenGlesAdapter = true;
            }
        }
        return hasVulkanAdapter && hasOpenGlesAdapter;
    }

    static void copyVkQualityDataFile(Project project, File assetsDir, ICanceled canceled) throws IOException, CompileExceptionError {
        IResource dataFile = project.getResource("android", "vkquality_database");
        File dest = new File(assetsDir, VKQUALITY_DATA_FILE);
        logger.info("Copying VkQuality data " + dataFile.getPath() + " to " + dest);
        ExtenderUtil.writeResourceToFile(dataFile, dest);
        BundleHelper.throwIfCanceled(canceled);
    }

    private File copyVkQualityLibrary(Project project, Platform architecture, File libDir, ICanceled canceled) throws IOException, CompileExceptionError {
        String architectureLibName = platformToLibMap.get(architecture);
        File library = getRequiredBobFile(FilenameUtils.concat("libexec/" + architecture.getExtenderPair(), "libvkquality.so"));
        File architectureDir = createDir(libDir, architectureLibName);
        File dest = new File(architectureDir, library.getName());
        logger.info("Copying VkQuality library " + library + " to " + dest);
        FileUtils.copyFile(library, dest);
        BundleHelper.throwIfCanceled(canceled);
        return dest;
    }

    /**
     * Copy local Android resources such as icons and bundle resources
     */
    private File copyLocalResources(Project project, File outDir, BundleHelper helper, ICanceled canceled) throws IOException, CompileExceptionError {
        File androidResDir = createDir(outDir, "res");

        File resDir = new File(androidResDir, "com.defold.android");
        resDir.mkdirs();
        BundleHelper.createAndroidResourceFolders(resDir);
        helper.copyAndroidIcons(resDir);
        helper.copyAndroidPushIcons(resDir);

        File bundleResourceDestDir = new File(androidResDir, project.getProjectProperties().getStringValue("android", "package"));
        bundleResourceDestDir.mkdirs();
        copyBundleResources(project, bundleResourceDestDir);

        return androidResDir;
    }

    /**
     * Compile android resources into "flat" files
     * https://developer.android.com/studio/build/building-cmdline#compile_and_link_your_apps_resources
     */
    private File compileResources(Project project, File androidResDir, ICanceled canceled) throws CompileExceptionError {
        logger.info("Compiling resources from " + androidResDir.getAbsolutePath());
        try {
            // compile the resources using aapt2 to flat format files
            File compiledResourcesDir = project.createTempDirectory("compiled_resources");

            // compile the resources for each package
            for (File packageDir : androidResDir.listFiles(File::isDirectory)) {
                File compiledResourceDir = createDir(compiledResourcesDir, packageDir.getName());

                List<String> args = new ArrayList<String>();
                args.add("compile");
                args.add("-o");
                args.add(compiledResourceDir.getAbsolutePath());
                args.add("--dir");
                args.add(packageDir.getAbsolutePath());

                logger.info("Compiling " + packageDir.getAbsolutePath() + " to " + compiledResourceDir.getAbsolutePath());
                AndroidTools.aapt2(args);
                BundleHelper.throwIfCanceled(canceled);
            }

            return compiledResourcesDir;
        } catch (Exception e) {
            throw new CompileExceptionError("Failed compiling Android resources", e);
        }
    }


    /**
     * Create apk from compiled resources and manifest file.
     * https://developer.android.com/studio/build/building-cmdline#compile_and_link_your_apps_resources
     */
    private File linkResources(Project project, File outDir, File compiledResourcesDir, File manifestFile, ICanceled canceled) throws CompileExceptionError {
        logger.info("Linking resources from " + compiledResourcesDir.getAbsolutePath());
        try {
            File aabDir = new File(outDir, "aab");
            File apkDir = createDir(aabDir, "aapt2/apk");
            File outApk = new File(apkDir, "output.apk");

            List<String> args = new ArrayList<String>();
            args.add("link");
            args.add("--proto-format");
            args.add("-o");
            args.add(outApk.getAbsolutePath());
            args.add("-I");
            args.add(Bob.getPath("lib/android.jar"));
            args.add("--manifest");
            args.add(manifestFile.getAbsolutePath());
            args.add("--auto-add-overlay");

            // write compiled resource list to a txt file
            StringBuilder sb = new StringBuilder();
            for (File resDir : compiledResourcesDir.listFiles(File::isDirectory)) {
                for (File file : resDir.listFiles()) {
                    if (file.getAbsolutePath().endsWith(".flat")) {
                        sb.append(file.getAbsolutePath()).append(" ");
                    }
                }
            }
            File resourceList = new File(aabDir, "compiled_resources.txt");
            try (BufferedWriter writer = new BufferedWriter(new FileWriter(resourceList))) {
                writer.write(sb.toString());
            }
            args.add("-R");
            args.add("@" + resourceList.getAbsolutePath());

            AndroidTools.aapt2(args);

            BundleHelper.throwIfCanceled(canceled);
            return outApk;
        } catch (Exception e) {
            throw new CompileExceptionError("Failed linking resources", e);
        }
    }


    /**
     * Package pre-compiled code and resources
     * https://developer.android.com/studio/build/building-cmdline#package_pre-compiled_code_and_resources
     */
    private File createAppBundleBaseZip(Project project, File outDir, File apk, ICanceled canceled) throws CompileExceptionError {
        logger.info("Creating AAB base.zip");
        try {
            File aabDir = new File(outDir, "aab");

            // unzip the generated apk
            File apkUnzipDir = createDir(aabDir, "apk");
            BundleHelper.unzip(new FileInputStream(apk), apkUnzipDir.toPath());

            // create folder structure for the base.zip AAB module
            // https://developer.android.com/guide/app-bundle#aab_format
            File baseDir = createDir(aabDir, "base");
            File dexDir = createDir(baseDir, "dex");
            File assetsDir = createDir(baseDir, "assets");
            File rootDir = createDir(baseDir, "root");
            File libDir = createDir(baseDir, "lib");

            copyCompiledResources(apkUnzipDir, baseDir);
            BundleHelper.throwIfCanceled(canceled);

            // copy classes.dex
            ArrayList<File> classesDex = getClassesDex(project);
            for (File classDex : classesDex) {
                logger.info("Copying dex to " + classDex);
                FileUtils.copyFile(classDex, new File(dexDir, classDex.getName()));
                BundleHelper.throwIfCanceled(canceled);
            }

            // copy META-INF files
            File metaInfFolder = getMetaInfFolder(project);
            if (metaInfFolder.exists()) {
                FileUtils.copyDirectoryToDirectory(metaInfFolder, rootDir);
            }

            // copy extension and bundle resources
            Map<String, IResource> bundleResources = ExtenderUtil.collectBundleResources(project, getArchitectures(project));
            final String assetsPath = "assets/";
            final String libPath = "lib/";
            final String resPath = "res/";
            for (String filename : bundleResources.keySet()) {
                IResource resource = bundleResources.get(filename);
                // remove initial file separator if it exists
                if (filename.startsWith("/")) {
                    filename = filename.substring(1);
                }
                // files starting with "res/" are supplied by the compiled resource archive
                if (filename.startsWith(resPath)) {
                    continue;
                }
                // files starting with "assets/" and "lib/" should be copied as-is to their respective dirs
                // other files should be copied to the root/ dir
                File file = null;
                if (filename.startsWith(assetsPath) || filename.startsWith(libPath)) {
                    file = new File(baseDir, filename);
                } else {
                    file = new File(rootDir, filename);
                }
                logger.info("Copying resource '" + filename + "' to " + file);
                ExtenderUtil.writeResourceToFile(resource, file);
                BundleHelper.throwIfCanceled(canceled);
            }
            if (BundleHelper.isArchiveIncluded(project)) {
                // copy Defold archive files to the assets/ dir
                File buildDir = new File(project.getRootDirectory(), project.getBuildDirectory());
                for (String name : BundleHelper.getArchiveFilenames(buildDir)) {
                    File source = new File(buildDir, name);
                    File dest = new File(assetsDir, name);
                    logger.info("Copying asset " + source + " to " + dest);
                    FileUtils.copyFile(source, dest);
                    BundleHelper.throwIfCanceled(canceled);
                }
            }
            // copy assets from extender (from resolved gradle dependencies)
            for (File asset : getExtenderAssets(project)) {
                File dest = new File(assetsDir, asset.getName());
                logger.info("Copying asset " + asset + " to " + dest);
                if (asset.isDirectory()) {
                    FileUtils.copyDirectory(asset, dest);
                } else {
                    FileUtils.copyFile(asset, dest);
                }
                BundleHelper.throwIfCanceled(canceled);
            }

            boolean vkQualityEnabled = usesVkQuality(project);
            if (vkQualityEnabled) {
                copyVkQualityDataFile(project, assetsDir, canceled);
            } else {
                logger.info("Skipping VkQuality data because Vulkan does not need runtime backend selection");
            }

            // copy engine
            final String exeName = getBinaryNameFromProject(project);
            for (Platform architecture : getArchitectures(project)) {
                File architectureDir = createDir(libDir, platformToLibMap.get(architecture));
                File dest = new File(architectureDir, "lib" + exeName + ".so");
                logger.info("Copying engine to " + dest);
                copyEngineBinary(project, architecture, dest, canceled);
                stripBinary(project, dest, canceled);

                if (vkQualityEnabled) {
                    File libdest = copyVkQualityLibrary(project, architecture, libDir, canceled);
                    stripBinary(project, libdest, canceled);
                } else {
                    logger.info("Skipping VkQuality library for " + architecture + " because Vulkan does not need runtime backend selection");
                }
            }

            // copy shared libraries (from dependency.aar/jni/<arch>/<name>.so)
            if (ExtenderUtil.hasNativeExtensions(project, getFirstPlatform(project))) {
                final Platform platform = getFirstPlatform(project);
                File jniDir = new File(project.getRootDirectory(), "build/" + platform.getExtenderPair() + "/jni");
                if (jniDir.exists()) {
                    // the jni folder may include the following sub-folders:
                    // - arm64-v8a
                    // - armeabi-v7a
                    // - x86
                    // - x86_64
                    // - include
                    // we only copy files from the two architectures we support
                    for (Platform platformArchitecture : getArchitectures(project)) {
                        String architectureLibName = platformToLibMap.get(platformArchitecture);
                        File architectureDir = new File(jniDir, architectureLibName);
                        if (architectureDir.exists()) {
                            File dest = new File(libDir, architectureLibName);
                            logger.info("Copying shared library dir " + architectureDir + " to " + dest);
                            FileUtils.copyDirectory(architectureDir, dest);
                        }
                    }
                }
            }

            // copy shared libraries (third-party from extensions)
            for (Platform platformArchitecture : getArchitectures(project)) {
                String architectureLibName = platformToLibMap.get(platformArchitecture);
                File binaryDir = new File(FilenameUtils.concat(project.getBinaryOutputDirectory(),
                        platformArchitecture.getExtenderPair()));
                File destDir = new File(libDir, architectureLibName);

                BundleHelper.copySharedLibraries(platformArchitecture, binaryDir, destDir, path -> {
                    String filename = path.getFileName().toString();
                    String pathStr = path.toString();

                    // Skip libdmengine.so, libdmengine_release.so etc
                    // In a build without native extensions we will download
                    // dmengine if it doesn't exist in bob.jar (see the two
                    // methods getDefaultDmengineFiles() and downloadExes() in
                    // EngineArtifactsProvider.java)
                    if (filename.contains("dmengine")) {
                        return false;
                    }

                    // Skip JNI files (handled separately above)
                    if (pathStr.contains("/jni/") || pathStr.contains("\\jni\\")) {
                        return false;
                    }

                    logger.info("Copying shared library " + filename);
                    return true;
                });
                BundleHelper.throwIfCanceled(canceled);
            }

            // create base.zip
            File baseZip = new File(aabDir, "base.zip");
            logger.info("Zipping " + baseDir + " to " + baseZip);
            if (baseZip.exists()) {
                baseZip.delete();
            }
            baseZip.createNewFile();
            TimeProfiler.start("Create base zip");
            ZipUtil.zipDirRecursive(baseDir, baseZip, canceled);
            TimeProfiler.stop();
            BundleHelper.throwIfCanceled(canceled);
            return baseZip;
        } catch (Exception e) {
            throw new CompileExceptionError("Failed creating AAB base.zip. Cause: " + String.valueOf(e.getMessage()), e);
        }
    }

    static void copyCompiledResources(File apkDir, File baseDir) throws IOException {
        FileUtils.copyFile(new File(apkDir, "AndroidManifest.xml"), new File(baseDir, "manifest/AndroidManifest.xml"));
        FileUtils.copyFile(new File(apkDir, "resources.pb"), new File(baseDir, "resources.pb"));

        // R8 can remove every file resource while retaining values in resources.pb.
        File resourcesDir = new File(apkDir, "res");
        if (resourcesDir.isDirectory()) {
            FileUtils.copyDirectory(resourcesDir, new File(baseDir, "res"));
        }
    }

    /**
     * Build the app bundle using bundletool
     * https://developer.android.com/studio/build/building-cmdline#build_your_app_bundle_using_bundletool
     * https://github.com/google/bundletool/blob/master/src/main/proto/config.proto
     */
    private File createBundle(Project project, File outDir, File baseZip, ICanceled canceled) throws CompileExceptionError {
        logger.info("Creating Android Application Bundle");
        try {
            BobProjectProperties projectProperties = project.getProjectProperties();
            Boolean extractNativeLibs = projectProperties.getBooleanValue("android", "extract_native_libs");

            File baseAab = new File(outDir, getBinaryNameFromProject(project) + ".aab");

            File aabDir = new File(outDir, "aab");
            File baseConfig = new File(aabDir, "BundleConfig.json");
            try (BufferedWriter writer = new BufferedWriter(new FileWriter(baseConfig))) {
                String uncompressedGlob = "\"assets/game.arcd\",\"assets/**/*.zip\"";
                if (!extractNativeLibs) {
                    uncompressedGlob += ",";
                    uncompressedGlob += "\"lib/**/*.so\"";
                }
                writer.write("{\"compression\":{\"uncompressedGlob\": [" + uncompressedGlob + "]}}");
            }

            List<String> args = new ArrayList<String>();
            args.add("build-bundle");
            args.add("--modules");
            args.add(baseZip.getAbsolutePath());
            args.add("--output");
            args.add(baseAab.getAbsolutePath());
            args.add("--config");
            args.add(baseConfig.getAbsolutePath());

            AndroidTools.bundletool(args);

            BundleHelper.throwIfCanceled(canceled);
            return baseAab;
        } catch (Exception e) {
            throw new CompileExceptionError("Failed creating Android Application Bundle", e);
        }
    }

    /**
     * Sign file using jarsigner and keystore
     */
    private void signFile(Project project, File signFile, ICanceled canceled) throws IOException, CompileExceptionError {
        logger.info("Sign " + signFile);
        BundleHelper.throwIfCanceled(canceled);

        String keystore = getKeystore(project);
        String keystorePassword = getKeystorePassword(project);
        String keystoreAlias = getKeystoreAlias(project);
        String keyPassword = getKeyPassword(project);

        List<String> args = new ArrayList<String>();
        args.add("-verbose");
        args.add("-keystore");
        args.add(keystore);
        args.add("-storepass");
        args.add(keystorePassword);
        args.add("-keypass");
        args.add(keyPassword);
        args.add(signFile.getAbsolutePath());
        args.add(keystoreAlias);

        AndroidTools.jarsigner(args);
    }

    /**
     * Copy debug symbols
     */
    static void copyR8Mapping(File extenderExeDir, Platform architecture, File symbolsDir) throws IOException {
        File r8Mapping = Path.of(extenderExeDir.getPath(), architecture.getExtenderPair(), "mapping.txt").toFile();
        if (r8Mapping.exists()) {
            File symbolMapping = new File(symbolsDir, r8Mapping.getName());
            FileUtils.copyFile(r8Mapping, symbolMapping);
        }
    }

    private void copySymbols(Project project, File outDir, ICanceled canceled) throws IOException, CompileExceptionError {
        final boolean hasSymbols = project.hasOption("with-symbols");
        if (!hasSymbols) {
            return;
        }
        File symbolsDir = new File(outDir, getBinaryNameFromProject(project) + ".apk.symbols");
        symbolsDir.mkdirs();
        File symbolsLibDir = new File(symbolsDir, "lib");
        final String exeName = getBinaryNameFromProject(project);
        final String extenderExeDir = project.getBinaryOutputDirectory();
        final List<Platform> architectures = getArchitectures(project);
        final String variant = project.option("variant", Bob.VARIANT_RELEASE);
        for (Platform architecture : architectures) {
            File symbolExe = new File(symbolsLibDir, FilenameUtils.concat(platformToLibMap.get(architecture), "lib" + exeName + ".so"));
            logger.info("Copy debug symbols " + symbolExe);
            copyEngineBinary(project, architecture, symbolExe, canceled);

            boolean vkQualityEnabled = usesVkQuality(project);
            if (vkQualityEnabled) {
                copyVkQualityLibrary(project, architecture, symbolsLibDir, canceled);
            }
        }

        copyR8Mapping(new File(extenderExeDir), architectures.get(0), symbolsDir);
    }

    /**
     * Cleanup bundle folder from intermediate folders and artifacts.
     */
    private void cleanupBundleFolder(Project project, File outDir, ICanceled canceled) throws IOException, CompileExceptionError {
        logger.info("Cleanup bundle folder");
        BundleHelper.throwIfCanceled(canceled);

        FileUtils.deleteDirectory(new File(outDir, "aab"));
        FileUtils.deleteDirectory(new File(outDir, "res"));
    }

    private File createAAB(Project project, File outDir, BundleHelper helper, ICanceled canceled) throws IOException, CompileExceptionError {
        BundleHelper.throwIfCanceled(canceled);

        // Native extension builds provide compiledresources.apk and skip the local aapt2 path that
        // normally initializes AndroidTools. Initialize explicitly so packed Android resources such
        // as VkQuality native libraries are extracted before Bob.getPath() lookups below.
        AndroidTools.init();

        final Platform platform = getFirstPlatform(project);

        File apk;
        if (ExtenderUtil.hasNativeExtensions(project, platform)) {
            apk = new File(project.getRootDirectory(), "build/" + platform.getExtenderPair() + "/compiledresources.apk");
        } else {
            // STEP 1. copy android resources (icons, extension resources and manifest)
            // if bundling for both arm64 and armv7 we copy resources from one of the
            // architectures (it doesn't matter which one)
            File manifestFile = helper.copyOrWriteManifestFile(platform, outDir);
            File androidResDir = copyLocalResources(project, outDir, helper, canceled);

            // STEP 2. Use aapt2 to compile resources (to *.flat files)
            File compiledResDir = compileResources(project, androidResDir, canceled);

            // STEP 3. Use aapt2 to create an APK containing resource files in protobuf format
            apk = linkResources(project, outDir, compiledResDir, manifestFile, canceled);
        }

        // STEP 4. Extract protobuf files from the APK and create base.zip (manifest, assets, dex, res, lib, *.pb etc)
        File baseZip = createAppBundleBaseZip(project, outDir, apk, canceled);

        // STEP 5. Use bundletool to create AAB from base.zip
        File baseAab = createBundle(project, outDir, baseZip, canceled);

        //STEP 6. Sign AAB file
        signFile(project, baseAab, canceled);

        // STEP 7. Copy debug symbols
        copySymbols(project, outDir, canceled);

        // STEP 8. Cleanup bundle folder from intermediate folders and artifacts.
        cleanupBundleFolder(project, outDir, canceled);

        return baseAab;
    }



    private void addApkSigningArgs(Project project, List<String> args) throws IOException, CompileExceptionError {
        args.add("--ks");
        args.add(getKeystore(project));
        args.add("--ks-pass");
        args.add("file:" + getKeystorePasswordFile(project));
        args.add("--ks-key-alias");
        args.add(getKeystoreAlias(project));
        args.add("--key-pass");
        args.add("file:" + getKeyPasswordFile(project));
    }

    /**
     * Create a universal APK set. A universal APK includes all of the app's
     * code and resources such that the APK is compatible with all device
     * configurations the app supports.
     */
    private File createUniversalApks(Project project, File aab, File outDir, ICanceled canceled) throws IOException, CompileExceptionError {
        logger.info("Creating universal APK set");
        String aabPath = aab.getAbsolutePath();
        String name = FilenameUtils.getBaseName(aabPath);
        String apksPath = outDir.getAbsolutePath() + File.separator + name + ".apks";

        List<String> args = new ArrayList<String>();
        args.add("build-apks");
        args.add("--mode");
        args.add("UNIVERSAL");
        args.add("--bundle");
        args.add(aabPath);
        args.add("--output");
        args.add(apksPath);
        addApkSigningArgs(project, args);

        try {
            AndroidTools.bundletool(args);
        } catch (Exception e) {
            String msg = e.getMessage();
            if (msg.contains("java.lang.ArithmeticException: integer overflow")) {
                throw new CompileExceptionError("Failed creating universal APK. APK is too large. " + msg);
            } else {
                throw new CompileExceptionError("Failed creating universal APK. " + msg);
            }
        }
        BundleHelper.throwIfCanceled(canceled);
        return new File(apksPath);
    }


    /**
     * Extract the universal APK from an APK set
     */
    private File extractUniversalApk(File apks, File outDir, ICanceled canceled) throws IOException {
        logger.info("Extracting universal APK from APK set");
        File apksDir = createDir(outDir, "apks");
        BundleHelper.unzip(new FileInputStream(apks), apksDir.toPath());

        File universalApk = new File(apksDir.getAbsolutePath() + File.separator + "universal.apk");
        File apk = new File(outDir.getAbsolutePath() + File.separator + FilenameUtils.getBaseName(apks.getPath()) + ".apk");
        universalApk.renameTo(apk);

        // cleanup
        FileUtils.deleteDirectory(apksDir);

        BundleHelper.throwIfCanceled(canceled);
        return apk;
    }


    private File createAPK(File aab, Project project, File outDir, ICanceled canceled) throws IOException, CompileExceptionError {
        // STEP 1. Create universal APK set
        File apks = createUniversalApks(project, aab, outDir, canceled);

        // STEP 2. Extract universal.apk from APK set
        File apk = extractUniversalApk(apks, outDir, canceled);

        // cleanup
        apks.delete();
        return apk;
    }

    /**
     * Estimate the Google Play download size from the split APKs Google Play would serve,
     * and write it to reportFile. A failure is logged but doesn't fail the bundle.
     */
    private void writeDownloadSizeReport(Project project, File aab, File outDir, File reportFile) {
        if (reportFile.isDirectory()) {
            logger.warning("Skipping Google Play download size estimate: %s is a directory", reportFile.getAbsolutePath());
            return;
        }
        logger.info("Estimating Google Play download size");
        File apks = new File(outDir, FilenameUtils.getBaseName(aab.getPath()) + "-download-size.apks");
        try {
            Files.deleteIfExists(reportFile.toPath());
            List<String> args = new ArrayList<String>();
            args.add("build-apks");
            args.add("--bundle");
            args.add(aab.getAbsolutePath());
            args.add("--output");
            args.add(apks.getAbsolutePath());
            addApkSigningArgs(project, args);
            AndroidTools.bundletool(args);

            Result res = AndroidTools.bundletool(Arrays.asList("get-size", "total", "--apks", apks.getAbsolutePath(), "--dimensions", "ABI"));
            AndroidDownloadSize size = AndroidDownloadSize.parse(new String(res.stdOutErr, StandardCharsets.UTF_8));
            FileUtils.writeStringToFile(reportFile, size.toJson(), StandardCharsets.UTF_8);
            logger.info(size.toLogMessage());
        } catch (Exception e) {
            logger.warning("Failed to estimate Google Play download size: %s", e.getMessage());
        } finally {
            apks.delete();
        }
    }

    public static final String MANIFEST_NAME = "AndroidManifest.xml";

    @Override
    public IResource getManifestResource(Project project, Platform platform) throws IOException {
        return project.getResource("android", "manifest");
    }

    @Override
    public String getMainManifestName(Platform platform) {
        return MANIFEST_NAME;
    }

    @Override
    public String getMainManifestTargetPath(Platform platform) {
        // no need for a path here, we dictate where the file is written anyways with copyOrWriteManifestFile
        return MANIFEST_NAME;
    }

    @Override
    public void updateManifestProperties(Project project, Platform platform,
            BobProjectProperties projectProperties,
            Map<String, Map<String, Object>> propertiesMap,
            Map<String, Object> properties) throws IOException {

        // We copy and resize the default icon in builtins if no other icons are set.
        // This means that the app will always have icons from now on.
        properties.put("has-icons?", true);
        boolean debugEngine = Bob.VARIANT_DEBUG.equals(project.option("variant", Bob.VARIANT_RELEASE));
        properties.put("debug-local-network", debugEngine && projectProperties.getIntValue("android", "target_sdk_version", 0) >= 37);
        if (projectProperties.getBooleanValue("display", "dynamic_orientation", false) == false) {
            Integer displayWidth = projectProperties.getIntValue("display", "width", 960);
            Integer displayHeight = projectProperties.getIntValue("display", "height", 640);
            if ((displayWidth != null & displayHeight != null) && (displayWidth > displayHeight)) {
                properties.put("orientation-support", "userLandscape");
            } else {
                properties.put("orientation-support", "userPortrait");
            }
        } else {
            properties.put("orientation-support", "fullUser");
        }

        // Since we started to always fill in the default values to the project properties
        // it is harder to distinguish what is a user defined value.
        // For certain properties, we'll update them automatically in the build step (unless they already exist in game.project)
        if (projectProperties.isDefault("android", "debuggable")) {
            Map<String, Object> propGroup = propertiesMap.get("android");
            if (propGroup != null && propGroup.containsKey("debuggable")) {
                propGroup.put("debuggable", Boolean.toString(debugEngine));
            }
        }
    }

    @Override
    public void bundleApplication(Project project, Platform platform, File bundleDir, ICanceled canceled) throws IOException, CompileExceptionError {
        String packageName = project.getProjectProperties().getStringValue("android", "package");
        if (packageName == null) {
            throw new CompileExceptionError("No value for 'android.package' set in game.project");
        }

        if (!BundleHelper.isValidAndroidPackageName(packageName)) {
            throw new CompileExceptionError("Android package name '" + packageName + "' is not valid.");
        }

        final String variant = project.option("variant", Bob.VARIANT_RELEASE);
        BundleHelper helper = new BundleHelper(project, platform, bundleDir, variant, this);

        File outDir = new File(bundleDir, getBinaryNameFromProject(project));
        FileUtils.deleteDirectory(outDir);
        outDir.mkdirs();


        String bundleFormat = project.option("bundle-format", "apk");
        TimeProfiler.start("Create AAB");
        File aab = createAAB(project, outDir, helper, canceled);
        TimeProfiler.stop();

        if (bundleFormat.contains("apk")) {
            TimeProfiler.start("Create APK");
            File apk = createAPK(aab, project, outDir, canceled);
            TimeProfiler.stop();
        }

        String downloadSizeReport = project.option("download-size-report", null);
        if (downloadSizeReport != null) {
            TimeProfiler.start("Estimate download size");
            writeDownloadSizeReport(project, aab, outDir, new File(downloadSizeReport));
            TimeProfiler.stop();
            BundleHelper.throwIfCanceled(canceled);
        }

        if (!bundleFormat.contains("aab")) {
            aab.delete();
        }

        if (!bundleFormat.contains("aab") && !bundleFormat.contains("apk")) {
            throw new CompileExceptionError("Unknown bundle format: " + bundleFormat);
        }

        BundleHelper.moveBundleIfNeed(project, bundleDir);
    }
}
