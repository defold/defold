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

import com.dynamo.bob.Bob;
import com.dynamo.bob.Project;
import com.dynamo.bob.test.util.MockFileSystem;
import org.apache.commons.configuration2.io.FileHandler;
import org.apache.commons.configuration2.plist.XMLPropertyListConfiguration;
import org.junit.Test;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.List;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class MacOSBundlerEntitlementsTest {
    private static String plist(String body) {
        return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                + "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">"
                + "<plist version=\"1.0\">" + body + "</plist>";
    }

    private static XMLPropertyListConfiguration merge(String variant, String path, String content) throws Exception {
        try (Project project = new Project(new MockFileSystem())) {
            project.getProjectProperties().putStringValue("osx", "entitlements", path);
            if (content != null) {
                project.getResource(path).setContent(content.getBytes(StandardCharsets.UTF_8));
            }
            File output = MacOSBundler.createEntitlementsFile(project, variant);
            assertTrue(output.getName().endsWith(".xcent"));
            XMLPropertyListConfiguration result = new XMLPropertyListConfiguration();
            new FileHandler(result).load(output);
            return result;
        }
    }

    // Missing and blank settings must keep the original signing file for each build variant.
    @Test
    public void preservesDefaultEntitlements() throws IOException {
        try (Project project = new Project(new MockFileSystem());
             InputStream debug = MacOSBundler.class.getResourceAsStream("resources/macos/entitlements-debug.plist");
             InputStream release = MacOSBundler.class.getResourceAsStream("resources/macos/entitlements-release.plist")) {
            File debugFile = MacOSBundler.createEntitlementsFile(project, Bob.VARIANT_DEBUG);
            assertArrayEquals(debug.readAllBytes(), Files.readAllBytes(debugFile.toPath()));
            project.getProjectProperties().putStringValue("osx", "entitlements", "");
            File releaseFile = MacOSBundler.createEntitlementsFile(project, Bob.VARIANT_RELEASE);
            assertArrayEquals(release.readAllBytes(), Files.readAllBytes(releaseFile.toPath()));
        }
    }

    // Custom keys can replace defaults and add array values without flattening them into strings.
    @Test
    public void mergesCustomEntitlementsWithReleaseDefaults() throws Exception {
        XMLPropertyListConfiguration merged = merge(Bob.VARIANT_RELEASE, "/config/macos.entitlements", plist(
                "<dict><key>com.apple.security.cs.allow-jit</key><false/>"
                + "<key>com.apple.security.application-groups</key><array><string>group.example</string></array></dict>"));
        // Commons Configuration escapes literal dots in keys by doubling them.
        assertEquals(Boolean.FALSE, merged.getProperty("com..apple..security..cs..allow-jit"));
        assertEquals(List.of("group.example"), merged.getProperty("com..apple..security..application-groups"));
        assertEquals(Boolean.TRUE, merged.getProperty("com..apple..security..cs..disable-library-validation"));
        assertFalse(merged.containsKey("com..apple..security..get-task-allow"));
    }

    // As on iOS, only the nested Entitlements dictionary should be applied when a wrapper is present.
    @Test
    public void mergesWrappedEntitlementsWithDebugDefaults() throws Exception {
        XMLPropertyListConfiguration merged = merge(Bob.VARIANT_DEBUG, "/custom.xcent", plist(
                "<dict><key>Name</key><string>Profile</string><key>Entitlements</key><dict>"
                + "<key>com.apple.security.network.client</key><true/></dict></dict>"));
        assertEquals(Boolean.TRUE, merged.getProperty("com..apple..security..get-task-allow"));
        assertEquals(Boolean.TRUE, merged.getProperty("com..apple..security..network..client"));
        assertFalse(merged.containsKey("Name"));
    }

    // Signing must fail with the configured path if a custom file is missing or malformed.
    @Test
    public void rejectsMissingOrInvalidEntitlements() throws Exception {
        for (String content : new String[] {null, "invalid plist", plist("<array/>")}) {
            try {
                merge(Bob.VARIANT_RELEASE, "/config/invalid.plist", content);
                fail("Expected an error for " + content);
            } catch (IOException e) {
                assertTrue(e.getMessage().contains("osx.entitlements"));
                assertTrue(e.getMessage().contains("config/invalid.plist"));
            }
        }
    }
}
