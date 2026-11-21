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

import com.dynamo.bob.pipeline.IblcJni;
import com.dynamo.bob.pipeline.IblcJni.Backend;
import java.lang.reflect.Method;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;

/** Optional JavaFX host verification; reflection keeps JavaFX out of the library and ordinary test dependencies. */
public final class IblcJavaFxTest {
    private static Method runLater;
    private static Object stage;

    private static void onFxThread(Runnable operation) throws Exception {
        CompletableFuture<Void> done = new CompletableFuture<>();
        runLater.invoke(null, (Runnable)() -> {
            try { operation.run(); done.complete(null); }
            catch (Throwable error) { done.completeExceptionally(error); }
        });
        done.get(30, TimeUnit.SECONDS);
    }

    // Bake with an existing GUI, then verify that UI dispatch, window updates and application shutdown still work.
    public static void main(String[] args) throws Exception {
        Backend backend = Backend.valueOf(args[0].toUpperCase(java.util.Locale.ROOT));
        Class<?> platform = Class.forName("javafx.application.Platform");
        runLater = platform.getMethod("runLater", Runnable.class);
        CompletableFuture<Void> started = new CompletableFuture<>();
        platform.getMethod("startup", Runnable.class).invoke(null, (Runnable)() -> started.complete(null));
        started.get(30, TimeUnit.SECONDS);
        try {
            onFxThread(() -> {
                try {
                    Class<?> stageClass = Class.forName("javafx.stage.Stage");
                    stage = stageClass.getConstructor().newInstance();
                    stageClass.getMethod("setTitle", String.class).invoke(stage, "IBL JavaFX host verification");
                    stageClass.getMethod("setWidth", double.class).invoke(stage, 320.0);
                    stageClass.getMethod("setHeight", double.class).invoke(stage, 120.0);
                    stageClass.getMethod("show").invoke(stage);
                } catch (ReflectiveOperationException error) { throw new AssertionError(error); }
            });
            IblcBakeTest.testLifetimeAndFailures(backend);
            onFxThread(() -> {
                // On macOS this also exercises the already-on-main-thread path in a running GUI.
                IblcJni.Bake(IblcBakeTest.panorama(128), new IblcJni.BakeSettings(16, 4, 8, 64), backend);
                try {
                    stage.getClass().getMethod("setTitle", String.class).invoke(stage, "IBL bake completed");
                    stage.getClass().getMethod("close").invoke(stage);
                } catch (ReflectiveOperationException error) { throw new AssertionError(error); }
            });
            System.out.println("IBL JavaFX hosting, worker/main-thread bakes and UI recovery passed.");
        } finally {
            platform.getMethod("exit").invoke(null);
        }
    }
}
