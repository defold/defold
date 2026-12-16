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
import com.dynamo.bob.Project;
import com.dynamo.bob.archive.packages.PackageReport;
import com.fasterxml.jackson.databind.node.ObjectNode;
import com.samskivert.mustache.Mustache;
import com.samskivert.mustache.Template;
import org.apache.commons.io.FilenameUtils;
import org.apache.commons.io.IOUtils;
import org.codehaus.jackson.JsonFactory;
import org.codehaus.jackson.JsonGenerator;

import java.io.BufferedWriter;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.StringWriter;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.regex.Pattern;

/**
 * Generates reports in JSON and HTML from compiled resources or bundle package data.
 */
public class ReportGenerator {

    public static final String REPORT_VERSION_NUMBER = "1.0.0";

    // Both legacy formats start their report data with these fields. HTML embeds the JSON in a script.
    private static final Pattern LEGACY_REPORT_HEADER = Pattern.compile(
            "(?:^|var report_data = )\\{\\s*\"report_version\"\\s*:\\s*\"1\\.0\\.0\"\\s*,\\s*\"project_name\"\\s*:");

    private static boolean isLegacyBuildReport(Path path) {
        if (!Files.isRegularFile(path)) {
            return false;
        }
        try (InputStream input = Files.newInputStream(path)) {
            String header = new String(input.readNBytes(512), StandardCharsets.UTF_8);
            return LEGACY_REPORT_HEADER.matcher(header).find();
        } catch (IOException e) {
            // Only claim a pre-existing file if we can identify it as a Bob report.
            return false;
        }
    }

    /** Current outputs and surviving legacy reports must stay out of package source inputs. */
    public static Set<Path> outputPaths(Project project) {
        Set<Path> paths = new HashSet<>();
        for (String format : List.of("json", "html")) {
            String option = "build-report-" + format;
            if (!project.hasOption(option)) continue;
            Path path = Path.of(project.option(option, "report." + format)).toAbsolutePath().normalize();
            paths.add(path);
            paths.add(TimeProfiler.outputPath(path));
            Path legacyReport = path.resolveSibling("excluded_" + path.getFileName());
            if (isLegacyBuildReport(legacyReport)) {
                paths.add(legacyReport);
            }
        }
        if (project.hasOption("bundle-report-html")) {
            Path path = Path.of(project.option("bundle-report-html", "bundle-report.html")).toAbsolutePath().normalize();
            paths.add(path);
            paths.add(TimeProfiler.outputPath(path));
        }
        return paths;
    }

    /**
     * Helper class to keep track resources sizes/flags used by a project.
     */
    private static class ResourceEntry {
        String path;
        long size;
        long compressedSize;
        boolean encrypted;

        public ResourceEntry(String path, long size, long compressedSize, boolean encrypted) {
            this.path = path;
            this.size = size;
            this.compressedSize = compressedSize;
            this.encrypted = encrypted;
        }
        public ResourceEntry(String path, long size) {
            this(path, size, size, false);
        }
    }

    private final Project project;
    private final Map<String, ResourceEntry> resources = new HashMap<>();
    private final ObjectNode packageReport;

    /**
     * Creates a ReportGenerator that looks into the supplied project instance
     * for build options, projects properties and resource ouputs.
     * The project is parsed on creation so the Project must have finished
     * building before creating a report generator.
     * @param project A Project instance
     */
    public ReportGenerator(Project project) throws IOException {
        this(project, false);
    }

    public ReportGenerator(Project project, boolean bundleReport) throws IOException {
        this.project = project;

        if (bundleReport) {
            packageReport = PackageReport.read(project);
            for (var row : packageReport.withArray("package_resources")) {
                // Keep the summary's resources list limited to Base. Package rows carry full membership.
                for (var name : row.withArray("packages")) {
                    if (name.asText().equals("base")) {
                        ResourceEntry entry = new ResourceEntry(row.get("file").asText(), row.get("size").asLong(),
                                row.get("compressed_size").asLong(), row.get("encrypted").asBoolean());
                        resources.put(entry.path, entry);
                        break;
                    }
                }
            }
        } else {
            packageReport = null;
            parseFromDisk();
        }
    }

    /**
     * Gathers file sizes from files on disk
     */
    private void parseFromDisk() throws IOException {

        String rootDir = FilenameUtils.concat(project.getRootDirectory(), project.getBuildDirectory());

        for (String output : project.getOutputs().keySet()) {

            String filePath = output.substring(rootDir.length());
            File file = new File(output);
            long size = file.length();

            if (this.resources.containsKey(filePath)) {
                ResourceEntry resEntry = this.resources.get(filePath);
                resEntry.size = size;
                resEntry.compressedSize = size;
                resEntry.encrypted = false;
            } else {
                ResourceEntry resEntry = new ResourceEntry(filePath, size);
                this.resources.put(filePath, resEntry);
            }

        }
    }

    /** Serializes the resource report, including package details when bundling. */
    public String generateResourceReportJSON() throws IOException {
        StringWriter strWriter = new StringWriter();
        BufferedWriter writer = null;
        JsonGenerator generator = null;

        try {
            writer = new BufferedWriter(strWriter);
            generator = (new JsonFactory()).createJsonGenerator(writer);
            generator.useDefaultPrettyPrinter();

            // Get game.project properties
            BobProjectProperties projectProperties = project.getProjectProperties();

            // General/project info
            generator.writeStartObject();
            generator.writeFieldName("report_version");
            generator.writeString(REPORT_VERSION_NUMBER);
            generator.writeFieldName("project_name");
            generator.writeString(projectProperties.getStringValue("project", "title"));
            generator.writeStringField("project_version", projectProperties.getStringValue("project", "version"));
            generator.writeFieldName("build_timestamp");
            generator.writeNumber(System.currentTimeMillis() / 1000L);

            // Create dictionary for build options
            generator.writeFieldName("build_options");
            generator.writeStartObject();
            String key;
            for (Map.Entry<String, String> entry : project.getOptions().entrySet() ) {
                key = entry.getKey();
                if (key.equals("auth") || key.equals("email"))
                {
                    continue;
                }
                generator.writeFieldName(key);
                generator.writeString(entry.getValue());
            }
            generator.writeEndObject();

            // Resources
            generator.writeFieldName("resources");
            generator.writeStartArray();
            for (ResourceEntry resource : resources.values()) {
                generator.writeStartObject();
                generator.writeFieldName("file");
                generator.writeString(resource.path);
                generator.writeFieldName("size");
                generator.writeNumber(resource.size);
                generator.writeFieldName("compressed_size");
                generator.writeNumber(resource.compressedSize);
                generator.writeFieldName("encrypted");
                generator.writeBoolean(resource.encrypted);
                generator.writeEndObject();
            }
            generator.writeEndArray();

            if (packageReport != null) {
                generator.writeFieldName("packages");
                generator.writeRawValue(packageReport.get("packages").toString());
                generator.writeFieldName("package_resources");
                generator.writeRawValue(packageReport.get("package_resources").toString());
            }

            generator.writeEndObject();
        }
        finally {
            if (null != generator) {
                generator.close();
            }
            IOUtils.closeQuietly(writer);
        }
        return strWriter.toString();
    }

    /**
     * Generates and returns a HTML file, as a string (inlines the supplied
     * JSON report data).
     * @param jsonReportData JSON report data to be inlined
     */
    public String generateHTML(String jsonReportData) throws IOException {
        InputStream templateStream = Bob.class.getResourceAsStream("/lib/report_template.html");
        try {
            StringWriter writer = new StringWriter();
            IOUtils.copy(templateStream, writer, StandardCharsets.UTF_8);
            String templateString = writer.toString();

            HashMap<String, Object> ctx = new HashMap<String, Object>();
            // JSON is embedded in a script element, where a literal closing tag would end the data prematurely.
            ctx.put("json-data", jsonReportData.replace("<", "\\u003c").replace(">", "\\u003e")
                    .replace("&", "\\u0026").replace("\u2028", "\\u2028").replace("\u2029", "\\u2029"));

            Template template = Mustache.compiler().compile(templateString);
            StringWriter sw = new StringWriter();
            template.execute(ctx, sw);
            sw.flush();

            return sw.toString();
        } catch (IOException e) {
            throw new IOException("Error while reading report template: " + e);
        }
        finally {
            IOUtils.closeQuietly(templateStream);
        }
    }

}
