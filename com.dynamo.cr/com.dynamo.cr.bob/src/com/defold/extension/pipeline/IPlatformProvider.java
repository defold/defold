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

package com.defold.extension.pipeline;

import com.dynamo.bob.Platform;

import java.util.List;

/**
 * Supplies targets for a single Bob project before command-line platform validation.
 * List the public no-argument provider class in
 * META-INF/services/com.defold.extension.pipeline.IPlatformProvider in the plugin JAR.
 * Each architecture must have a unique pair. Use Project.getPlatform(String) to
 * resolve both built-in and plugin targets in the current project.
 */
public interface IPlatformProvider {
    List<Platform> getPlatforms();
}
