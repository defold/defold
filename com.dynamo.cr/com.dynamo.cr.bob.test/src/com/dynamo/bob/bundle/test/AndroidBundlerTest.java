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
import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class AndroidBundlerTest {
    @Rule
    public TemporaryFolder temporaryFolder = new TemporaryFolder();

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
