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

import com.defold.extension.pipeline.IPlatformProvider;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.net.URLDecoder;
import java.nio.file.NoSuchFileException;
import java.util.List;
import java.util.ArrayList;
import java.util.Enumeration;
import java.util.HashSet;
import java.util.Set;
import java.util.jar.JarEntry;
import java.util.jar.JarFile;
import java.net.URL;
import java.net.URLClassLoader;

import org.apache.commons.io.IOUtils;

public class ClassLoaderScanner implements IClassScanner {

    private List<URL> extraJars = new ArrayList<>();
    private URLClassLoader classLoader;
    private boolean dirty = true;
    private ClassLoader baseClassLoader = null;

    public ClassLoaderScanner() {
        baseClassLoader = this.getClass().getClassLoader();
    }

    public ClassLoaderScanner(ClassLoader loader) {
        baseClassLoader = loader;
    }

    private static void scanDir(File dir, String packageName, Set<String> classes) {
        File[] files = dir.listFiles();
        for (File file : files) {
            if (file.isDirectory()) {
                scanDir(file, packageName + "." + file.getName(), classes);
            } else if (file.getName().endsWith(".class")) {
                String name = file.getName();
                name = name.replace("/", ".").replace("\\", ".");
                name = name.substring(0, name.length() - 6);
                classes.add(packageName + "." + name);
            }
        }
    }

    private static boolean isMissingFileException(Throwable e) {
        while (e != null) {
            if (e instanceof FileNotFoundException || e instanceof NoSuchFileException) {
                return true;
            }
            e = e.getCause();
        }
        return false;
    }

    private static void scanJar(URL resource, String pkgname, Set<String> classes) throws IOException {
        String relPath = pkgname.replace('.', '/');
        String resPath = resource.getPath();
        String jarPath = resPath.replaceFirst("[.]jar[!].*", ".jar").replaceFirst("file:", "");
        JarFile jarFile = new JarFile(URLDecoder.decode(jarPath, "UTF-8"));
        try {
            Enumeration<JarEntry> entries = jarFile.entries();
            while (entries.hasMoreElements()) {
                JarEntry entry = entries.nextElement();
                String entryName = entry.getName();
                String className = null;
                if (entryName.endsWith(".class") && entryName.startsWith(relPath) && entryName.length() > (relPath.length() + "/".length())) {
                    className = entryName.replace('/', '.').replace('\\', '.').replace(".class", "");
                    classes.add(className);
                }
            }
        } finally {
            IOUtils.closeQuietly(jarFile);
        }
    }

    // Implemented as a stack
    // The last inserted file takes precedence
    @Override
    public void addUrl(File file) {
        try {
            URL url = file.toURI().toURL();
            extraJars.add(0, url);
            dirty = true;
        } catch (Exception e) {
            throw new RuntimeException(String.format("Couldn't add '%s' to list of jars", file), e);
        }
    }

    @Override
    public ClassLoader getClassLoader() {
        if (classLoader == null || dirty) {
            try {
                URL[] urls = extraJars.toArray(new URL[0]);
                classLoader = new URLClassLoader(urls, baseClassLoader) {
                    // Editor class loaders also contain JARs from previously mounted dependencies.
                    // Discover platform services only from the current project's plugin URLs.
                    @Override
                    public Enumeration<URL> getResources(String name) throws IOException {
                        if (name.equals("META-INF/services/" + IPlatformProvider.class.getName())) {
                            return findResources(name);
                        }
                        return super.getResources(name);
                    }
                };
            } catch (Exception e) {
                throw new RuntimeException("Couldn't create custom class loader", e);
            }
            dirty = false;
        }
        return classLoader;
    }

    void close() throws IOException {
        if (classLoader != null) {
            classLoader.close();
            classLoader = null;
        }
    }

    private static void scanLoader(ClassLoader classLoader, String pkg, Set<String> classes) {
        try {
            Enumeration<URL> e = classLoader.getResources(pkg.replace(".", "/"));
            while (e.hasMoreElements()) {
                URL url = e.nextElement();
                String protocol = url.getProtocol();
                if (protocol.equals("file")) {
                    File dir = new File(url.getFile());
                    scanDir(dir, pkg, classes);
                } else if (protocol.equals("jar")) {
                    try {
                        scanJar(url, pkg, classes);
                    } catch (IOException ex) {
                        if (!isMissingFileException(ex)) {
                            throw new RuntimeException(ex);
                        }
                    }
                }
            }
        } catch (IOException e) {
            throw new RuntimeException(e);
        }
    }

    public static Set<String> scanClassLoader(ClassLoader classLoader, String pkg) {
        // Called by the editor.
        Set<String> classes = new HashSet<String>();
        scanLoader(classLoader, pkg, classes);
        return classes;
    }

    @Override
    public Set<String> scan(String pkg) {
        ClassLoader classLoader = getClassLoader();
        return scanClassLoader(classLoader, pkg);
    }
}
