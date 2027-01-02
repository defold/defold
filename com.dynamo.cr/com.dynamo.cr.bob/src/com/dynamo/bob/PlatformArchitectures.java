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

import java.util.Arrays;
import java.util.List;

/** Supported and default architecture-platform pairs for a target. */
public final class PlatformArchitectures {
    public static final PlatformArchitectures MacOS = new PlatformArchitectures("x86_64-macos", "arm64-macos");
    public static final PlatformArchitectures Windows64 = new PlatformArchitectures("x86_64-win32");
    public static final PlatformArchitectures Linux = new PlatformArchitectures("x86_64-linux");
    public static final PlatformArchitectures LinuxArm64 = new PlatformArchitectures("arm64-linux");
    public static final PlatformArchitectures iOS = new PlatformArchitectures("arm64-ios");
    public static final PlatformArchitectures iOSSimulator = new PlatformArchitectures("arm64_sim-ios");
    // x86_64-android is available but opt-in. It is mainly useful for Android emulators,
    // ChromeOS and Windows Subsystem for Android, so it isn't bundled by default.
    public static final PlatformArchitectures Android = new PlatformArchitectures(
            new String[] {"arm64-android", "armv7-android", "x86_64-android"},
            new String[] {"armv7-android", "arm64-android"});
    public static final PlatformArchitectures Web = new PlatformArchitectures("wasm-web", "wasm_pthread-web");
    public static final PlatformArchitectures NX64 = new PlatformArchitectures("arm64-nx64");
    public static final PlatformArchitectures PS4 = new PlatformArchitectures("x86_64-ps4");
    public static final PlatformArchitectures PS5 = new PlatformArchitectures("x86_64-ps5");
    public static final PlatformArchitectures XBoxOne = new PlatformArchitectures("x86_64-xbone");

    private final String[] architectures;
    private final String[] defaultArchitectures;

    public PlatformArchitectures(String... architectures) {
        this(architectures, architectures);
    }

    public PlatformArchitectures(String[] architectures, String[] defaultArchitectures) {
        List<String> supported = Arrays.asList(architectures);
        if (defaultArchitectures.length == 0 || !supported.containsAll(Arrays.asList(defaultArchitectures))) {
            throw new IllegalArgumentException(
                    "Expected at least one default architecture, all supported by the platform");
        }
        this.architectures = architectures.clone();
        this.defaultArchitectures = defaultArchitectures.clone();
    }

    public String[] getArchitectures() {
        return architectures.clone();
    }

    public String[] getDefaultArchitectures() {
        return defaultArchitectures.clone();
    }

    String[] resolve(String option) {
        return option == null || option.isEmpty() ? getDefaultArchitectures() : option.split(",");
    }
}
