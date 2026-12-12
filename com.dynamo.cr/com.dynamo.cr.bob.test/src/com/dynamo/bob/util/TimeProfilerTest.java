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
import com.dynamo.bob.Progress;
import org.codehaus.jackson.JsonNode;
import org.codehaus.jackson.map.ObjectMapper;
import org.junit.Test;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class TimeProfilerTest {
    private static JsonNode readHtmlTiming(Path html) throws IOException {
        String content = Files.readString(html);
        String marker = "var data = ";
        int start = content.indexOf(marker);
        assertTrue("The HTML time report must include the timeline data", start >= 0);
        return new ObjectMapper().readTree(content.substring(start + marker.length()));
    }

    // Report options are command-specific: resolving libraries must not create build, timing, or bundle reports.
    @Test
    public void testReportsRequireTheirCommand() throws Exception {
        var directory = Files.createTempDirectory("command-reports");
        var bundleReport = directory.resolve("bundle-report.html");
        var buildReport = TimeProfiler.outputPath(bundleReport);
        var result = Bob.invoke(null, Progress.discarding(), null, new String[]{
                "--root", System.getProperty("user.dir") + "/test/time_profiler_project",
                "--build-report-html", buildReport.toString(),
                "--bundle-report-html", bundleReport.toString(),
                "resolve"
        });
        assertTrue(result.success);
        try (var files = Files.list(directory)) {
            assertEquals(0, files.count());
        }
        Files.delete(directory);
    }

    // Build flags write their size and timing outputs without the obsolete Live Update companion files.
    @Test
    public void testBuildReportGeneration() throws Exception {
        var cwd = System.getProperty("user.dir");
        var jsonReport = Files.createTempFile("time-profiler-test", "report.json");
        var jsonTimeReport = jsonReport.getParent().resolve(jsonReport.getFileName().toString().replace("report.json", "report_time.json"));
        var htmlReport = Files.createTempFile("time-profiler-test", "report.html");
        var htmlTimeReport = htmlReport.getParent().resolve(htmlReport.getFileName().toString().replace("report.html", "report_time.html"));

        assertFalse(Files.exists(htmlTimeReport));
        assertFalse(Files.exists(jsonTimeReport));
        assertEquals(0, Files.size(jsonReport));
        assertEquals(0, Files.size(htmlReport));

        var result = Bob.invoke(null, Progress.console(), null, new String[]{
                "--root", cwd + "/test/time_profiler_project",
                "--build-report-json", jsonReport.toString(),
                "--build-report-html", htmlReport.toString(),
                "--texture-compression",
                "--strip-executable",
                "--verbose",
                "--variant", "release",
                "--archive",
                "distclean", "resolve", "build", "bundle"
        });

        assertTrue(result.success);
        assertTrue(Files.exists(htmlTimeReport));
        assertTrue(Files.exists(jsonTimeReport));
        assertTrue(Files.size(jsonReport) > 0);
        assertTrue(Files.size(htmlReport) > 0);
        assertFalse(Files.exists(jsonReport.resolveSibling("excluded_" + jsonReport.getFileName())));
        assertFalse(Files.exists(htmlReport.resolveSibling("excluded_" + htmlReport.getFileName())));

        var jsonReportData = new ObjectMapper().readValue(jsonReport.toFile(), Map.class);
        assertNotNull(jsonReportData.get("build_options"));
        assertFalse(((List<?>) jsonReportData.get("resources")).isEmpty());

        var jsonTimeReportData = new ObjectMapper().readTree(jsonTimeReport.toFile());
        assertEquals("Main thread", jsonTimeReportData.path("data").path(0).path("name").asText());
        assertEquals(jsonTimeReportData, readHtmlTiming(htmlTimeReport));
    }

    // The editor's bundle report option emits both reports when bundling from a saved build.
    @Test
    public void testBundleReportGeneratesTimeReport() throws Exception {
        var directory = Files.createTempDirectory("bundle-time-profiler");
        var report = directory.resolve("report.html");
        var timing = directory.resolve("report_time.html");
        var args = new String[]{
                "--root", System.getProperty("user.dir") + "/test/time_profiler_project",
                "--output", "build/bundle-time-profiler",
                "--platform", "wasm-web",
                "--architectures", "wasm-web",
                "--bundle-output", directory.resolve("bundle").toString(),
                "--bundle-report-html", report.toString(),
                "build"
        };
        assertTrue(Bob.invoke(null, Progress.discarding(), null, args).success);
        assertFalse(Files.exists(report));
        assertFalse(Files.exists(timing));

        args[args.length - 1] = "bundle";
        assertTrue(Bob.invoke(null, Progress.discarding(), null, args).success);
        assertTrue(Files.size(report) > 0);
        var data = readHtmlTiming(timing);
        assertEquals("Main thread", data.path("data").path(0).path("name").asText());
        assertTrue(data.findValuesAsText("name").contains("Generating bundle size report"));
    }

    // Each report option selects the timing format even with a nonstandard, missing, or misleading extension.
    @Test
    public void testTimingReportFormatFollowsReportOption() throws Exception {
        Path directory = Files.createTempDirectory("time-profiler-formats");
        var result = Bob.invoke(null, Progress.discarding(), null, new String[]{
                "--root", System.getProperty("user.dir") + "/test/time_profiler_project",
                "--output", "build/time-profiler-formats",
                "--platform", "wasm-web",
                "--architectures", "wasm-web",
                "--bundle-output", directory.resolve("bundle").toString(),
                "--bundle-report-html", directory.resolve("size.htm").toString(),
                "--build-report-html", directory.resolve("build").toString(),
                "--build-report-json", directory.resolve("metrics.html").toString(),
                "build", "bundle"
        });
        assertTrue(result.success);
        JsonNode timeline = readHtmlTiming(directory.resolve("size_time.htm"));
        assertEquals("Main thread", timeline.path("data").path(0).path("name").asText());
        assertEquals(timeline, readHtmlTiming(directory.resolve("build_time")));
        assertEquals(timeline, new ObjectMapper().readTree(directory.resolve("metrics_time.html").toFile()));
    }

    // An explicit JSON report must survive a collision with the generated bundle timing report.
    @Test
    public void testReportPathCollisionFailsBeforeWriting() throws Exception {
        Path directory = Files.createTempDirectory("conflicting-report-paths");
        Path bundleReport = directory.resolve("report.html");
        Path buildReport = Files.writeString(directory.resolve("report_time.html"), "{}");
        Path bundleOutput = directory.resolve("bundle");

        try {
            Bob.invoke(null, Progress.discarding(), null, new String[]{
                    "--root", System.getProperty("user.dir") + "/test/time_profiler_project",
                    "--output", "build/conflicting-report-paths",
                    "--platform", "wasm-web",
                    "--architectures", "wasm-web",
                    "--bundle-output", bundleOutput.toString(),
                    "--bundle-report-html", bundleReport.toString(),
                    "--build-report-json", directory.resolve(".").resolve(buildReport.getFileName()).toString(),
                    "build", "bundle"
            });
            fail("Bob must reject conflicting report output paths");
        } catch (Bob.OptionValidationException expected) {
            assertEquals(1, expected.exitCode);
        }

        assertEquals("{}", Files.readString(buildReport));
        assertFalse(Files.exists(bundleReport));
        assertFalse(Files.exists(TimeProfiler.outputPath(buildReport)));
        assertFalse(Files.exists(bundleOutput));
    }

    // HTML and JSON preserve the same scope labels, and inline HTML escapes characters significant to scripts.
    @Test
    public void testTimingReportEmbedsSpecialCharacters() throws Exception {
        var directory = Files.createTempDirectory("time-profiler-encoding");
        var html = directory.resolve("report.html");
        var json = directory.resolve("report.json");
        String scope = "Compile <素材> & text";
        TimeProfiler.init(List.of(html.toFile(), json.toFile()));
        try {
            TimeProfiler.start(scope);
            TimeProfiler.stop();
        } finally {
            TimeProfiler.createReport();
        }

        var htmlTime = directory.resolve("report_time.html");
        var jsonTime = directory.resolve("report_time.json");
        var data = new ObjectMapper().readTree(jsonTime.toFile());
        assertTrue(data.findValuesAsText("name").contains(scope));
        assertFalse(Files.readString(htmlTime).contains(scope));
        assertEquals(data, readHtmlTiming(htmlTime));
    }

    @Test
    public void testMultipleBuildReportsInTheSameJVM() throws Exception {
        var cwd = System.getProperty("user.dir");
        var jsonReport1 = Files.createTempFile("time-profiler-test", "report.json");
        var jsonReport2 = Files.createTempFile("time-profiler-test", "report.json");
        assertEquals(0, Files.size(jsonReport1));
        assertEquals(0, Files.size(jsonReport2));
        var result1 = Bob.invoke(null, Progress.console(), null, new String[]{
                "--root", cwd + "/test/time_profiler_project",
                "--build-report-json", jsonReport1.toString(),
                "distclean", "resolve", "build"
        });
        assertTrue(result1.success);
        var result2 = Bob.invoke(null, Progress.console(), null, new String[]{
                "--root", cwd + "/test/time_profiler_project",
                "--build-report-json", jsonReport2.toString(),
                "distclean", "resolve", "build"
        });
        assertTrue(result2.success);
        assertTrue(Files.size(jsonReport1) > 0);
        assertTrue(Files.size(jsonReport2) > 0);
    }
}
