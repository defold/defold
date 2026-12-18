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

package com.dynamo.bob.tools;


import com.dynamo.bob.Bob;
import com.dynamo.bob.Platform;
import com.dynamo.bob.logging.Logger;
import com.dynamo.bob.util.Exec;
import com.dynamo.bob.util.Exec.Result;
import com.dynamo.bob.util.TimeProfiler;
import org.apache.commons.codec.digest.DigestUtils;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.net.URI;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;


public class AndroidTools {
    private static Logger logger = Logger.getLogger(AndroidTools.class.getName());

    private static boolean initialized = false;
    private static File bundletoolJar;

    private static void extractOptionalResource(File rootFolder, String path, boolean executable) throws IOException {
        File f = new File(rootFolder, path);
        if (f.exists()) {
            return;
        }
        URL url = Bob.class.getResource("/" + path);
        if (url != null) {
            f.getParentFile().mkdirs();
            Bob.atomicCopy(url, f, executable);
        }
    }

    /**
     * Execute a command.
     * @param args List of arguments
     * @return The result
     */
    public static Result exec(List<String> args) throws IOException {
        init();
        logger.info("exec: " + String.join(" ", args));
        Result res = Exec.execResult(args.toArray(String[]::new));
        String stdout = new String(res.stdOutErr, StandardCharsets.UTF_8);
        if (res.ret != 0) {
            throw new IOException(stdout);
        }
        else {
            logger.info("result: %s", stdout);
        }
        return res;
    }

    public static Result exec(String... args) throws IOException {
        return exec(Arrays.asList(args));
    }

    private static synchronized File getBundletoolJar() throws IOException {
        if (bundletoolJar == null) {
            URL source = Bob.class.getResource("/libexec/bundletool-all.jar");
            if (source == null) {
                source = new File(Bob.getLibExecPath("bundletool-all.jar")).toURI().toURL();
            }
            // A shared DM_BOB_ROOTFOLDER can contain tools extracted by older Bob versions.
            String digest;
            try (InputStream input = source.openStream()) {
                digest = DigestUtils.sha256Hex(input);
            }
            File jar = new File(Bob.getRootFolder(), "bundletool/" + digest + "/bundletool-all.jar");
            Bob.atomicCopy(source, jar, false);
            bundletoolJar = jar;
        }
        return bundletoolJar;
    }

    private static String getAapt2Path() throws IOException {
        Platform host = Platform.getHostPlatform();
        String entry;
        if (host == Platform.X86_64Win32) {
            entry = "windows/aapt2.exe";
        } else if (host == Platform.X86_64Linux) {
            entry = "linux/aapt2";
        } else if (host == Platform.X86_64MacOS || host == Platform.Arm64MacOS) {
            entry = "macos/aapt2";
        } else {
            throw new IOException("aapt2 is not available for host platform " + host.getPair());
        }
        File jar = getBundletoolJar();
        File executable = new File(jar.getParentFile(), entry);
        URL source = URI.create("jar:" + jar.toURI().toASCIIString().replace("!", "%21") + "!/" + entry).toURL();
        Bob.atomicCopy(source, executable, true);
        return executable.getAbsolutePath();
    }

    public static synchronized void init() {
        TimeProfiler.start("Init Android");
        if (!initialized)
        {
            Bob.init();
            File rootFolder = Bob.getRootFolder();
            try {
                // NOTE: android.jar and classes.dex are only available in "full bob", i.e. from CI
                URL androidJar = Bob.class.getResource("/lib/android.jar");
                if (androidJar != null) {
                    File f = new File(rootFolder, "lib/android.jar");
                    Bob.atomicCopy(androidJar, f, false);
                }
                URL classesDex = Bob.class.getResource("/lib/classes.dex");
                if (classesDex != null) {
                    File f = new File(rootFolder, "lib/classes.dex");
                    Bob.atomicCopy(classesDex, f, false);
                }
                extractOptionalResource(rootFolder, "libexec/armv7-android/libvkquality.so", false);
                extractOptionalResource(rootFolder, "libexec/arm64-android/libvkquality.so", false);
                extractOptionalResource(rootFolder, "libexec/x86_64-android/libvkquality.so", false);

            } catch (Exception e) {
                throw new RuntimeException("Failed to initialize Android tools for host platform " + Platform.getHostPlatform().getPair(), e);
            }
            initialized = true;
        }
        TimeProfiler.stop();
    }


    /**
     * Run the Java jarsigner tool
     * https://docs.oracle.com/en/java/javase/21/docs/specs/man/jarsigner.html
     * @param jarsignerargs List of jarsigner arguments
     * @return The result of running jarsigner
     */
    public static Result jarsigner(List<String> jarsignerargs) throws IOException {
        init();

        List<String> args = new ArrayList<>();
        args.add(ToolsHelper.getJavaBinFile("jarsigner"));
        args.addAll(jarsignerargs);

        return exec(args);
    }

    /**
     * Run the Android Asset Packaging Tool with a set of arguments
     * https://developer.android.com/tools/aapt2
     * @param aapt2args List of aapt2 arguments
     * @return The result of running aapt2
     */
    public static Result aapt2(List<String> aapt2args) throws IOException {
        init();

        String aapt2 = getAapt2Path();

        List<String> args = new ArrayList<>();
        args.add(aapt2);
        args.addAll(aapt2args);

        return exec(args);
    }

    /**
     * Run the Android bundle tool
     * https://developer.android.com/tools/bundletool
     * @param bundletoolargs List of bundletool arguments
     * @return The result of running bundletool
     */
    public static Result bundletool(List<String> bundletoolargs) throws IOException {
        init();

        List<String> args = new ArrayList<>();
        args.add(ToolsHelper.getJavaBinFile("java"));
        // bundletool's bundled protobuf uses sun.misc.Unsafe, which makes the JVM print deprecation warnings
        args.add("--sun-misc-unsafe-memory-access=allow");
        args.add("-jar");
        args.add(getBundletoolJar().getAbsolutePath());
        args.addAll(bundletoolargs);
        // Reuse Bob's extracted tool when generating APK sets, including from a cache path containing '!'.
        if (!bundletoolargs.isEmpty() && bundletoolargs.get(0).equals("build-apks")
                && bundletoolargs.stream().noneMatch(arg -> arg.equals("--aapt2") || arg.startsWith("--aapt2="))) {
            args.add("--aapt2=" + getAapt2Path());
        }

        return exec(args);
    }


    public static void main(String[] args) throws Exception {
        if (args.length == 0) {
            System.out.println("Usage: AndroidTools <aapt2|bundletool|jarsigner> <arg1..n>");
            return;
        }

        // create list of args, starting from the second value (first is the command to run)
        List<String> argslist = new ArrayList<>(Arrays.asList(args).subList(1, args.length));

        final String command = args[0];
        switch (command) {
            case "aapt2":
                aapt2(argslist);
                break;
            case "bundletool":
                bundletool(argslist);
                break;
            case "jarsigner":
                jarsigner(argslist);
                break;
            default:
                System.out.println("Unknown command: " + command);
        }
    }
}
