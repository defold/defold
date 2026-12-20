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

package com.dynamo.bob.test;

import com.dynamo.bob.Bob;
import com.dynamo.bob.Builder;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.ClassLoaderScanner;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.CopyBuilder;
import com.dynamo.bob.MultipleCompileException;
import com.dynamo.bob.Progress;
import com.dynamo.bob.Project;
import com.dynamo.bob.Task;
import com.dynamo.bob.Task.TaskBuilder;
import com.dynamo.bob.TaskResult;
import com.dynamo.bob.fs.IResource;
import com.dynamo.bob.fs.ResourceUtil;
import com.dynamo.bob.test.util.MockFileSystem;
import com.dynamo.bob.test.util.MockResource;
import org.apache.commons.io.FileUtils;
import org.apache.commons.io.FilenameUtils;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;

import java.io.File;
import java.io.IOException;
import java.net.URI;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.Set;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

import static org.hamcrest.CoreMatchers.hasItem;
import static org.hamcrest.CoreMatchers.is;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertThat;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class JBobTest {
    @BuilderParams(name = "InCopyBuilder", inExts = ".in", outExt = ".out")
    public static class InCopyBuilder extends CopyBuilder {}

    @BuilderParams(name = "InCopyBuilderMulti", inExts = ".in2", outExt = ".out")
    public static class InCopyBuilderMulti extends InCopyBuilder {}

    @BuilderParams(name = "OutputFlags", inExts = ".outputflags", outExt = ".flagsc", isCacheble = true)
    public static class OutputFlagsBuilder extends Builder {
        @Override
        public Task create(IResource input) {
            return Task.newBuilder(this)
                    .setName(params.name())
                    .addInput(input)
                    .addOutput(input.changeExt(".uncompressed"), Task.OutputFlags.UNCOMPRESSED)
                    .addOutput(input.changeExt(".encrypted"), Task.OutputFlags.ENCRYPTED)
                    .addOutput(input.changeExt(".both"), Task.OutputFlags.UNCOMPRESSED, Task.OutputFlags.ENCRYPTED)
                    .addOutput(input.changeExt(".plain"))
                    .build();
        }

        @Override
        public void build(Task task) throws IOException, CompileExceptionError {
            if (project.hasOption("fail-output-build")) {
                throw new CompileExceptionError(task.firstInput(), 0, "Builder must not run");
            }
            for (IResource output : task.getOutputs()) {
                output.setContent(task.firstInput().getContent());
            }
        }
    }

    @BuilderParams(name = "Stateful", inExts = ".stateful", outExt = ".statefulc", isCacheble = true)
    public static class StatefulBuilder extends CopyBuilder {
        private byte[] state;
        private int buildCount;
        private int clearCount;

        @Override
        public Task create(IResource input) throws IOException, CompileExceptionError {
            state = input.getContent();
            return super.create(input);
        }

        @Override
        public void build(Task task) throws IOException, CompileExceptionError {
            ++buildCount;
            assertNotNull("State from create must remain available until the final build attempt", state);
            switch (project.option("stateful-builder-outcome", "success")) {
                case "compile-error":
                    throw new CompileExceptionError(task.firstInput(), 0, "Expected compile error");
                case "runtime-error":
                    throw new IllegalStateException("Expected runtime error");
                case "missing-output":
                    return;
                case "retry":
                    if (buildCount == 1) {
                        throw new OutOfMemoryError("Simulated retry");
                    }
                    break;
            }
            task.output(0).setContent(state);
        }

        @Override
        public void clearState() {
            ++clearCount;
            state = null;
        }
    }

    @BuilderParams(name = "ConstructorException", inExts = ".in_constructor_error", outExt = ".out")
    public static class ConstructorExceptionBuilder extends CopyBuilder {
        static final CompileExceptionError ERROR = new CompileExceptionError("Failed to construct builder");

        public ConstructorExceptionBuilder() throws CompileExceptionError {
            throw ERROR;
        }
    }

    @BuilderParams(name = "CBuilder", inExts = ".c", outExt = ".o")
    public static class CBuilder extends CopyBuilder {
        @Override
        public void signature(MessageDigest digest) {
            digest.update(project.option("COPTIM", "").getBytes());
        }
    }

    @BuilderParams(name = "NoOutput", inExts = ".nooutput", outExt = ".nooutputc")
    public static class NoOutputBuilder extends CopyBuilder {
        @Override
        public void build(Task task) {
        }
    }

    @BuilderParams(name = "FailingBuilder", inExts = ".in_err", outExt = ".out_err")
    public static class FailingBuilder extends Builder {
        @Override
        public Task create(IResource input) throws IOException, CompileExceptionError {
            return defaultTask(input);
        }

        @Override
        public void build(Task task) throws CompileExceptionError {
            throw new CompileExceptionError(task.input(0), 0, "Failed to build");
        }
    }

    @BuilderParams(name = "CreateException", inExts = ".in_ce", outExt = ".out_ce")
    public static class CreateExceptionBuilder extends Builder {
        @Override
        public Task create(IResource input) {
            throw new RuntimeException("error");
        }

        @Override
        public void build(Task task) throws CompileExceptionError {
        }
    }


    @BuilderParams(name = "DynamicBuilder", inExts = ".dynamic", outExt = ".number")
    public static class DynamicBuilder extends Builder {

        @Override
        public Task create(IResource input) throws IOException, CompileExceptionError {
            TaskBuilder builder = Task.newBuilder(this)
                        .setName(params.name())
                        .addInput(input);

            String content = new String(input.getContent());
            String[] lst = content.split("\n");
            String baseName = FilenameUtils.removeExtension(input.getPath());
            int i = 0;
            List<Task> numberTasks = new ArrayList<Task>();
            for (@SuppressWarnings("unused") String s : lst) {
                String numberName = String.format("%s_%d.number", baseName, i);
                IResource numberInput = input.getResource(numberName).output();
                builder.addOutput(numberInput);
                Task numberTask = project.createTask(numberInput);
                numberTasks.add(numberTask);
                ++i;
            }
            Task t = builder.build();
            for (Task task : numberTasks) {
                task.setProductOf(t);
            }
            return t;
        }

        @Override
        public void build(Task task)
                throws CompileExceptionError, IOException {
            IResource input = task.input(0);
            String content = new String(input.getContent());
            String[] lst = content.split("\n");
            int i = 0;
            for (String s : lst) {
                task.output(i++).setContent(s.getBytes());
            }
        }
    }

    @BuilderParams(name = "NumberBuilder", inExts = ".number", outExt = ".numberc")
    public static class NumberBuilder extends Builder {
        @Override
        public Task create(IResource input) throws IOException, CompileExceptionError {
            return defaultTask(input);
        }

        @Override
        public void build(Task task) throws CompileExceptionError, IOException {
            IResource input = task.input(0);
            int number = Integer.parseInt(new String(input.getContent()));
            task.output(0).setContent(Integer.toString(number * 10).getBytes());
        }
    }

    @BuilderParams(name = "FailOnEmptyAlwaysOutput", inExts = ".foeao", outExt = ".foeaoc")
    public static class FailOnEmptyAlwaysOutputBuilder extends Builder {
        @Override
        public Task create(IResource input) throws IOException, CompileExceptionError {
            return defaultTask(input);
        }

        @Override
        public void build(Task task) throws CompileExceptionError, IOException {
            task.output(0).setContent(new byte[0]);
            if (task.input(0).getContent().length == 0) {
                throw new CompileExceptionError(task.input(0), 0, "Failed to build");
            }
        }
    }

    private MockFileSystem fileSystem;
    private Project project;

    @Before
    public void setUp() throws Exception {
        fileSystem = new MockFileSystem();
        project = new Project(fileSystem);
        project.scan(new ClassLoaderScanner(), "com.dynamo.bob.test");
    }

    List<TaskResult> build() throws IOException, CompileExceptionError, MultipleCompileException {
        return project.build(Progress.discarding(), "build");
    }

    @After
    public void tearDown() throws Exception {
        this.project.dispose();
    }

    @Test
    public void testFilePackageScan() throws Exception {
        Set<String> classes = new ClassLoaderScanner().scan("com.dynamo.bob.test");
        assertThat(classes, hasItem("com.dynamo.bob.test.JBobTest"));
    }

    @Test
    public void testJarPackageScanSkipsMissingJars() throws Exception {
        Path validJarPath = createJarWithClass("bob-valid-classpath", "com/example/plugin/Valid.class");
        Path missingJarPath = Files.createTempFile("bob-missing-classpath", ".jar");
        Files.delete(missingJarPath);
        ClassLoader classLoader = new ClassLoader(this.getClass().getClassLoader()) {
            @Override
            public java.util.Enumeration<URL> getResources(String name) throws IOException {
                return Collections.enumeration(Arrays.asList(
                        URI.create("jar:" + validJarPath.toUri() + "!/" + name).toURL(),
                        URI.create("jar:" + missingJarPath.toUri() + "!/" + name).toURL()));
            }
        };

        try {
            Set<String> classes = ClassLoaderScanner.scanClassLoader(classLoader, "com.example.plugin");
            assertThat(classes, hasItem("com.example.plugin.Valid"));
        } finally {
            Files.deleteIfExists(validJarPath);
            Files.deleteIfExists(missingJarPath);
        }
    }

    private static Path createJarWithClass(String prefix, String classPath) throws IOException {
        Path jarPath = Files.createTempFile(prefix, ".jar");
        try (ZipOutputStream zip = new ZipOutputStream(Files.newOutputStream(jarPath))) {
            zip.putNextEntry(new ZipEntry(classPath.substring(0, classPath.lastIndexOf('/') + 1)));
            zip.closeEntry();
            zip.putNextEntry(new ZipEntry(classPath));
            zip.write(0);
            zip.closeEntry();
        }
        return jarPath;
    }

    @Test
    public void testCopy() throws Exception {
        fileSystem.addFile("test.in", "test data".getBytes());
        project.setInputs(List.of("test.in"));
        List<TaskResult> result = build();
        assertThat(result.size(), is(1));
        IResource testOut = fileSystem.get(ResourceUtil.minifyPath("test.out")).output();
        assertNotNull(testOut);
        assertThat(new String(testOut.getContent()), is("test data"));
    }

    private Task buildFlaggedOutputs(TaskResult.Result expectedResult) throws Exception {
        List<TaskResult> results = build();
        assertThat(results.size(), is(1));
        TaskResult result = results.get(0);
        assertThat(result.toString(), result.getResult(), is(expectedResult));
        Task task = result.getTask();
        List<Set<Task.OutputFlags>> expectedFlags = List.of(
                Set.of(Task.OutputFlags.UNCOMPRESSED),
                Set.of(Task.OutputFlags.ENCRYPTED),
                Set.of(Task.OutputFlags.UNCOMPRESSED, Task.OutputFlags.ENCRYPTED),
                Set.of());
        assertThat(task.getOutputs().size(), is(expectedFlags.size()));
        for (int i = 0; i < expectedFlags.size(); ++i) {
            IResource output = task.output(i);
            assertThat(task.getOutputFlags(output), is(expectedFlags.get(i)));
            assertThat(project.getOutputFlags(output.getAbsPath()), is(expectedFlags.get(i)));
            assertThat(new String(output.getContent(), StandardCharsets.UTF_8), is("test data"));
        }
        return task;
    }

    // Verifies that rebuilding unchanged outputs preserves each output's archive flags when compilation is skipped.
    @Test
    public void testOutputFlagsForSkippedTasks() throws Exception {
        fileSystem.addFile("test.outputflags", "test data".getBytes(StandardCharsets.UTF_8));
        project.setInputs(List.of("test.outputflags"));
        buildFlaggedOutputs(TaskResult.Result.SUCCESS);

        project.setOption("fail-output-build", "true");
        buildFlaggedOutputs(TaskResult.Result.SKIPPED);
    }

    // Verifies that restoring cached outputs preserves archive flags without invoking the builder.
    @Test
    public void testOutputFlagsForCachedTasks() throws Exception {
        Path cacheDirectory = Files.createTempDirectory("bob-output-flags-cache");
        try {
            project.setOption("resource-cache-local", cacheDirectory.toString());
            fileSystem.addFile("test.outputflags", "test data".getBytes(StandardCharsets.UTF_8));
            project.setInputs(List.of("test.outputflags"));
            Task task = buildFlaggedOutputs(TaskResult.Result.SUCCESS);
            for (IResource output : task.getOutputs()) {
                output.remove();
            }

            project.setOption("fail-output-build", "true");
            buildFlaggedOutputs(TaskResult.Result.SUCCESS);
        } finally {
            FileUtils.deleteDirectory(cacheDirectory.toFile());
        }
    }

    private void addStatefulInput() {
        fileSystem.addFile("test.stateful", "test data".getBytes(StandardCharsets.UTF_8));
        project.setInputs(List.of("test.stateful"));
    }

    private Task buildStateful(TaskResult.Result expectedResult, int expectedBuildCount) throws Exception {
        List<TaskResult> results = build();
        assertThat(results.size(), is(1));
        TaskResult result = results.get(0);
        assertThat(result.toString(), result.getResult(), is(expectedResult));
        StatefulBuilder builder = (StatefulBuilder) result.getTask().getBuilder();
        assertThat(builder.buildCount, is(expectedBuildCount));
        assertThat("Completed tasks must release builder state exactly once", builder.clearCount, is(1));
        assertNull(builder.state);
        if (result.isOk()) {
            assertThat(new String(result.getTask().output(0).getContent(), StandardCharsets.UTF_8), is("test data"));
        }
        return result.getTask();
    }

    // Finished and unchanged tasks must release the state allocated during create, including skipped builds.
    @Test
    public void testClearBuilderStateAfterBuildAndSkip() throws Exception {
        addStatefulInput();
        buildStateful(TaskResult.Result.SUCCESS, 1);
        buildStateful(TaskResult.Result.SKIPPED, 0);
    }

    // Restoring cached output must release builder state even though build is never called.
    @Test
    public void testClearBuilderStateAfterCacheHit() throws Exception {
        Path cacheDirectory = Files.createTempDirectory("bob-builder-state-cache");
        try {
            project.setOption("resource-cache-local", cacheDirectory.toString());
            addStatefulInput();
            Task task = buildStateful(TaskResult.Result.SUCCESS, 1);
            task.output(0).remove();
            project.setOption("stateful-builder-outcome", "compile-error");
            buildStateful(TaskResult.Result.SUCCESS, 0);
        } finally {
            FileUtils.deleteDirectory(cacheDirectory.toFile());
        }
    }

    // Compile errors, runtime errors and missing outputs must release state when the task cannot be retried.
    @Test
    public void testClearBuilderStateAfterFailure() throws Exception {
        addStatefulInput();
        for (String outcome : List.of("compile-error", "runtime-error", "missing-output")) {
            project.setOption("stateful-builder-outcome", outcome);
            buildStateful(TaskResult.Result.FAILED, 1);
        }
    }

    // An out-of-memory retry must retain create-time state and clean it only after the final attempt.
    @Test
    public void testRetainBuilderStateForRetry() throws Exception {
        addStatefulInput();
        project.setOption("stateful-builder-outcome", "retry");
        buildStateful(TaskResult.Result.SUCCESS, 2);
    }

    @Test(expected = CompileExceptionError.class)
    public void testTaskOutputMultipleInput() throws Exception {
        fileSystem.addFile("test.in", "test data".getBytes());
        fileSystem.addFile("test.in2", "test data 2".getBytes());
        project.setInputs(Arrays.asList("test.in", "test.in2"));
        build();
    }

    @Test
    public void testAbsPath() throws Exception {
        fileSystem.addFile("/root/test.in", "test data".getBytes());
        project.setInputs(List.of("/root/test.in"));
        List<TaskResult> result = build();
        assertThat(result.size(), is(1));
        IResource testOut = fileSystem.get(ResourceUtil.minifyPath("/root/test.out")).output();
        assertThat(testOut.exists(), is(true));
        assertThat(new String(testOut.getContent()), is("test data"));
    }

    @Test
    public void testExtractRejectsZipSlipEntries() throws Exception {
        Path zipPath = Files.createTempFile("bob-extract-test", ".zip");
        Path targetDir = Files.createTempDirectory("bob-extract-test");
        Path outsideFile = targetDir.resolveSibling("escaped.txt");
        try {
            try (ZipOutputStream zip = new ZipOutputStream(Files.newOutputStream(zipPath))) {
                zip.putNextEntry(new ZipEntry("../escaped.txt"));
                zip.write("escaped".getBytes(StandardCharsets.UTF_8));
                zip.closeEntry();
            }

            try {
                Bob.extractToFolder(zipPath.toUri().toURL(), targetDir.toFile());
                fail("Expected IOException");
            } catch (IOException exception) {
                assertTrue(exception.getMessage(), exception.getMessage().contains("resolves outside"));
            }
            assertFalse(Files.exists(outsideFile));
        } finally {
            Files.deleteIfExists(zipPath);
            Files.deleteIfExists(outsideFile);
            FileUtils.deleteDirectory(targetDir.toFile());
        }
    }

    @Test
    public void testAtomicExtractDirectoryExtractsCompleteDirectory() throws Exception {
        Path zipPath = Files.createTempFile("bob-atomic-extract-test", ".zip");
        Path targetDir = Files.createTempDirectory("bob-atomic-extract-test");
        try {
            try (ZipOutputStream zip = new ZipOutputStream(Files.newOutputStream(zipPath))) {
                zip.putNextEntry(new ZipEntry("luajit/jit/bcsave.lua"));
                zip.write("jit module".getBytes(StandardCharsets.UTF_8));
                zip.closeEntry();
            }

            Bob.atomicExtractDirectory(zipPath.toUri().toURL(), targetDir.toFile(), "luajit");

            assertTrue(Files.isRegularFile(targetDir.resolve("luajit/jit/bcsave.lua")));
            File[] tmpFolders = targetDir.toFile().listFiles((dir, name) -> name.startsWith(".luajit_"));
            assertTrue(tmpFolders == null || tmpFolders.length == 0);
        } finally {
            Files.deleteIfExists(zipPath);
            FileUtils.deleteDirectory(targetDir.toFile());
        }
    }

    @Test
    public void testAtomicExtractDirectoryCleansTempFolderOnFailure() throws Exception {
        Path zipPath = Files.createTempFile("bob-atomic-extract-test", ".zip");
        Path targetDir = Files.createTempDirectory("bob-atomic-extract-test");
        try {
            try (ZipOutputStream zip = new ZipOutputStream(Files.newOutputStream(zipPath))) {
                zip.putNextEntry(new ZipEntry("other/file.txt"));
                zip.write("data".getBytes(StandardCharsets.UTF_8));
                zip.closeEntry();
            }

            try {
                Bob.atomicExtractDirectory(zipPath.toUri().toURL(), targetDir.toFile(), "luajit");
                fail("Expected IOException");
            } catch (IOException exception) {
                assertTrue(exception.getMessage(), exception.getMessage().contains("did not contain directory"));
            }

            assertFalse(Files.exists(targetDir.resolve("luajit")));
            File[] tmpFolders = targetDir.toFile().listFiles((dir, name) -> name.startsWith(".luajit_"));
            assertTrue(tmpFolders == null || tmpFolders.length == 0);
        } finally {
            Files.deleteIfExists(zipPath);
            FileUtils.deleteDirectory(targetDir.toFile());
        }
    }

    @Test
    public void testChangeInput() throws Exception {
        fileSystem.addFile("test.in", "test data".getBytes());
        project.setInputs(List.of("test.in"));
        List<TaskResult> result;

        // build
        result = build();
        assertThat(result.size(), is(1));
        assertThat(result.get(0).getResult(), is(TaskResult.Result.SUCCESS));

        // rebuild with same input
        result = build();
        assertThat(result.size(), is(1));
        assertThat(result.get(0).getResult(), is(TaskResult.Result.SKIPPED));

        // rebuild with new input
        MockResource testIn = (MockResource) fileSystem.get("test.in");
        testIn.setContent("test data prim".getBytes());
        result = build();
        assertThat(result.size(), is(1));
        assertThat(result.get(0).getResult(), is(TaskResult.Result.SUCCESS));
    }

    @Test
    public void testRemoveOutput() throws Exception {
        fileSystem.addFile("test.in", "test data".getBytes());
        project.setInputs(List.of("test.in"));
        List<TaskResult> result;

        // build
        result = build();
        assertThat(result.size(), is(1));

        // remove output
        fileSystem.get(ResourceUtil.minifyPath("test.out")).output().remove();

        // rebuild
        result = build();
        assertThat(result.size(), is(1));
    }

    @Test
    public void testRemoveGeneratedOutput() throws Exception {
        fileSystem.addFile("test.dynamic", "1\n2\n".getBytes());
        project.setInputs(List.of("test.dynamic"));

        // build
        List<TaskResult> result = build();
        assertThat(result.size(), is(3));

        // remove generated output, ie input to another task
        fileSystem.get(ResourceUtil.minifyPath("test_0.numberc")).output().remove();

        // rebuild
        result = build();
        int skipped = 0;
        int success = 0;
        for (TaskResult r : result) {
            if (r.getResult() == TaskResult.Result.SKIPPED) skipped++;
            if (r.getResult() == TaskResult.Result.SUCCESS) success++;
        }
        assertThat(result.size(), is(3));
        assertThat(skipped, is(2));
        assertThat(success, is(1));
    }

    @Test
    public void testCompileError() throws Exception {
        fileSystem.addFile("test.in_err", "test data_err".getBytes());
        project.setInputs(List.of("test.in_err"));
        List<TaskResult> result;

        // build
        result = build();
        assertThat(result.size(), is(1));
        assertFalse(result.get(0).isOk());

        // build again
        result = build();
        assertThat(result.size(), is(1));
        assertFalse(result.get(0).isOk());
    }

    @Test(expected = CompileExceptionError.class)
    public void testCreateError() throws Exception {
        fileSystem.addFile("test.in_ce", "test".getBytes());
        project.setInputs(List.of("test.in_ce"));
        // build
        build();
    }

    @Test
    public void testConstructorCompileError() throws Exception {
        fileSystem.addFile("test.in_constructor_error", "test".getBytes());
        try {
            project.createTask(project.getResource("test.in_constructor_error"), ConstructorExceptionBuilder.class);
            fail("Expected the builder constructor to fail");
        } catch (CompileExceptionError e) {
            assertSame(ConstructorExceptionBuilder.ERROR, e);
        }
    }

    @Test
    public void testMissingOutput() throws Exception {
        fileSystem.addFile("test.nooutput", "test data".getBytes());
        project.setInputs(List.of("test.nooutput"));
        List<TaskResult> result = build();
        assertThat(result.size(), is(1));
        assertFalse(result.get(0).isOk());
    }

    String getResourceString(String name) throws IOException {
        return new String(fileSystem.get(name).output().getContent());
    }

    @SuppressWarnings("rawtypes")
    @Test
    public void testDynamic() throws Exception {
        fileSystem.addFile("test.dynamic", "1\n2\n".getBytes());
        project.setInputs(List.of("test.dynamic"));
        List<TaskResult> result = build();
        assertThat(result.size(), is(3));
        assertThat(getResourceString(ResourceUtil.minifyPath("test_0.numberc")), is("10"));
        assertThat(getResourceString(ResourceUtil.minifyPath("test_1.numberc")), is("20"));
        assertThat(result.get(1).getTask().getProductOf(), is(result.get(0).getTask()));
        assertThat(result.get(2).getTask().getProductOf(), is(result.get(0).getTask()));
    }


    @Test
    public void testChangeOptions() throws Exception {
        fileSystem.addFile("test.c", "f();".getBytes());
        project.setInputs(List.of("test.c"));
        List<TaskResult> result;

        // build
        result = build();
        assertThat(result.size(), is(1));
        assertThat(result.get(0).getResult(), is(TaskResult.Result.SUCCESS));

        // rebuild with new option
        project.setOption("COPTIM", "-O2");
        result = build();
        assertThat(result.size(), is(1));
        assertThat(result.get(0).getResult(), is(TaskResult.Result.SUCCESS));

        // rebuild with same option
        result = build();
        assertThat(result.size(), is(1));
        assertThat(result.get(0).getResult(), is(TaskResult.Result.SKIPPED));
    }

    @Test
    public void testCompileErrorOutputCreated() throws Exception {
        fileSystem.addFile("test.foeao", "test".getBytes());
        project.setInputs(List.of("test.foeao"));
        List<TaskResult> result;

        // build
        result = build();
        assertThat(result.size(), is(1));
        assertTrue(result.get(0).isOk());

        fileSystem.addFile("test.foeao", "".getBytes());

        // fail build
        result = build();
        assertThat(result.size(), is(1));
        assertFalse(result.get(0).isOk());

        fileSystem.addFile("test.foeao", "test".getBytes());

        // remedy build
        result = build();
        assertThat(result.size(), is(1));
        assertTrue(result.get(0).isOk());
    }
}
