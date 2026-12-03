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

package com.defold.editor.test;

import com.defold.editor.Main;
import com.defold.editor.Shutdown;
import com.defold.libs.ResourceUnpacker;
import com.jogamp.opengl.GLProfile;
import com.sun.glass.ui.Application;
import java.io.IOException;
import java.io.UncheckedIOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;
import javafx.application.Platform;
import javafx.stage.Window;

/** Exercise the editor entry point in a JVM without an existing Clojure runtime. */
public class HeadlessTestHelper {
    public static void main(String[] args) throws Exception {
        Path directory = Path.of(System.getenv("DEFOLD_HEADLESS_TEST_DIRECTORY"));
        System.setProperty("defold.version", "headless-test");
        System.setProperty("defold.log.dir", directory.toString());
        System.setProperty("javafx.cachedir", directory.toString());

        switch (args[0]) {
            case "project":
                Main.main(new String[]{"--headless", "missing/game.project"});
                throw new AssertionError("Project arguments must fail headless startup");
            case "options":
                Main.main(new String[]{"--headless", "--unknown"});
                throw new AssertionError("Unknown options must fail headless startup");
            case "platform":
                System.setProperty("os.name", "unsupported-headless-platform");
                Main.main(new String[]{"--headless"});
                throw new AssertionError("Unsupported platforms must fail headless startup");
            case "startup":
                System.setProperty("glass.platform", "gtk");
                System.setProperty("prism.order", "es2");
                System.setProperty("java.awt.headless", "false");
                Main.main(new String[]{"--headless"});
                break;
            default:
                throw new IllegalArgumentException("Unknown headless test command: " + args[0]);
        }

        if (!Application.GetApplication().getClass().getName().equals("com.sun.glass.ui.headless.HeadlessApplication")) {
            throw new AssertionError("The JavaFX headless backend must be selected before startup");
        }
        if (Platform.isImplicitExit()) {
            throw new AssertionError("The headless editor must stay alive without windows");
        }
        if (GLProfile.isInitialized()) {
            throw new AssertionError("Headless startup must not initialize OpenGL");
        }
        if (!ResourceUnpacker.getPreloadedLibraries().containsKey("mouse_capture_shared")) {
            throw new AssertionError("Headless startup must initialize the bundled native libraries");
        }

        CompletableFuture<Integer> windowCount = new CompletableFuture<>();
        Platform.runLater(() -> windowCount.complete(Window.getWindows().size()));
        if (windowCount.get(10, TimeUnit.SECONDS) != 0) {
            throw new AssertionError("Headless startup must not open any windows");
        }

        Shutdown.addShutdownAction(() -> {
            try {
                Files.writeString(directory.resolve("shutdown-signal"), "done");
            } catch (IOException error) {
                throw new UncheckedIOException(error);
            }
        });
        System.out.println("HEADLESS_STARTUP_VERIFIED");
        System.out.flush();
        // The parent terminates the live process after observing this signal.
        System.in.read();
    }
}
