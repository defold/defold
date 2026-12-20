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
import com.dynamo.bob.fs.IResource;
import org.apache.commons.configuration2.ex.ConfigurationException;
import org.apache.commons.configuration2.io.FileHandler;
import org.apache.commons.configuration2.plist.XMLPropertyListConfiguration;
import org.apache.commons.configuration2.tree.ImmutableNode;

import java.io.ByteArrayInputStream;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashMap;
import java.util.Map;

final class AppleEntitlements {
    enum Source {
        DEFAULTS,
        PROVISIONING_PROFILE
    }

    private AppleEntitlements() {}

    private static boolean isDictionary(ImmutableNode node) {
        // The plist parser stores arrays and scalars as values, and dictionary entries as children.
        return node.getValue() == null;
    }

    private static ImmutableNode read(InputStream input, boolean requireWrapper) throws ConfigurationException {
        XMLPropertyListConfiguration plist = new XMLPropertyListConfiguration();
        new FileHandler(plist).load(input, StandardCharsets.UTF_8.name());

        // Only a provisioning profile requires the wrapper. Custom files may supply the dictionary directly.
        ImmutableNode root = plist.getNodeModel().getRootNode();
        ImmutableNode dict = root.getChildren().stream()
                .filter(child -> "Entitlements".equals(child.getNodeName()))
                .findFirst().orElse(requireWrapper ? null : root);
        if (dict == null) {
            throw new ConfigurationException("Provisioning profile has no Entitlements dictionary.");
        }
        if (!isDictionary(dict)) {
            throw new ConfigurationException("Expected a dictionary of entitlements.");
        }
        return dict;
    }

    private static ImmutableNode merge(ImmutableNode base, ImmutableNode custom, Source source, String prefix) throws IOException {
        // Keep plist nodes intact so even single-element arrays retain their type.
        Map<String, ImmutableNode> entries = new LinkedHashMap<>();
        for (ImmutableNode entry : base.getChildren()) {
            entries.put(entry.getNodeName(), entry);
        }
        for (ImmutableNode entry : custom.getChildren()) {
            String key = entry.getNodeName();
            if (source == Source.PROVISIONING_PROFILE) {
                // iOS allows replacing only existing leaf keys, including those in nested dictionaries.
                ImmutableNode existing = entries.get(key);
                if (existing == null || isDictionary(existing) != isDictionary(entry)) {
                    throw new IOException("Invalid custom iOS entitlements key '" + prefix + key + "'.");
                }
                if (isDictionary(entry)) {
                    entry = merge(existing, entry, source, prefix + key + ".");
                }
            }
            entries.put(key, entry);
        }
        return base.replaceChildren(entries.values());
    }

    static byte[] readCustom(IResource custom) throws IOException {
        return custom != null && custom.exists() ? custom.getContent() : null;
    }

    static File createFile(Project project, InputStream input, Source source, IResource custom) throws IOException, ConfigurationException {
        byte[] content = readCustom(custom);
        // iOS falls back to the provisioning profile if the configured file is missing.
        if (source == Source.DEFAULTS && custom != null && content == null) {
            throw new IOException("Missing osx.entitlements file '" + custom.getPath() + "'.");
        }

        ImmutableNode entitlements = read(input, source == Source.PROVISIONING_PROFILE);
        if (content != null) {
            ImmutableNode overrides = read(new ByteArrayInputStream(content), false);
            entitlements = merge(entitlements, overrides, source, "");
        }

        XMLPropertyListConfiguration merged = new XMLPropertyListConfiguration();
        merged.addNodes(null, entitlements.getChildren());
        File output = project.createTempFile("entitlements", ".xcent");
        FileHandler handler = new FileHandler(merged);
        handler.setEncoding(StandardCharsets.UTF_8.name());
        handler.save(output);
        return output;
    }
}
