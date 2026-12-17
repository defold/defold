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

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

import org.apache.commons.configuration2.ex.ConfigurationException;
import org.apache.commons.configuration2.io.FileHandler;
import org.apache.commons.configuration2.plist.XMLPropertyListConfiguration;
import org.apache.commons.configuration2.tree.ImmutableNode;
import org.apache.commons.io.FileUtils;
import org.apache.commons.io.FilenameUtils;

import com.dynamo.bob.Bob;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Platform;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.pipeline.ExtenderUtil;
import com.dynamo.bob.logging.Logger;
import com.dynamo.bob.util.BobProjectProperties;
import com.dynamo.bob.util.Exec;
import com.dynamo.bob.util.Exec.Result;


@BundlerParams(platforms = {"x86_64-macos", "arm64-macos"})
public class MacOSBundler implements IBundler {
    private static Logger logger = Logger.getLogger(MacOSBundler.class.getName());
    public static final String ICON_NAME = "icon.icns";

    private void copyIcon(BobProjectProperties projectProperties, File projectRoot, File resourcesDir) throws IOException {
        String name = projectProperties.getStringValue("osx", "app_icon");
        if (name != null && name.trim().length() > 0) {
            File inFile = new File(projectRoot, name);
            File outFile = new File(resourcesDir, ICON_NAME);
            FileUtils.copyFile(inFile, outFile);
        }
    }

    private static void mergeEntitlements(Map<String, ImmutableNode> entries, InputStream input) throws ConfigurationException {
        XMLPropertyListConfiguration plist = new XMLPropertyListConfiguration();
        new FileHandler(plist).load(input, StandardCharsets.UTF_8.name());

        // Like iOS, accept both a standalone dictionary and one nested under Entitlements.
        ImmutableNode root = plist.getNodeModel().getRootNode();
        ImmutableNode dict = root.getChildren().stream()
                .filter(child -> "Entitlements".equals(child.getNodeName()))
                .findFirst().orElse(root);
        if (dict.getValue() != null) {
            throw new ConfigurationException("Expected a dictionary of entitlements.");
        }

        // Copy whole values so arrays and nested dictionaries keep their plist types.
        for (ImmutableNode entry : dict.getChildren()) {
            entries.put(entry.getNodeName(), entry);
        }
    }

    static File createEntitlementsFile(Project project, String variant) throws IOException {
        String defaults = Bob.VARIANT_DEBUG.equals(variant)
                ? "resources/macos/entitlements-debug.plist"
                : "resources/macos/entitlements-release.plist";
        IResource custom = project.getResource("osx", "entitlements", false);
        if (custom == null) {
            return BundleHelper.copyResourceToTempFile(project, defaults);
        }
        byte[] content = custom.getContent();
        if (content == null) {
            throw new IOException("Missing osx.entitlements file '" + custom.getPath() + "'.");
        }

        try (InputStream input = MacOSBundler.class.getResourceAsStream(defaults)) {
            Map<String, ImmutableNode> entries = new LinkedHashMap<>();
            mergeEntitlements(entries, input);
            mergeEntitlements(entries, new ByteArrayInputStream(content));

            XMLPropertyListConfiguration merged = new XMLPropertyListConfiguration();
            merged.addNodes(null, entries.values());
            File output = project.createTempFile("entitlements", ".xcent");
            FileHandler handler = new FileHandler(merged);
            handler.setEncoding(StandardCharsets.UTF_8.name());
            handler.save(output);
            return output;
        } catch (ConfigurationException e) {
            throw new IOException("Unable to merge osx.entitlements file '" + custom.getPath() + "'. " + e.getMessage(), e);
        }
    }

    private static String MANIFEST_NAME = "Info.plist";

    @Override
    public IResource getManifestResource(Project project, Platform platform) throws IOException {
        return project.getResource("osx", "infoplist");
    }

    @Override
    public String getMainManifestName(Platform platform) {
        return MANIFEST_NAME;
    }

    @Override
    public String getMainManifestTargetPath(Platform platform) {
        // no need for a path here, we dictate where the file is written anyways with copyOrWriteManifestFile
        return "Contents/" + MANIFEST_NAME;
    }

    @Override
    public void updateManifestProperties(Project project, Platform platform,
                                BobProjectProperties projectProperties,
                                Map<String, Map<String, Object>> propertiesMap,
                                Map<String, Object> properties) throws IOException {

        String applicationLocalizationsStr = projectProperties.getStringValue("osx", "localizations", null);
        List<String> applicationLocalizations = BundleHelper.createArrayFromString(applicationLocalizationsStr);
        properties.put("application-localizations", applicationLocalizations);

        String title = projectProperties.getStringValue("project", "title", "dmengine");
        properties.put("bundle-name", projectProperties.getStringValue("osx", "bundle_name", IOSBundler.derivedBundleName(title)));

    }

    @Override
    public void bundleApplication(Project project, Platform platform, File bundleDir, ICanceled canceled)
            throws IOException, CompileExceptionError {

        String bundleIdentifier = project.getProjectProperties().getStringValue("osx", "bundle_identifier");
        if (bundleIdentifier == null) {
            throw new CompileExceptionError("No value for 'osx.bundle_identifier' set in game.project");
        }

        if (!BundleHelper.isValidAppleBundleIdentifier(bundleIdentifier)) {
            throw new CompileExceptionError("macOS bundle identifier '" + bundleIdentifier + "' is not valid.");
        }

        final List<Platform> architectures = Platform.getArchitecturesFromString(project.option("architectures", ""), platform);

        final String variant = project.option("variant", Bob.VARIANT_RELEASE);
        final boolean strip_executable = project.hasOption("strip-executable");

        BobProjectProperties projectProperties = project.getProjectProperties();
        String title = projectProperties.getStringValue("project", "title", "Unnamed");
        String exeName = BundleHelper.projectNameToBinaryName(title);

        File buildDir = new File(project.getRootDirectory(), project.getBuildDirectory());
        File appDir = new File(bundleDir, title + ".app");
        File contentsDir = new File(appDir, "Contents");
        File resourcesDir = new File(contentsDir, "Resources");
        File macosDir = new File(contentsDir, "MacOS");

        BundleHelper.throwIfCanceled(canceled);

        List<File> binaries = IOSBundler.getBinariesFromArchitectures(project, architectures, variant);

        BundleHelper.throwIfCanceled(canceled);

        FileUtils.deleteDirectory(appDir);
        appDir.mkdirs();
        contentsDir.mkdirs();
        resourcesDir.mkdirs();
        macosDir.mkdirs();

        BundleHelper helper = new BundleHelper(project, platform, bundleDir, variant, this);

        BundleHelper.throwIfCanceled(canceled);

        // Collect bundle/package resources to be included in .App directory
        Map<String, IResource> bundleResources = ExtenderUtil.collectBundleResources(project, architectures);

        BundleHelper.throwIfCanceled(canceled);

        // Copy bundle resources into the app's Resources folder. Files directly
        // in the .app root are reported as unsealed contents by codesign.
        ExtenderUtil.writeResourcesToDirectory(bundleResources, resourcesDir);

        BundleHelper.throwIfCanceled(canceled);

        if (BundleHelper.isArchiveIncluded(project)) {
            // Copy archive and game.projectc
            for (String name : BundleHelper.getArchiveFilenames(buildDir)) {
                FileUtils.copyFile(new File(buildDir, name), new File(resourcesDir, name));
            }
        }

        BundleHelper.throwIfCanceled(canceled);

        helper.copyOrWriteManifestFile(architectures.get(0), appDir);

        BundleHelper.throwIfCanceled(canceled);

        // Copy icon
        copyIcon(projectProperties, new File(project.getRootDirectory()), resourcesDir);

        // Create fat/universal binary
        File exe = project.createTempFile("dmengine", "");

        BundleHelper.throwIfCanceled(canceled);

        // Run lipo on supplied architecture binaries.
        BundleHelper.lipoBinaries(exe, binaries);

        BundleHelper.throwIfCanceled(canceled);

        if (strip_executable) {
            BundleHelper.stripExecutable(exe);
        }

        // Copy Executable
        File destExecutable = new File(macosDir, exeName);
        FileUtils.copyFile(exe, destExecutable);
        destExecutable.setExecutable(true);
        logger.info("Bundle binary: " + BundleHelper.getFileDescription(destExecutable));

        if (architectures.size() == 1) {
            Platform architecture = architectures.get(0);
            File binaryDir = new File(FilenameUtils.concat(project.getBinaryOutputDirectory(), architecture.getExtenderPair()));
            BundleHelper.copySharedLibraries(architecture, binaryDir, macosDir);
        } else {
            BundleHelper.createFatLibrary(project, architectures, project.getBinaryOutputDirectory(), macosDir, canceled);
        }

        // Copy debug symbols
        // Create list of dSYM binaries
        File extenderBuildDir = new File(project.getRootDirectory(), "build");
        List<File> symbolDirectories = IOSBundler.getSymbolDirsFromArchitectures(extenderBuildDir, architectures);
        if (symbolDirectories.size() > 0)
        {
            File bundleSymbolsDir = new File(bundleDir, String.format("%s.dSYM", title));
            IOSBundler.generateSymbols(bundleSymbolsDir, exeName, symbolDirectories);
        }

        BundleHelper.throwIfCanceled(canceled);

        // Copy PrivacyInfo.xcprivacy
        // According to https://developer.apple.com/documentation/bundleresources/adding-a-privacy-manifest-to-your-app-or-third-party-sdk
        // the PrivacyInfo.xcprivacy on macOS should be in the `Resources` folder.
        BundleHelper.copyPrivacyManifest(project, platform, resourcesDir);

        BundleHelper.throwIfCanceled(canceled);

        if (BundleHelper.isMacOS(Platform.getHostPlatform())) {
            logger.info("Adding entitlements");
            File entitlementsFile = createEntitlementsFile(project, variant);
            Result r = Exec.execResult(
                "codesign",
                "--deep",
                "--force",
                "--options", "runtime",
                "--entitlements", entitlementsFile.getAbsolutePath(),
                "--sign", "-",
                appDir.getAbsolutePath());
            if (r.ret != 0) {
                throw new IOException(new String(r.stdOutErr));
            }
        }

        BundleHelper.throwIfCanceled(canceled);

        BundleHelper.moveBundleIfNeed(project, bundleDir);
    }
}
