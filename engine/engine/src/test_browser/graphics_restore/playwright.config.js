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

const { defineConfig } = require("@playwright/test");

// Chromium's software renderers give WebGL and WebGPU on runners without a GPU. On Linux, the
// WebGPU canvas needs Vulkan in the GPU process: without it, the swap chain of a device created
// after a loss can't be shared with the compositor, and the device is lost again at once.
const WEBGL_ARGS = ["--use-angle=swiftshader", "--enable-unsafe-swiftshader"];
const WEBGPU_ARGS = [...WEBGL_ARGS, "--enable-unsafe-webgpu", "--use-webgpu-adapter=swiftshader",
                     "--enable-features=Vulkan", "--use-vulkan=swiftshader"];

module.exports = defineConfig({
    testDir: __dirname,
    testMatch: "*.spec.js",
    workers: 1,
    retries: 0,
    timeout: 120000,
    forbidOnly: !!process.env.CI,
    reporter: [["list"], ["html", { open: "never" }]],
    use: {
        browserName: "chromium",
        // The full browser in its headless mode; CI installs Chromium without the headless shell
        channel: "chromium",
        headless: true,
        viewport: { width: 1180, height: 760 },
        deviceScaleFactor: 1,
        trace: "retain-on-failure",
        screenshot: "only-on-failure"
    },
    projects: [
        { name: "webgl2", use: { variant: "webgl2", launchOptions: { args: WEBGL_ARGS } } },
        { name: "webgl1", use: { variant: "webgl1", launchOptions: { args: WEBGL_ARGS } } },
        { name: "webgpu", use: { variant: "webgpu", launchOptions: { args: WEBGPU_ARGS } } }
    ]
});
