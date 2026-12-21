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

package com.dynamo.bob.util;

import com.dynamo.bob.Bob;
import org.apache.commons.io.FilenameUtils;
import org.apache.commons.io.IOUtils;
import org.codehaus.jackson.JsonFactory;
import org.codehaus.jackson.JsonGenerator;
import org.codehaus.jackson.SerializableString;
import org.codehaus.jackson.io.CharacterEscapes;
import org.codehaus.jackson.io.SerializedString;

import java.io.BufferedWriter;
import java.io.File;
import java.io.FileWriter;
import java.io.IOException;
import java.io.InputStream;
import java.io.StringWriter;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * Class helps to profile time of the Bob tool and generate report.
 */
public class TimeProfiler {

    public enum ReportFormat { JSON, HTML }

    private static final String FILENAME_POSTFIX = "_time";

    private static final CharacterEscapes HTML_SCRIPT_ESCAPES = new CharacterEscapes() {
        private final int[] escapes = CharacterEscapes.standardAsciiEscapesForJSON();
        {
            escapes['<'] = ESCAPE_STANDARD;
            escapes['>'] = ESCAPE_STANDARD;
            escapes['&'] = ESCAPE_STANDARD;
        }

        @Override
        public int[] getEscapeCodesForAscii() {
            return escapes;
        }

        @Override
        public SerializableString getEscapeSequence(int ch) {
            return switch (ch) {
                case 0x2028 -> new SerializedString("\\u2028");
                case 0x2029 -> new SerializedString("\\u2029");
                default -> null;
            };
        }
    };

    public static Path outputPath(Path report) {
        String name = report.getFileName().toString();
        String extension = FilenameUtils.getExtension(name);
        String suffix = extension.isEmpty() ? "" : "." + extension;
        return report.resolveSibling(FilenameUtils.getBaseName(name) + FILENAME_POSTFIX + suffix);
    }

    /**
     * Helper class that contains profiling data and represents a linked list of scopes hierarchy.
     */
    public static class ProfilingScope {
        public long startTime;
        public long endTime;
        HashMap<String, Object> data;

        public ProfilingScope parent;
        public ArrayList<ProfilingScope> children;

        public ProfilingScope() {}

        public void addData(String fieldName, Object value) {
            if (data == null) {
                data = new HashMap<>();
            }
            data.put(fieldName, value);
        }

        public void stop() {
            endTime = System.currentTimeMillis();
            TimeProfiler.setCurrentScope(this.parent);
        }
    }

    /**
     * Helper class that contains marks data.
     */
    private static class ProfilingMark {
        public String shortName;
        public String fullName;
        public String color;
        public long timestamp;
    }

    private static final ArrayList<ProfilingMark> marks = new ArrayList<>();
    private static long buildTime;
    private static final Map<Long, ProfilingScope> rootScopes = new ConcurrentHashMap<>();
    private static long mainThreadId;
    private static final Map<Long, ProfilingScope> currentScopes = new ConcurrentHashMap<>();
    private static Map<Path, ReportFormat> reportFiles;

    private static long time() {
        return System.currentTimeMillis();
    }

    private static void generateJsonRecursively(JsonGenerator generator, ProfilingScope scope) throws IOException {
        generator.writeStartObject();
        generator.writeFieldName("start");
        generator.writeNumber(scope.startTime - buildTime);
        generator.writeFieldName("duration");
        generator.writeNumber(scope.endTime - scope.startTime);
        if (scope.data != null) {
            for (Map.Entry<String, Object> entry : scope.data.entrySet()) {
                generator.writeFieldName(entry.getKey());
                generator.writeObject(entry.getValue());
            }
        }
        if (scope.children != null) {
            generator.writeFieldName("children");
            generator.writeStartArray();
            for (ProfilingScope childScope : scope.children) {
                generateJsonRecursively(generator, childScope);
            }
            generator.writeEndArray();
        }
        generator.writeEndObject();
    }

    private static void generateJSON(BufferedWriter writer, boolean inlineHtml) throws IOException {
        JsonGenerator generator = null;
        try {
            generator = (new JsonFactory()).createJsonGenerator(writer);
            if (inlineHtml) {
                generator.setCharacterEscapes(HTML_SCRIPT_ESCAPES);
            }
            generator.useDefaultPrettyPrinter();
            generator.writeStartObject();
            generator.writeFieldName("data");
            generator.writeStartArray();

            List<ProfilingScope> sortedScopes = new ArrayList<>(rootScopes.values());
            ProfilingScope mainScope = rootScopes.get(mainThreadId);
            if (mainScope != null) {
                // Put the main thread first in every output without consuming its scope.
                generateJsonRecursively(generator, mainScope);
                sortedScopes.remove(mainScope);
            }
            Collections.sort(sortedScopes, Comparator.comparing((ProfilingScope scope) -> (String) scope.data.get("name")));
            for (ProfilingScope scope : sortedScopes) {
                generateJsonRecursively(generator, scope);
            }

            generator.writeEndArray();
            generator.writeFieldName("marks");
            generator.writeStartArray();
            for (ProfilingMark mark : marks) {
                generator.writeStartObject();
                generator.writeFieldName("shortName");
                generator.writeString(mark.shortName);
                generator.writeFieldName("fullName");
                generator.writeString(mark.fullName);
                generator.writeFieldName("color");
                generator.writeString(mark.color);
                generator.writeFieldName("timestamp");
                generator.writeNumber(mark.timestamp - buildTime);
                generator.writeEndObject();
            }
            generator.writeEndArray();
            generator.writeEndObject();
        } finally {
            if (generator != null) {
                generator.flush();
            }
        }
    }

    public static String[] getHtmlContent() throws IOException {
        try (InputStream templateStream = Bob.class.getResourceAsStream("/lib/time_report_template.html")) {
            if (templateStream == null) {
                throw new IOException("Missing time report template");
            }
            StringWriter writer = new StringWriter();
            IOUtils.copy(templateStream, writer, StandardCharsets.UTF_8);
            String templateString = writer.toString();
            String token = "{{{json-data}}}";
            int tokenIndex = templateString.indexOf(token);
            if (tokenIndex < 0) {
                throw new IOException("Missing data marker in time report template");
            }
            String beforeToken = templateString.substring(0, tokenIndex);
            String afterToken = templateString.substring(tokenIndex + token.length());
            return new String[] {beforeToken, afterToken};
        }
    }

    public static void createReport() {
        long reportStartTime = time();
        try {
            if (reportFiles == null) {
                return;
            }

            for (ProfilingScope rootScope : rootScopes.values()) {
                rootScope.endTime = reportStartTime;
            }

            // Close all unclosed scopes
            for (ProfilingScope scope : currentScopes.values()) {
                while (scope != null && scope.endTime == 0) {
                    scope.addData("forceFinishedScope", true);
                    scope.addData("color", "#FF0000");
                    scope.endTime = time();
                    scope = scope.parent;
                }
            }

            for (var report : reportFiles.entrySet()) {
                Path destination = outputPath(report.getKey()).toAbsolutePath();
                Files.createDirectories(destination.getParent());
                int bufferSize = 8 * 1024 * 1024; // 8 MB in bytes
                try (BufferedWriter writer = new BufferedWriter(new FileWriter(destination.toFile(), StandardCharsets.UTF_8), bufferSize)) {
                    switch (report.getValue()) {
                        case JSON -> generateJSON(writer, false);
                        case HTML -> {
                            String[] htmlContent = getHtmlContent();
                            writer.write(htmlContent[0]);
                            generateJSON(writer, true);
                            writer.write(htmlContent[1]);
                        }
                    }
                }
            }
        } catch (Exception e) {
            throw new RuntimeException(e);
        } finally {
            marks.clear();
            currentScopes.clear();
            rootScopes.clear();
            reportFiles = null;
        }

        long reportEndTime = time();
        System.out.printf("Time profiler report creation took %.2f seconds\n", (reportEndTime - reportStartTime) / 1000.0f);
    }

    private static long getCurrentThreadId() {
        return Thread.currentThread().threadId();
    }

    private static void setCurrentScope(ProfilingScope scope) {
        currentScopes.put(getCurrentThreadId(), scope);
    }

    public static ProfilingScope getCurrentScope() {
        long threadId = getCurrentThreadId();
        ProfilingScope profilingScope = currentScopes.get(getCurrentThreadId());
        if (profilingScope == null) {
            ProfilingScope newRoot = new ProfilingScope();
            newRoot.startTime = time(); // Initialize properly
            newRoot.addData("name", "Thread " + threadId);
            newRoot.children = new ArrayList<>();
            rootScopes.put(threadId, newRoot);
            setCurrentScope(newRoot);
            profilingScope = newRoot;
        }
        return profilingScope;
    }

    /** Initializes profiling for callers that specify the format through a .json or .html filename. */
    public static void init(List<File> reportFiles) throws IOException {
        Map<Path, ReportFormat> formats = new LinkedHashMap<>();
        for (File file : reportFiles) {
            switch (FilenameUtils.getExtension(file.getName())) {
                case "json" -> formats.put(file.toPath(), ReportFormat.JSON);
                case "html" -> formats.put(file.toPath(), ReportFormat.HTML);
                default -> System.err.println("Unsupported time report extension for " + file);
            }
        }
        init(formats);
    }

    public static void init(Map<Path, ReportFormat> reportFiles) {
        if (TimeProfiler.reportFiles != null) {
            throw new RuntimeException("TimeProfiler.init() called while profiling was already in progress");
        }
        TimeProfiler.reportFiles = new LinkedHashMap<>(reportFiles);

        long startTime = time();
        buildTime = startTime;
        mainThreadId = getCurrentThreadId();

        ProfilingScope mainRoot = new ProfilingScope();
        mainRoot.startTime = startTime;
        mainRoot.addData("name", "Main thread");
        rootScopes.put(mainThreadId, mainRoot);
        setCurrentScope(mainRoot);

        ProfilingScope initScope = new ProfilingScope();
        initScope.addData("name", "Time Profiler init");
        initScope.startTime = startTime;
        initScope.endTime = time();
        mainRoot.children = new ArrayList<>();
        mainRoot.children.add(initScope);
        initScope.parent = mainRoot;
    }

    public static void  addScopeToCurrentThread(ProfilingScope scope) {
        if (scope == null) {
            return;
        }
        ProfilingScope currentScope = getCurrentScope();
        if (currentScope.children == null) {
            currentScope.children = new ArrayList<>();
        }
        currentScope.children.add(scope);
        scope.parent = currentScope;
    }

    public static void start() {
        start(null);
    }

    public static void start(String scopeName) {
        ProfilingScope scope = new ProfilingScope();
        scope.startTime = time();
        if (scopeName != null) {
            scope.addData("name", scopeName);
        }
        addScopeToCurrentThread(scope);
        setCurrentScope(scope);
    }

    public static void start(String fmt, Object... args) {
        start(String.format(fmt, args));
    }

    public static void stop() {
        final ProfilingScope scope = getCurrentScope();
        if (scope != null) scope.stop();
    }

    public static void addData(String fieldName, Object data) {
        final ProfilingScope scope = getCurrentScope();
        if (scope != null) scope.addData(fieldName, data);
    }

    public static void addMark(String shortName, String fullName, String color) {
        ProfilingMark mark = new ProfilingMark();
        mark.timestamp = time();
        mark.shortName = shortName;
        mark.fullName = fullName;
        mark.color = color;
        marks.add(mark);
    }

    public static void addMark(String shortName) {
        addMark(shortName, shortName, "#EADDCA");
    }

    public static void addMark(String shortName, String fullName) {
        addMark(shortName, shortName, "#EADDCA");
    }
}
