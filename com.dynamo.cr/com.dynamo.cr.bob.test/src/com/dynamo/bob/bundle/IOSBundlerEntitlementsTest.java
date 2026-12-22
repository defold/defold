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

import com.dynamo.bob.Project;
import com.dynamo.bob.test.util.MockFileSystem;
import org.apache.commons.configuration2.io.FileHandler;
import org.apache.commons.configuration2.plist.XMLPropertyListConfiguration;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;

import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.List;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class IOSBundlerEntitlementsTest {
    private static final String CUSTOM_PATH = "/config/ios.entitlements";
    private final Project project = new Project(new MockFileSystem());
    private File profile;

    private static String plist(String entries) {
        return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                + "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">"
                + "<plist version=\"1.0\"><dict>" + entries + "</dict></plist>";
    }

    @Before
    public void setUp() throws IOException {
        profile = project.createTempFile("mobileprovision", ".plist");
        Files.writeString(profile.toPath(), plist(
                "<key>Name</key><string>Profile</string><key>Entitlements</key><dict>"
                + "<key>application-identifier</key><string>TEAM.*</string>"
                + "<key>get-task-allow</key><true/>"
                + "<key>keychain-access-groups</key><array><string>TEAM.*</string></array>"
                + "<key>com.apple.developer.team-identifier</key><string>TEAM</string>"
                + "<key>nested</key><dict><key>first</key><true/><key>second</key><true/></dict>"
                + "</dict>"));
    }

    @After
    public void tearDown() {
        project.close();
    }

    private void setCustomEntitlements(String content) throws IOException {
        project.getProjectProperties().putStringValue("ios", "entitlements", CUSTOM_PATH);
        project.getResource(CUSTOM_PATH).setContent(content.getBytes(StandardCharsets.UTF_8));
    }

    private XMLPropertyListConfiguration merge() throws Exception {
        File output = IOSBundler.createEntitlementsFile(project, profile);
        assertTrue(output.getName().endsWith(".xcent"));
        XMLPropertyListConfiguration result = new XMLPropertyListConfiguration();
        new FileHandler(result).load(output);
        return result;
    }

    private void assertEntitlementsError(String expected) {
        try {
            IOSBundler.createEntitlementsFile(project, profile);
            fail("Expected an error containing " + expected);
        } catch (IOException e) {
            assertTrue(e.getMessage(), e.getMessage().contains(expected));
        }
    }

    // An unset, blank or missing custom file must leave the profile's entitlements unchanged.
    @Test
    public void usesProfileWhenCustomFileIsAbsent() throws Exception {
        for (String path : new String[] {null, "", "/missing.plist"}) {
            project.getProjectProperties().putStringValue("ios", "entitlements", path);
            XMLPropertyListConfiguration result = merge();
            assertFalse(result.containsKey("Name"));
            assertEquals("TEAM.*", result.getString("application-identifier"));
            assertEquals(List.of("TEAM.*"), result.getProperty("keychain-access-groups"));
        }
    }

    // A profile without an Entitlements dictionary must never contribute its metadata to the signature.
    @Test
    public void requiresProfileEntitlementsDictionary() throws IOException {
        Files.writeString(profile.toPath(), plist("<key>Name</key><string>Profile</string>"));
        assertEntitlementsError("Entitlements");
    }

    // Replacing wildcard strings and arrays must preserve the types and unrelated profile values.
    @Test
    public void replacesProfileValues() throws Exception {
        setCustomEntitlements(plist(
                "<key>application-identifier</key><string>TEAM.com.example.game</string>"
                + "<key>keychain-access-groups</key><array><string>TEAM.one</string><string>TEAM.two</string></array>"
                + "<key>get-task-allow</key><false/>"));
        XMLPropertyListConfiguration result = merge();
        assertEquals("TEAM.com.example.game", result.getString("application-identifier"));
        assertEquals(List.of("TEAM.one", "TEAM.two"), result.getProperty("keychain-access-groups"));
        assertEquals(Boolean.FALSE, result.getProperty("get-task-allow"));
        assertEquals("TEAM", result.getString("com..apple..developer..team-identifier"));
    }

    // Wrapped custom files must ignore profile metadata and keep untouched sibling keys in nested dictionaries.
    @Test
    public void mergesWrappedEntitlementsByKey() throws Exception {
        setCustomEntitlements(plist(
                "<key>Name</key><string>Custom</string><key>Entitlements</key><dict>"
                + "<key>nested</key><dict><key>first</key><false/></dict></dict>"));
        XMLPropertyListConfiguration result = merge();
        assertFalse(result.containsKey("Name"));
        assertEquals(Boolean.FALSE, result.getProperty("nested.first"));
        assertEquals(Boolean.TRUE, result.getProperty("nested.second"));
    }

    // iOS must reject unprovisioned keys, including new keys in a provisioned dictionary.
    @Test
    public void rejectsUnknownKeys() throws IOException {
        setCustomEntitlements(plist("<key>com.apple.unknown</key><true/>"));
        assertEntitlementsError("com.apple.unknown");
        setCustomEntitlements(plist("<key>nested</key><dict><key>unknown</key><true/></dict>"));
        assertEntitlementsError("nested.unknown");
        setCustomEntitlements(plist("<key>nested</key><true/>"));
        assertEntitlementsError("Invalid custom iOS entitlements key 'nested'");
    }

    // An unreadable plist must fail the merge and identify the custom resource.
    @Test
    public void rejectsMalformedCustomFile() throws IOException {
        setCustomEntitlements("invalid plist");
        assertEntitlementsError("config/ios.entitlements");
    }

    // The full override must bypass profile validation and pass the supplied file to codesign byte for byte.
    @Test
    public void copiesFullOverrideUnchanged() throws IOException {
        project.getProjectProperties().putBooleanValue("ios", "override_entitlements", true);
        String override = plist("<key>custom</key><string>example</string>");
        setCustomEntitlements(override);
        File output = IOSBundler.createEntitlementsFile(project, profile);
        assertArrayEquals(override.getBytes(StandardCharsets.UTF_8), Files.readAllBytes(output.toPath()));
    }

    // Both an unset path and a missing override file must fail instead of falling back to the profile.
    @Test
    public void requiresFileForFullOverride() {
        project.getProjectProperties().putBooleanValue("ios", "override_entitlements", true);
        assertEntitlementsError("Override Entitlements");
        project.getProjectProperties().putStringValue("ios", "entitlements", "");
        assertEntitlementsError("Override Entitlements");
        project.getProjectProperties().putStringValue("ios", "entitlements", "/missing.plist");
        assertEntitlementsError("missing.plist");
    }
}
