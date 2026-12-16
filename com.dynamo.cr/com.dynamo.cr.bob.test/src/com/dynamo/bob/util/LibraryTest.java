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

import org.junit.Test;

import java.io.IOException;
import java.net.URI;
import java.net.http.HttpClient;
import java.net.http.HttpHeaders;
import java.net.http.HttpResponse;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.CompletableFuture;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class LibraryTest {

    // Even a 404 proves the host is reachable while other archives are still downloading.
    @Test
    public void testGetHeadersProtectDownloadsWhenProbeFails() {
        var downloads = new Library.HostDownloads();
        var download = new CompletableFuture<Library.Result>();
        downloads.tasks.add(download);
        var probe = CompletableFuture.failedFuture(new IOException("HEAD failed"));

        record Response(int statusCode, HttpHeaders headers, HttpClient.Version version) implements HttpResponse.ResponseInfo {}
        var response = new Response(404, HttpHeaders.of(Map.of(), (name, value) -> true), HttpClient.Version.HTTP_1_1);
        var body = HttpResponse.BodySubscribers.discarding();
        var handler = downloads.trackResponse(_ -> body);
        assertSame(body, handler.apply(response));
        downloads.awaitResponse(URI.create("http://localhost"), probe, 0);

        assertFalse(body.getBody().toCompletableFuture().isDone());
        assertFalse(download.isDone());
    }

    // A host that sends no headers must still have its stalled requests cancelled at the deadline.
    @Test
    public void testUnresponsiveHostCancelsPendingRequests() {
        var downloads = new Library.HostDownloads();
        var download = new CompletableFuture<Library.Result>();
        downloads.tasks.add(download);
        var probe = new CompletableFuture<Void>();

        downloads.awaitResponse(URI.create("http://localhost"), probe, 0);

        assertTrue(download.isCancelled());
        assertTrue(probe.isCancelled());
    }

    @Test
    public void testReadArchiveParsesIncludeDirs() throws Exception {
        assertIncludeDirs("", Set.of());
        assertIncludeDirs("foo bar baz", Set.of("foo", "bar", "baz"));
        assertIncludeDirs("foo,bar,baz", Set.of("foo", "bar", "baz"));
        assertIncludeDirs("  foo  bar  baz  ", Set.of("foo", "bar", "baz"));
        assertIncludeDirs("  ,, foo , bar ,,, baz  ", Set.of("foo", "bar", "baz"));
        assertIncludeDirs("\tfoo\t\tbar\tbaz", Set.of("foo", "bar", "baz"));
        assertIncludeDirs("im\\ possible", Set.of("im\\", "possible"));
    }

    @Test
    public void testReadArchiveReportsMissingGameProject() throws Exception {
        var archive = Files.createTempFile("library-test", ".zip");
        try (var output = Files.newOutputStream(archive);
             var zip = new ZipOutputStream(output)) {
            zip.putNextEntry(new ZipEntry("README.md"));
            zip.write("not a library".getBytes(StandardCharsets.UTF_8));
            zip.closeEntry();
        }
        try {
            Library.readArchive(archive);
            fail("Expected IOException");
        } catch (IOException exception) {
            assertTrue(exception.getMessage(), exception.getMessage().contains("invalid archive"));
        } finally {
            Files.deleteIfExists(archive);
        }
    }

    private static void assertIncludeDirs(String includeDirs, Set<String> expected) throws Exception {
        var archive = Files.createTempFile("library-test", ".zip");
        try (var output = Files.newOutputStream(archive);
             var zip = new ZipOutputStream(output)) {
            zip.putNextEntry(new ZipEntry("game.project"));
            zip.write(("[library]\ninclude_dirs=" + includeDirs + "\n").getBytes(StandardCharsets.UTF_8));
            zip.closeEntry();
        }
        try {
            assertEquals(expected, Library.readArchive(archive).includeDirs());
        } finally {
            Files.deleteIfExists(archive);
        }
    }

}
