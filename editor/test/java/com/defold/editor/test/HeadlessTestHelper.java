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
import com.jogamp.opengl.GLProfile;
import com.sun.glass.ui.Application;
import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.io.UncheckedIOException;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;
import javafx.application.Platform;
import javafx.stage.Window;

public class HeadlessTestHelper {
    private static void verifyHeadless() throws Exception {
        CompletableFuture<Integer> windows = new CompletableFuture<>();
        Platform.runLater(() -> windows.complete(Window.getWindows().size()));
        if (windows.get(10, TimeUnit.SECONDS) != 0 || GLProfile.isInitialized()
                || !Application.GetApplication().getClass().getSimpleName().equals("HeadlessApplication")) {
            throw new AssertionError("Headless instance created a window or initialized OpenGL");
        }
    }

    public static void main(String[] args) {
        try {
            Path directory = Path.of(System.getenv("DEFOLD_HEADLESS_TEST_DIRECTORY"));
            System.setProperty("defold.version", "headless-test");
            System.setProperty("defold.log.dir", directory.toString());
            System.setProperty("javafx.cachedir", directory.resolve("javafx-cache").toString());
            // The product must override inherited graphical backend settings.
            System.setProperty("glass.platform", "gtk");
            System.setProperty("prism.order", "es2");
            System.setProperty("java.awt.headless", "false");
            Main.main(args);
            verifyHeadless();
            Shutdown.addShutdownAction(() -> {
                try {
                    Files.writeString(directory.resolve("shutdown-signal"), "done");
                } catch (IOException error) {
                    throw new UncheckedIOException(error);
                }
            });
            System.out.println("HEADLESS_READY");
            System.out.flush();
            BufferedReader input = new BufferedReader(new InputStreamReader(System.in));
            for (String command; (command = input.readLine()) != null;) {
                verifyHeadless();
                if (command.equals("stop")) {
                    System.exit(0);
                }
                System.out.println("HEADLESS_VERIFIED");
                System.out.flush();
            }
        } catch (Throwable error) {
            error.printStackTrace();
            System.exit(1);
        }
    }
}
