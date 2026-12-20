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

package com.defold.editor;

import ch.qos.logback.classic.encoder.PatternLayoutEncoder;
import ch.qos.logback.classic.spi.ILoggingEvent;
import ch.qos.logback.core.rolling.RollingFileAppender;
import ch.qos.logback.core.rolling.TimeBasedRollingPolicy;
import ch.qos.logback.core.util.FileSize;
import com.defold.libs.ResourceUnpacker;
import javafx.application.Application;
import javafx.application.Platform;
import javafx.stage.Stage;
import org.apache.commons.io.FileUtils;
import org.apache.commons.io.filefilter.FalseFileFilter;
import org.apache.commons.io.filefilter.WildcardFileFilter;
import org.slf4j.Logger;
import org.slf4j.LoggerFactory;
import org.slf4j.bridge.SLF4JBridgeHandler;
import sun.misc.Signal;

import java.awt.Desktop;
import java.io.File;
import java.io.IOException;
import java.lang.reflect.Method;
import java.nio.file.Path;
import java.util.Collection;

public class Start extends Application {

    private static Logger logger = LoggerFactory.getLogger(Start.class);
    private static volatile int exitCode = 0;

    private void kickLoading(Splash splash) throws ClassNotFoundException {
        boolean headless = Boolean.getBoolean("defold.headless");
        sequentiallyPreloadNonThreadSafeJavafxClasses();
        // Do this work in a different thread, or it will stop the splash screen from showing/animating.
        Thread kickThread = new Thread(() -> {
            try {
                // A terrible hack as an attempt to avoid a deadlock when loading native libraries.
                // Prism might be loading native libraries at this point, although we kick this loading after the splash has been shown.
                // The current hypothesis is that the splash is "onShown" before the loading has finished and rendering can start.
                // Ocular inspection shows the splash as grey for a few frames (1-3?) before filled in with graphics. That grey-time also seems to differ between runs.
                // This is an attempt to make the deadlock less likely to happen and hopefully avoid it altogether. No guarantees.
                if (!headless) {
                    Thread.sleep(200);
                }
                ResourceUnpacker.unpackResources();

                if (!headless) {
                    try {
                        ClassLoader classLoader = ClassLoader.getSystemClassLoader();
                        Class<?> glprofile = classLoader.loadClass("com.jogamp.opengl.GLProfile");
                        Method init = glprofile.getMethod("initSingleton");
                        init.invoke(null);
                    } catch (Throwable t) {
                        t.printStackTrace();
                        logger.error("failed to initialize GLProfile singleton", t);
                    }
                }

                // Boot the editor.
                final EditorApplication app = new EditorApplication(Thread.currentThread().getContextClassLoader());
                try {
                    app.waitForClojureNamespaces();
                    String[] args = getParameters().getRaw().toArray(new String[0]);
                    if (headless) {
                        app.run(args);
                    } else {
                        Platform.runLater(() -> {
                            try {
                                app.run(args);
                                splash.close();
                            } catch (Throwable t) {
                                t.printStackTrace();
                                logger.error("failed to open editor", t);
                            }
                        });
                    }
                } catch (Throwable t) {
                    t.printStackTrace();
                    final String message = t.getMessage();
                    logger.error(message, t);
                    if (headless) {
                        System.exit(1);
                    }
                    Platform.runLater(() -> {
                        splash.setLaunchError(message);
                        splash.setErrorShowing(true);
                    });
                }
            } catch (Throwable t) {
                t.printStackTrace();
                logger.error("failed to initialize bundled native libraries", t);
                if (headless) {
                    System.exit(1);
                }
            }
        });
        kickThread.start();
    }

    private void prunePackages() {
        String sha1 = System.getProperty("defold.editor.sha1");
        String resourcesPath = System.getProperty("defold.resourcespath");
        if (sha1 != null && resourcesPath != null) {
            try {
                File dir = new File(resourcesPath, "packages");
                if (dir.exists() && dir.isDirectory()) {
                    Collection<File> files = FileUtils.listFiles(dir, new WildcardFileFilter("defold-*.jar"), FalseFileFilter.FALSE);
                    for (File f : files) {
                        if (!f.getName().contains(sha1)) {
                            f.delete();
                        }
                    }
                }
            } catch (Throwable t) {
                t.printStackTrace();
                logger.error("could not prune packages", t);
            }
        }
    }

    /**
     * The editor loads its namespaces in parallel. Since these namespaces import classes,
     * we also load some classes in parallel. Unfortunately, loading any JavaFX class that
     * invokes `new EventType()` in its static initializer is not thread-safe because it
     * uses non-thread-safe WeakHashMap to register it during instantiation (see
     * <a href="https://github.com/openjdk/jfx/blob/163bf6d42fde7de0454695311746964ff6bc1f49/modules/javafx.base/src/main/java/javafx/event/EventType.java#L182">register()</a>)
     * Sequentially preloading these classes fixes a ConcurrentModificationException
     * originally reported in <a href="https://github.com/defold/defold/issues/10245">#10245</a>
     */
    private static void sequentiallyPreloadNonThreadSafeJavafxClasses() throws ClassNotFoundException {
        // The list was compiled using this GitHub search:
        // https://github.com/search?q=repo%3Aopenjdk%2Fjfx+%22new+EventType%22&type=code&p=3

        // The issue is reported to JavaFX with an internal ID 9078156
        // (should be publicly visible as https://bugs.openjdk.org/browse/JDK-9078156
        // once screened)
        String[] nonThreadSafeJavaFXClasses = {
                "com.sun.javafx.event.RedirectedEvent",
                "javafx.concurrent.WorkerStateEvent",
                "javafx.css.TransitionEvent",
                "javafx.event.ActionEvent",
                "javafx.event.EventType",
                "javafx.scene.control.CheckBoxTreeItem",
                "javafx.scene.control.ChoiceBox",
                "javafx.scene.control.ComboBoxBase",
                "javafx.scene.control.DialogEvent",
                "javafx.scene.control.ListView",
                "javafx.scene.control.Menu",
                "javafx.scene.control.MenuButton",
                "javafx.scene.control.MenuItem",
                "javafx.scene.control.ScrollToEvent",
                "javafx.scene.control.SortEvent",
                "javafx.scene.control.Tab",
                "javafx.scene.control.TableColumn",
                "javafx.scene.control.TreeItem",
                "javafx.scene.control.TreeTableColumn",
                "javafx.scene.control.TreeTableView",
                "javafx.scene.control.TreeView",
                "javafx.scene.input.ContextMenuEvent",
                "javafx.scene.input.DragEvent",
                "javafx.scene.input.GestureEvent",
                "javafx.scene.input.InputMethodEvent",
                "javafx.scene.input.KeyEvent",
                "javafx.scene.input.MouseDragEvent",
                "javafx.scene.input.MouseEvent",
                "javafx.scene.input.RotateEvent",
                "javafx.scene.input.ScrollEvent",
                "javafx.scene.input.SwipeEvent",
                "javafx.scene.input.TouchEvent",
                "javafx.scene.input.ZoomEvent",
                "javafx.scene.media.MediaErrorEvent",
                "javafx.scene.transform.TransformChangedEvent",
                "javafx.stage.WindowEvent",
        };
        for (var className : nonThreadSafeJavaFXClasses) {
            Class.forName(className);
        }
    }

    @Override
    public void start(Stage primaryStage) throws Exception {
        boolean headless = Boolean.getBoolean("defold.headless");

        if (!headless) {
            try {
                if (Desktop.getDesktop().isSupported(Desktop.Action.APP_ABOUT)) {
                    Desktop.getDesktop().setAboutHandler(null);
                }
            } catch (final UnsupportedOperationException e) {
                logger.error("The os does not support: 'desktop.setAboutHandler'", e);
            } catch (final SecurityException e) {
                logger.error("There was a security exception for: 'desktop.setAboutHandler'", e);
            }
        }

        try {
            // Clean up old packages as they consume a lot of hard drive space.
            // NOTE! This is a temp hack to give some hard drive space back to users.
            // The proper fix would be an upgrade feature where users can upgrade and downgrade as desired.
            prunePackages();

            if (headless) {
                Runtime.getRuntime().addShutdownHook(new Thread(Shutdown::runShutdownActions, "headless-shutdown"));
                handleExitSignals();
                Platform.setImplicitExit(false);
                kickLoading(null);
                return;
            }

            final Splash splash = new Splash();
            splash.shownProperty().addListener((observable, oldValue, newValue) -> {
                if (newValue) {
                    try {
                        kickLoading(splash);
                    } catch (Throwable t) {
                        t.printStackTrace();
                        logger.error("failed to kick loading", t);
                    }
                }
            });
            splash.show();
        } catch (Throwable t) {
            t.printStackTrace();
            logger.error("failed start", t);
            throw t;
        }
    }

    private static void handleExitSignals() {
        for (String name : new String[] {"INT", "TERM"}) {
            try {
                Signal.handle(new Signal(name), Start::exitOnSignal);
            } catch (IllegalArgumentException e) {
                logger.warn("could not handle SIG" + name, e);
            }
        }
    }

    private static void exitOnSignal(Signal signal) {
        exitCode = 128 + signal.getNumber();
        Platform.exit();
        try {
            Thread.sleep(10000);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
        logger.warn("JavaFX did not exit within 10 seconds of SIG" + signal.getName());
        System.exit(exitCode);
    }

    @Override
    public void stop() {
        Shutdown.runShutdownActions();
    }

    public static void main(String[] args) throws IOException {
        initializeLogging();
        for (String argument : args) {
            if ("--".equals(argument)) {
                break;
            }
            if (argument.startsWith("--headless=")) {
                System.err.println("--headless does not take a value");
                System.exit(1);
            }
            if ("--headless".equals(argument)) {
                System.setProperty("defold.headless", "true");
                System.setProperty("glass.platform", "headless");
                System.setProperty("prism.order", "sw");
                System.setProperty("java.awt.headless", "true");
            }
        }
        Start.launch(args);

        // JavaFX performs toolkit cleanup, including flushing the Windows clipboard,
        // after stop() returns. Wait for launch() to return before forcing the JVM
        // to exit despite remaining non-daemon threads, such as Clojure agents.
        System.exit(exitCode);
    }

    private static void initializeLogging() throws IOException {
        Path logDirectory = Editor.getLogDirectory();
        ch.qos.logback.classic.Logger root = (ch.qos.logback.classic.Logger) LoggerFactory.getLogger(Logger.ROOT_LOGGER_NAME);
        SLF4JBridgeHandler.removeHandlersForRootLogger();
        SLF4JBridgeHandler.install();

        RollingFileAppender<ILoggingEvent> appender = new RollingFileAppender<>();
        appender.setName("FILE");
        appender.setAppend(true);
        appender.setPrudent(true);
        appender.setContext(root.getLoggerContext());

        TimeBasedRollingPolicy<Object> rollingPolicy = new TimeBasedRollingPolicy<>();
        rollingPolicy.setMaxHistory(30);
        rollingPolicy.setFileNamePattern(logDirectory.resolve("editor2.%d{yyyy-MM-dd}.log").toString());
        rollingPolicy.setTotalSizeCap(FileSize.valueOf("1GB"));
        rollingPolicy.setContext(root.getLoggerContext());
        rollingPolicy.setParent(appender);
        appender.setRollingPolicy(rollingPolicy);
        rollingPolicy.start();

        PatternLayoutEncoder encoder = new PatternLayoutEncoder();
        encoder.setPattern("%d{yyyy-MM-dd HH:mm:ss.SSS} %-4relative [%thread] %-5level %logger{35} - %msg%n");
        encoder.setContext(root.getLoggerContext());
        encoder.start();

        appender.setEncoder(encoder);
        appender.start();

        root.addAppender(appender);
    }

}
