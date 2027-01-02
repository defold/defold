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

package com.dynamo.bob.test;

import com.defold.extension.pipeline.IPlatformProvider;
import com.dynamo.bob.Bob;
import com.dynamo.bob.ClassLoaderResourceScanner;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Platform;
import com.dynamo.bob.PlatformArchitectures;
import com.dynamo.bob.Progress;
import com.dynamo.bob.Project;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.graphics.proto.Graphics.PlatformProfile.OS;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.jar.JarEntry;
import java.util.jar.JarOutputStream;

import static org.junit.Assert.*;

public class PlatformProviderTest {
    @Rule
    public TemporaryFolder folder = new TemporaryFolder();

    private static final class SamplePlatform extends Platform {
        SamplePlatform(String arch) {
            super(OS.OS_ID_GENERIC, arch, arch.equals("cpu64"), "sample",
                    new String[] {".elf"}, "", "lib", ".a", new String[] {"sample", arch + "-sample"},
                    new PlatformArchitectures(new String[] {"cpu32-sample", "cpu64-sample"},
                            new String[] {"cpu32-sample"}),
                    arch + "-sample");
        }
    }

    public static class SampleProvider implements IPlatformProvider {
        @Override
        public List<Platform> getPlatforms() {
            return List.of(new SamplePlatform("cpu32"), new SamplePlatform("cpu64"));
        }
    }

    public static class DuplicateProvider implements IPlatformProvider {
        @Override
        public List<Platform> getPlatforms() {
            return List.of(Platform.X86_64Linux);
        }
    }

    public static class IncompleteProvider implements IPlatformProvider {
        @Override
        public List<Platform> getPlatforms() {
            return List.of(new SamplePlatform("cpu32"));
        }
    }

    private Path installProvider(Class<? extends IPlatformProvider> provider) throws IOException {
        Path root = folder.getRoot().toPath();
        Files.writeString(root.resolve("game.project"), "[project]\ntitle = Sample\n");
        Path extension = root.resolve("extension");
        Path jar = Files.createDirectories(extension.resolve("plugins/share")).resolve("platform.jar");
        Files.writeString(extension.resolve("ext.manifest"), "name: Sample\n");
        // The provider classes are on the test class path. Only this project advertises them.
        try (JarOutputStream out = new JarOutputStream(Files.newOutputStream(jar))) {
            out.putNextEntry(new JarEntry("META-INF/services/" + IPlatformProvider.class.getName()));
            out.write(provider.getName().getBytes(StandardCharsets.UTF_8));
            out.closeEntry();
        }
        return jar;
    }

    private Project createProject() {
        return new Project(new DefaultFileSystem(), folder.getRoot().getAbsolutePath(), "build/default");
    }

    // Verify CLI validation sees providers in common.zip before the ordinary builder scan.
    @Test
    public void testPlatformOption() throws Exception {
        Path jar = installProvider(SampleProvider.class);
        Path commonZip = jar.getParent().getParent().resolve("common.zip");
        try (JarOutputStream zip = new JarOutputStream(Files.newOutputStream(commonZip))) {
            zip.putNextEntry(new JarEntry("share/platform.jar"));
            Files.copy(jar, zip);
            zip.closeEntry();
        }
        Files.delete(jar);
        assertTrue(Bob.invoke(null, Progress.discarding(), null, new String[] {
                "--root", folder.getRoot().getAbsolutePath(), "--platform=cpu32-sample",
                "--architectures=cpu64-sample", "clean"}).success);
    }

    // Verify that a plugin target cannot select an unrelated built-in architecture.
    @Test(expected = Bob.OptionValidationException.class)
    public void testUnsupportedArchitecture() throws Exception {
        installProvider(SampleProvider.class);
        Bob.invoke(null, Progress.discarding(), null, new String[] {
                "--root", folder.getRoot().getAbsolutePath(), "--platform=cpu32-sample",
                "--architectures=x86_64-linux", "clean"});
    }

    // Verify default and explicit architecture resolution without modifying the built-in registry.
    @Test
    public void testProjectArchitectures() throws Exception {
        installProvider(SampleProvider.class);
        try (Project project = createProject()) {
            project.registerPipelinePlugins();
            project.setOption("platform", "cpu32-sample");
            Platform target = project.getPlatform();
            assertTrue(project.getPlatforms().contains(target));
            assertEquals(Platform.values().length + 2, project.getPlatforms().size());
            assertTrue(target.matchesPair("cpu32-sample"));
            assertEquals(List.of(target), project.getArchitectures());
            project.setOption("architectures", "cpu64-sample,cpu32-sample");
            assertEquals(List.of(project.getPlatform("cpu64-sample"), target), project.getArchitectures());
            assertArrayEquals(new String[] {"cpu64-sample", "cpu32-sample"}, project.getPlatformStrings());
            assertSame(Platform.X86_64Linux, project.getPlatform("x86_64-linux"));
            assertNull(Platform.get("cpu32-sample"));
        }
    }

    // Remounting a project must discard providers registered by its previous dependencies.
    @Test
    public void testRemountProject() throws Exception {
        Path jar = installProvider(SampleProvider.class);
        try (Project project = createProject()) {
            project.mount(new ClassLoaderResourceScanner(), List.of());
            project.registerPipelinePlugins();
            Platform target = project.getPlatform("cpu32-sample");
            Files.delete(jar);
            project.mount(new ClassLoaderResourceScanner(), List.of());
            project.registerPipelinePlugins();
            assertFalse(project.getPlatforms().contains(target));
            assertEquals(Platform.values().length, project.getPlatforms().size());
        }
    }

    // Verify a removed plugin cannot register targets from the previous build's extracted JAR.
    @Test
    public void testRemovedPlugin() throws Exception {
        Path jar = installProvider(SampleProvider.class);
        try (Project project = createProject()) {
            project.scanJavaClasses();
            assertNotNull(project.getPlatform("cpu32-sample"));
        }
        Files.delete(jar);
        try (Project project = createProject()) {
            project.scanJavaClasses();
            try {
                project.getPlatform("cpu32-sample");
                fail("Platform still available after removing the plugin");
            } catch (CompileExceptionError e) {
                assertTrue(e.getMessage().contains("cpu32-sample"));
            }
        }
    }

    private void assertInvalidProvider(Class<? extends IPlatformProvider> provider, String expected) throws Exception {
        installProvider(provider);
        try (Project project = createProject()) {
            try {
                project.scanJavaClasses();
                fail("Accepted invalid provider " + provider.getName());
            } catch (CompileExceptionError e) {
                assertTrue(e.getMessage(), e.getMessage().contains(expected));
            }
        }
    }

    // Verify that plugins cannot replace a built-in platform.
    @Test
    public void testDuplicatePlatform() throws Exception {
        assertInvalidProvider(DuplicateProvider.class, "x86_64-linux already registered");
    }

    // Verify that providers must supply every advertised architecture before a build starts.
    @Test
    public void testMissingArchitecture() throws Exception {
        assertInvalidProvider(IncompleteProvider.class, "Unknown architecture cpu64-sample");
    }

    // Verify a plugin cannot set an unsupported architecture as its default.
    @Test(expected = IllegalArgumentException.class)
    public void testInvalidDefault() {
        new PlatformArchitectures(new String[] {"cpu32-sample"}, new String[] {"cpu64-sample"});
    }
}
