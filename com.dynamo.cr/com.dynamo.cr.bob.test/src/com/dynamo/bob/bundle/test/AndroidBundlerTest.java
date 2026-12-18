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

package com.dynamo.bob.bundle.test;

import com.dynamo.bob.Bob;
import com.dynamo.bob.ClassLoaderResourceScanner;
import com.dynamo.bob.Platform;
import com.dynamo.bob.Project;
import com.dynamo.bob.bundle.AndroidBundler;
import com.dynamo.bob.bundle.BundleHelper;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.bob.pipeline.ShaderCompilers;
import com.dynamo.bob.tools.AndroidTools;
import org.junit.Assume;
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.List;
import java.util.zip.ZipFile;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

public class AndroidBundlerTest {
    @Rule
    public TemporaryFolder temporaryFolder = new TemporaryFolder();

    // Bob ships each host's AAPT2 in bundletool and omits the old Linux AAPT2 runtime.
    @Test
    public void testAapt2IsPackagedOnlyInBundletool() throws IOException {
        for (String path : List.of("arm64-macos/aapt2", "x86_64-macos/aapt2", "x86_64-linux/aapt2", "x86_64-win32/aapt2.exe")) {
            assertNull(path, Bob.class.getResource("/libexec/" + path));
        }
        assertNull(Bob.class.getResource("/lib/x86_64-linux/libc++.so"));
        try (ZipFile jar = new ZipFile(Bob.getLibExecPath("bundletool-all.jar"))) {
            for (String path : List.of("macos/aapt2", "linux/aapt2", "windows/aapt2.exe")) {
                assertNotNull(path, jar.getEntry(path));
            }
        }
    }

    // Upstream bundletool has shipped an AAPT2 too old to read the resource table in Bob's android.jar.
    @Test
    public void testBundletoolAapt2LinksAndroidPlatform() throws IOException {
        Assume.assumeTrue(List.of(Platform.Arm64MacOS, Platform.X86_64MacOS, Platform.X86_64Linux, Platform.X86_64Win32)
                .contains(Platform.getHostPlatform()));
        File manifest = temporaryFolder.newFile("AndroidManifest.xml");
        Files.writeString(manifest.toPath(),
                "<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\" package=\"com.defold.test\">"
                + "<application android:label=\"test\"/></manifest>");
        File apk = new File(temporaryFolder.getRoot(), "resources.apk");
        AndroidTools.init();
        AndroidTools.aapt2(List.of("link", "--proto-format", "-I", Bob.getPath("lib/android.jar"),
                "--manifest", manifest.getAbsolutePath(), "-o", apk.getAbsolutePath()));
        try (ZipFile resources = new ZipFile(apk)) {
            assertNotNull(resources.getEntry("AndroidManifest.xml"));
        }
    }

    private void checkLocalNetworkManifest(String variant, String settings, int expectedTarget, boolean requestPermission) throws Exception {
        File root = temporaryFolder.newFolder();
        try (Project project = new Project(new DefaultFileSystem(), root.getAbsolutePath(), "build")) {
            project.getGameProjectResource().setContent(("[android]\n" + settings).getBytes(StandardCharsets.UTF_8));
            project.loadProjectFile();
            project.mount(new ClassLoaderResourceScanner());
            project.setOption("variant", variant);
            AndroidBundler bundler = new AndroidBundler();
            BundleHelper helper = new BundleHelper(project, Platform.Arm64Android, root, variant, bundler);
            String manifest = Files.readString(helper.copyOrWriteManifestFile(Platform.Arm64Android, root).toPath());
            assertTrue(manifest.contains("android:minSdkVersion=\"21\""));
            assertTrue(manifest.contains("android:targetSdkVersion=\"" + expectedTarget + "\""));
            assertEquals(requestPermission, manifest.contains("android.permission.ACCESS_LOCAL_NETWORK"));
            assertEquals(requestPermission, manifest.contains("com.defold.request_debug_local_network"));
        }
    }

    // Debug engines targeting Android 17 need a LAN grant for editor discovery and hot reload.
    @Test
    public void testDebugLocalNetworkPermission() throws Exception {
        checkLocalNetworkManifest(Bob.VARIANT_DEBUG, "", 37, true);
        checkLocalNetworkManifest(Bob.VARIANT_DEBUG, "target_sdk_version = 36\n", 36, false);
    }

    // A release game controls its own permissions, even when its author enables Android debugging.
    @Test
    public void testReleaseLocalNetworkPermission() throws Exception {
        checkLocalNetworkManifest(Bob.VARIANT_RELEASE, "debuggable = 1\n", 37, false);
    }

    @Test
    public void testVkQualityPackagingFollowsGraphicsAdapters() throws IOException {
        Project project = new Project(new DefaultFileSystem(), ".", "build");

        assertTrue(AndroidBundler.usesVkQuality(project));

        project.setOption(ShaderCompilers.SHADER_ADAPTERS_OPTION, ShaderCompilers.SHADER_ADAPTER_OPENGLES);
        assertFalse(AndroidBundler.usesVkQuality(project));

        project.setOption(ShaderCompilers.SHADER_ADAPTERS_OPTION, ShaderCompilers.SHADER_ADAPTER_VULKAN);
        assertFalse(AndroidBundler.usesVkQuality(project));

        project.setOption(ShaderCompilers.SHADER_ADAPTERS_OPTION, String.join(",",
                ShaderCompilers.SHADER_ADAPTER_OPENGLES,
                ShaderCompilers.SHADER_ADAPTER_VULKAN));
        assertTrue(AndroidBundler.usesVkQuality(project));

        project.setOption(ShaderCompilers.SHADER_ADAPTERS_OPTION, String.join(",",
                ShaderCompilers.SHADER_ADAPTER_METAL,
                ShaderCompilers.SHADER_ADAPTER_VULKAN));
        assertFalse(AndroidBundler.usesVkQuality(project));
    }
}
