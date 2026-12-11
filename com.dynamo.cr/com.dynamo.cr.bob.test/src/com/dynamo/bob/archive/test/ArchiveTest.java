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

package com.dynamo.bob.archive.test;

import com.dynamo.bob.Bob;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Project;
import com.dynamo.bob.archive.ArchiveBuilder;
import com.dynamo.bob.archive.ArchiveEntry;
import com.dynamo.bob.archive.ArchiveReader;
import com.dynamo.bob.archive.ManifestBuilder;
import com.dynamo.bob.fs.DefaultFileSystem;
import com.dynamo.bob.pipeline.graph.ResourceGraph;
import com.dynamo.bob.pipeline.graph.ResourceNode;
import com.dynamo.liveupdate.proto.Manifest.HashAlgorithm;
import com.sun.jna.Library;
import com.sun.jna.Native;
import org.apache.commons.io.FileUtils;
import org.apache.commons.io.FilenameUtils;
import org.junit.After;
import org.junit.Before;
import org.junit.Test;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.HashSet;
import java.util.List;
import java.util.Random;
import java.util.Set;
import java.util.concurrent.Callable;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicInteger;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertSame;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class ArchiveTest {

    private String contentRoot;
    private File outputDarc;
    private File outputIndex;
    private File outputData;

    private ManifestBuilder manifestBuilder;

    private ResourceGraph resourceGraph;

    private Project project;

    private String createDummyFile(String dir, String filepath, byte[] data) throws IOException {
        File tmp = new File(Paths.get(FilenameUtils.concat(dir, filepath)).toString());
        tmp.getParentFile().mkdirs();

        FileOutputStream fos = new FileOutputStream(tmp);
        fos.write(data);
        fos.close();

        return tmp.getAbsolutePath();
    }

    private int bitwiseCompare(byte b1, byte b2)
    {
        // Need to compare bit by bit since the byte value is unsigned, but Java has
        // no unsigned types. We use masking to filter out sign extension when shifting
        // (https://en.wikipedia.org/wiki/Sign_extension).
        int ones = 0xFF;
        for(int i=7; i>=0; i--)
        {
            int mask = ones >> i;
            byte b1Shift = (byte) ((b1 >> i) & mask);
            byte b2Shift = (byte) ((b2 >> i) & mask);
            if(b1Shift > b2Shift)
                return 1;
            else if(b1Shift < b2Shift)
                return -1;
        }

        return 0;
    }

    private ResourceNode addEntry(String filename, String content, ArchiveBuilder archiveBuilder, ResourceNode parent) throws IOException {
        String filepath = createDummyFile(contentRoot, filename, filename.getBytes());
        archiveBuilder.add(filepath, true, false);
        return resourceGraph.add(filename, parent);
    }
    private ResourceNode addExcludedEntry(String filename, String content, ArchiveBuilder archiveBuilder, ResourceNode parent) throws IOException {
        ResourceNode current = addEntry(filename, content, archiveBuilder, parent);
        current.setType(ResourceNode.Type.ExcludedCollectionProxy);
        return current;
    }

    @Before
    public void setUp() throws Exception {
        project = new Project(new DefaultFileSystem());
        resourceGraph = new ResourceGraph(project);

        contentRoot = Files.createTempDirectory(null).toFile().getAbsolutePath();
        outputDarc = Files.createTempFile("tmp.darc", "").toFile();

        outputIndex = Files.createTempFile("tmp.defold", "arci").toFile();
        outputData = Files.createTempFile("tmp.defold", "arcd").toFile();

        manifestBuilder = new ManifestBuilder();
        manifestBuilder.setResourceHashAlgorithm(HashAlgorithm.HASH_SHA1);
    }

    @After
    public void tearDown() throws IOException {
        if (project != null) {
            project.dispose();
        }
        FileUtils.deleteDirectory(new File(contentRoot));
        FileUtils.deleteQuietly(outputDarc);

        FileUtils.deleteQuietly(outputIndex);
        FileUtils.deleteQuietly(outputData);
    }

    @Test
    public void testBuilderAndReader() throws IOException, CompileExceptionError
    {
        // Create
        ArchiveBuilder ab = new ArchiveBuilder(contentRoot, manifestBuilder, 4, project);
        ab.add(createDummyFile(contentRoot, "a.txt", "abc123".getBytes()));
        ab.add(createDummyFile(contentRoot, "b.txt", "apaBEPAc e p a".getBytes()));
        ab.add(createDummyFile(contentRoot, "c.txt", "åäöåäöasd".getBytes()));

        // Write
        RandomAccessFile outFileIndex = new RandomAccessFile(outputIndex, "rw");
        RandomAccessFile outFileData = new RandomAccessFile(outputData, "rw");
        outFileIndex.setLength(0);
        outFileData.setLength(0);
        ab.write(outFileIndex, outFileData, new HashSet<String>());
        outFileIndex.close();
        outFileData.close();

        // A normal tiny archive now emits v6 and uses the packed entry layout even when
        // offsets fit in 32 bits.
        try (RandomAccessFile index = new RandomAccessFile(outputIndex, "r")) {
            assertEquals(ArchiveBuilder.VERSION_6, index.readInt());
            index.readInt(); // Pad
            assertEquals(0L, index.readLong());
        }

        // Read
        ArchiveReader ar = new ArchiveReader(outputIndex.getAbsolutePath(), outputData.getAbsolutePath(), null);
        ar.read();
        ar.close();
    }

    // Restoring bytes after add() must refresh the uncompressed size in the archive, manifest, and Live Update header.
    @Test
    public void testArchiveSizesMatchValidatedContent() throws Exception {
        byte[] content = new byte[1024];
        manifestBuilder.setProjectIdentifier("archive-size-test");
        manifestBuilder.setResourceGraph(resourceGraph);
        ArchiveBuilder archive = new ArchiveBuilder(contentRoot, manifestBuilder, 4, project,
                (path, bytes) -> assertArrayEquals(content, bytes));
        for (boolean compressed : List.of(false, true)) {
            String path = createDummyFile(contentRoot, compressed ? "compressed" : "plain", new byte[0]);
            archive.add(path, compressed, false);
            Files.write(Paths.get(path), content);
        }
        try (var index = new RandomAccessFile(outputIndex, "rw");
             var data = new RandomAccessFile(outputData, "rw")) {
            archive.write(index, data, Set.of());
        }
        for (ArchiveEntry entry : archive.getIncludedEntries()) {
            assertEquals(content.length, entry.getSize());
            assertEquals(content.length, ByteBuffer.wrap(entry.getHeader()).getInt());
            assertEquals(entry.getRelativeFilename().equals("/compressed"), entry.isCompressed());
        }
        var manifest = manifestBuilder.buildManifestData();
        assertEquals(2, manifest.getResourcesCount());
        for (var resource : manifest.getResourcesList()) {
            assertEquals(content.length, resource.getSize());
        }
        ArchiveReader reader = new ArchiveReader(outputIndex.getAbsolutePath(), outputData.getAbsolutePath(), null);
        try {
            reader.read();
            assertEquals(2, reader.getEntries().size());
            for (ArchiveEntry entry : reader.getEntries()) {
                assertEquals(content.length, entry.getSize());
            }
        } finally {
            reader.close();
        }
    }

    // Outputs deleted or replaced by directories after add() must retain the validator's diagnostic at worker read time.
    @Test
    public void testArchiveReadFailureValidatesMissingOutput() throws Exception {
        for (boolean directory : List.of(false, true)) {
            CompileExceptionError rejected = new CompileExceptionError("Compiled output is missing");
            ArchiveBuilder archive = new ArchiveBuilder(contentRoot, manifestBuilder, 4, project, (path, content) -> {
                assertEquals("/data", path);
                assertNull(content);
                throw rejected;
            });
            String path = createDummyFile(contentRoot, "data", new byte[]{1});
            archive.add(path);
            Files.delete(Paths.get(path));
            if (directory) {
                Files.createDirectory(Paths.get(path));
            }
            try (var index = new RandomAccessFile(outputIndex, "rw");
                 var data = new RandomAccessFile(outputData, "rw")) {
                archive.write(index, data, Set.of());
                fail("Expected missing compiled output to fail validation");
            } catch (CompileExceptionError e) {
                assertSame(rejected, e);
            }
        }
    }

    // Canceling after the first payload stops queued archive reads and reports cancellation to the caller.
    @Test
    public void testCancelBeforeNextArchiveRead() throws Exception {
        AtomicBoolean canceled = new AtomicBoolean();
        AtomicInteger reads = new AtomicInteger();
        try (Project cancelable = new Project(new DefaultFileSystem()) {
            @Override
            public boolean isBuildCanceled() {
                return canceled.get();
            }
        }) {
            cancelable.setOption("max-cpu-threads", "1");
            ArchiveBuilder archive = new ArchiveBuilder(contentRoot, manifestBuilder, 4, cancelable) {
                @Override
                public byte[] loadResourceData(String path) throws IOException {
                    reads.incrementAndGet();
                    return super.loadResourceData(path);
                }
            };
            archive.setPreparedResourceConsumer((entry, payload) -> canceled.set(true));
            archive.add(createDummyFile(contentRoot, "a", new byte[]{1}));
            archive.add(createDummyFile(contentRoot, "b", new byte[]{2}));
            try (var index = new RandomAccessFile(outputIndex, "rw");
                 var data = new RandomAccessFile(outputData, "rw")) {
                archive.write(index, data, Set.of());
                fail("Expected archive cancellation");
            } catch (CompileExceptionError e) {
                assertEquals("Canceled", e.getMessage());
            }
            assertEquals(1, reads.get());
        }
    }

    // A validation error interrupts an earlier busy worker and prevents the next queued read.
    @Test(timeout = 10000)
    public void testArchiveValidationStopsPendingReads() throws Exception {
        project.setOption("max-cpu-threads", "2");
        CountDownLatch firstStarted = new CountDownLatch(1);
        CountDownLatch finishFirst = new CountDownLatch(1);
        AtomicInteger validations = new AtomicInteger();
        CompileExceptionError rejected = new CompileExceptionError("Changed compiled resource");
        ArchiveBuilder archive = new ArchiveBuilder(contentRoot, manifestBuilder, 4, project, (path, content) -> {
            validations.incrementAndGet();
            try {
                if (path.equals("/c")) {
                    firstStarted.countDown();
                    finishFirst.await();
                } else {
                    firstStarted.await();
                    throw rejected;
                }
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                throw new CompileExceptionError("Interrupted", e);
            }
        });
        // Archive entries are submitted in descending path order.
        for (String name : List.of("c", "b", "a")) {
            archive.add(createDummyFile(contentRoot, name, new byte[]{1}));
        }
        try (var index = new RandomAccessFile(outputIndex, "rw");
             var data = new RandomAccessFile(outputData, "rw")) {
            archive.write(index, data, Set.of());
            fail("Expected archive validation to fail");
        } catch (CompileExceptionError e) {
            assertSame(rejected, e);
        } finally {
            finishFirst.countDown();
        }
        assertEquals(2, validations.get());
    }

    // New builds no longer need v5 archive compatibility. This minimal v5 index
    // verifies ArchiveReader fails fast with the unsupported-version error instead
    // of trying to parse the old entry layout.
    @Test
    public void testReaderRejectsVersion5Archive() throws IOException {
        try (RandomAccessFile index = new RandomAccessFile(outputIndex, "rw");
             RandomAccessFile data = new RandomAccessFile(outputData, "rw")) {
            index.setLength(0);
            index.writeInt(5);
            data.setLength(0);
        }

        ArchiveReader ar = new ArchiveReader(outputIndex.getAbsolutePath(), outputData.getAbsolutePath(), null);
        try {
            ar.read();
            fail("Expected v5 archives to be rejected.");
        } catch (IOException e) {
            assertTrue(e.getMessage().contains("Unsupported archive index version: 5"));
        } finally {
            ar.close();
        }
    }

    // V6 stores archive flags in the high 4 bits of the first entry word and the offset
    // in the low 60 bits. This hand-written v6 index uses the currently unused fourth
    // flag bit and a sparse payload above 4 GiB, proving ArchiveReader decodes both
    // values from the packed word before seeking to the resource data.
    @Test
    public void testReaderHandlesVersion6PackedOffsetAndFlags() throws IOException {
        final long resourceOffset = ArchiveBuilder.MAX_UNSIGNED_INT_OFFSET + 1L;
        final int flags = 1 << 3;
        final int hashLength = 20;
        final int hashOffset = 48;
        final int entryOffset = hashOffset + ArchiveReader.HASH_BUFFER_BYTESIZE;
        byte[] hash = new byte[ArchiveReader.HASH_BUFFER_BYTESIZE];
        for (int i = 0; i < hashLength; ++i) {
            hash[i] = (byte) (i * 11 + 5);
        }
        byte[] payload = new byte[] { 0x41, 0x52, 0x43, 0x36, 0x55, 0x66, 0x77, 0x01 };

        try (RandomAccessFile index = new RandomAccessFile(outputIndex, "rw");
             RandomAccessFile data = new RandomAccessFile(outputData, "rw")) {
            index.setLength(0);
            index.writeInt(ArchiveReader.VERSION_6);
            index.writeInt(0); // Pad
            index.writeLong(0); // UserData
            index.writeInt(1); // EntryCount
            index.writeInt(entryOffset);
            index.writeInt(hashOffset);
            index.writeInt(hashLength);
            index.write(new byte[16]); // Archive index MD5
            index.write(hash);
            index.writeLong(((long) flags << ArchiveBuilder.V6_FLAGS_SHIFT) | resourceOffset);
            index.writeInt(payload.length);
            index.writeInt(ArchiveEntry.FLAG_UNCOMPRESSED);

            data.setLength(0);
            data.seek(resourceOffset);
            data.write(payload);
        }

        ArchiveReader ar = new ArchiveReader(outputIndex.getAbsolutePath(), outputData.getAbsolutePath(), null);
        try {
            ar.read();
            ArchiveEntry entry = ar.getEntries().get(0);
            assertEquals(resourceOffset, entry.getResourceOffset());
            assertEquals(flags, entry.getFlags());
            assertArrayEquals(payload, ar.getEntryContent(entry));
        } finally {
            ar.close();
        }
    }

    // The builder always emits v6. Pre-seeking the data file past 0xffffffff before writing
    // one tiny resource verifies the packed offset and readable payload.
    @Test
    public void testBuilderWritesVersion6ForResourceOffsetAbove4GiB() throws IOException, CompileExceptionError {
        final long resourceOffset = ArchiveBuilder.MAX_UNSIGNED_INT_OFFSET + 1L;
        byte[] payload = new byte[] { (byte) 0xde, (byte) 0xad, (byte) 0xbe, (byte) 0xef, 0x11, 0x22, 0x33, 0x44 };

        ArchiveBuilder ab = new ArchiveBuilder(contentRoot, manifestBuilder, 4, project);
        ab.add(createDummyFile(contentRoot, "large-offset.bin", payload));

        try (RandomAccessFile index = new RandomAccessFile(outputIndex, "rw");
             RandomAccessFile data = new RandomAccessFile(outputData, "rw")) {
            index.setLength(0);
            data.setLength(0);
            data.seek(resourceOffset);
            ab.write(index, data, new HashSet<String>());
        }

        try (RandomAccessFile index = new RandomAccessFile(outputIndex, "r")) {
            assertEquals(ArchiveBuilder.VERSION_6, index.readInt());
            index.readInt(); // Pad
            assertEquals(0L, index.readLong());
        }

        ArchiveReader ar = new ArchiveReader(outputIndex.getAbsolutePath(), outputData.getAbsolutePath(), null);
        try {
            ar.read();
            ArchiveEntry entry = ar.getEntries().get(0);
            assertEquals(resourceOffset, entry.getResourceOffset());
            assertArrayEquals(payload, ar.getEntryContent(entry));
        } finally {
            ar.close();
        }
    }

    @Test
    public void testEntriesOrder() throws IOException, CompileExceptionError {

        // Create
        ArchiveBuilder ab = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);
        ab.add(FilenameUtils.separatorsToSystem(createDummyFile(contentRoot, "main/a.txt", "abc123".getBytes())), true, false);
        ab.add(FilenameUtils.separatorsToSystem(createDummyFile(contentRoot, "main2/a.txt", "apaBEPAc e p a".getBytes())), true, false);
        ab.add(FilenameUtils.separatorsToSystem(createDummyFile(contentRoot, "a.txt", "åäöåäöasd".getBytes())), true, false);

        // Write
        RandomAccessFile outFileIndex = new RandomAccessFile(outputIndex, "rw");
        RandomAccessFile outFileData = new RandomAccessFile(outputData, "rw");
        outFileIndex.setLength(0);
        outFileData.setLength(0);
        ab.write(outFileIndex, outFileData, new HashSet<String>());
        outFileIndex.close();
        outFileData.close();

        // Read
        ArchiveReader ar = new ArchiveReader(outputIndex.getAbsolutePath(), outputData.getAbsolutePath(), null);
        ar.read();
        List<ArchiveEntry> entries = ar.getEntries();

        boolean correctOrder = false;
        for(int i=1; i<entries.size(); i++) {
            ArchiveEntry ePrev = entries.get(i-1);
            ArchiveEntry eCurr = entries.get(i);
            correctOrder = false;
            for (int j = 0; j < eCurr.getHash().length; j++) {
                correctOrder = bitwiseCompare(eCurr.getHash()[j], ePrev.getHash()[j]) == 1;

                if(correctOrder)
                    break;
            }
            assertTrue(correctOrder);
        }

        ar.close();
    }

    @Test
    public void testArchiveIndexAlignment() throws IOException, CompileExceptionError {
        ArchiveBuilder instance = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);
        for (int i = 1; i < 50; ++i) {
            String filename = "dummy" + Integer.toString(i);
            String content  = "dummy" + Integer.toString(i);
            byte[] archiveIndexMD5 = new byte[16];
            instance.add(FilenameUtils.separatorsToSystem(createDummyFile(contentRoot, filename, content.getBytes())));

            RandomAccessFile archiveIndex = new RandomAccessFile(outputIndex, "rw");
            RandomAccessFile archiveData = new RandomAccessFile(outputData, "rw");
            archiveIndex.setLength(0);
            archiveData.setLength(0);
            instance.write(archiveIndex, archiveData, new HashSet<String>());
            archiveIndex.close();
            archiveData.close();

            archiveIndex = new RandomAccessFile(outputIndex, "r");

            archiveIndex.readInt();                     // Version
            archiveIndex.readInt();                     // Padding
            archiveIndex.readLong();                    // UserData
            int entrySize   = archiveIndex.readInt();   // EntrySize
            int entryOffset = archiveIndex.readInt();   // EntryOffset
            int hashOffset  = archiveIndex.readInt();   // HashOffset
            archiveIndex.readInt();                     // HashSize
            archiveIndex.read(archiveIndexMD5);         // Archive index MD5 identifier
            archiveIndex.close();

            assertEquals(48, hashOffset);
            assertEquals(48 + entrySize * ArchiveBuilder.HASH_MAX_LENGTH, entryOffset);
            assertEquals(0, entryOffset % 4);
            assertEquals(0, hashOffset % 4);
        }
    }

    @Test
    public void testLoadResourceData() throws Exception {
        byte[] content = "Hello, world".getBytes();
        String filepath = FilenameUtils.separatorsToSystem(createDummyFile(contentRoot, "resource.tmp", content));
        ArchiveBuilder instance = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);

        byte[] actual = instance.loadResourceData(filepath);

        assertArrayEquals(content, actual);
    }

    @Test
    public void testCompressResourceData() throws Exception {
        byte[] content = "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA".getBytes();
        ArchiveBuilder instance = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);

        byte[] expected = { 31, 65, 1, 0, 75, 80, 65, 65, 65, 65, 65 };
        byte[] actual = instance.compressResourceData(content);

        assertArrayEquals(expected, actual);
    }

    public interface LZ4Decoder extends Library {
        int LZ4DecompressBuffer(byte[] buffer, int size, byte[] decompressed, int capacity, int[] decompressedSize);
    }

    @Test
    public void testCompressResourceDataRoundTrip() throws Exception {
        LZ4Decoder decoder = Native.load(Bob.getSharedLib("dlib_shared").getAbsolutePath(), LZ4Decoder.class);
        ArchiveBuilder instance = new ArchiveBuilder(contentRoot, manifestBuilder, 4, project);
        var executor = Executors.newFixedThreadPool(4);
        try {
            // Archive resources are compressed concurrently, including empty and incompressible data.
            Callable<Void> roundTrip = () -> {
                Random random = new Random(12345);
                for (int size : new int[] { 0, 1, 12, 13, 255, 65536, 1048576 }) {
                    byte[] content = new byte[size];
                    random.nextBytes(content);
                    byte[] original = content.clone();
                    byte[] compressed = instance.compressResourceData(content);
                    byte[] decompressed = new byte[size];
                    int[] decompressedSize = new int[1];
                    assertEquals(0, decoder.LZ4DecompressBuffer(compressed, compressed.length, decompressed, size, decompressedSize));
                    assertEquals(size, decompressedSize[0]);
                    assertArrayEquals(original, content);
                    assertArrayEquals(original, decompressed);
                }
                return null;
            };
            for (var result : executor.invokeAll(List.of(roundTrip, roundTrip, roundTrip, roundTrip))) {
                result.get();
            }
        } finally {
            executor.shutdownNow();
        }
    }

    @Test
    public void testShouldUseCompressedResourceData() throws Exception {
        ArchiveBuilder instance = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);

        byte[] original = { 10, 10, 10, 10, 10 };
        byte[] compressed = { 10, 10, 10, 10 };
        assertTrue(instance.shouldUseCompressedResourceData(original, compressed));     // 0.80

        original = new byte[] { 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10 };
        compressed = new byte[] { 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10 };
        assertTrue(instance.shouldUseCompressedResourceData(original, compressed));     // 0.95

        original= new byte[] { 10, 10, 10, 10, 10, 10, 10, 10 };
        compressed = new byte[] { 10, 10, 10, 10, 10, 10, 10, 10, 10, 10 };
        assertFalse(instance.shouldUseCompressedResourceData(original, compressed));    // 1.25
    }

    @SuppressWarnings("unused")
    @Test
    public void testWriteArchive() throws Exception {
        ManifestBuilder manifestBuilder = new ManifestBuilder();
        manifestBuilder.setResourceHashAlgorithm(HashAlgorithm.HASH_MD5);
        manifestBuilder.setResourceGraph(resourceGraph);

        ArchiveBuilder instance = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);

        ResourceNode root = resourceGraph.getRootNode();
        ResourceNode collection1 = addEntry("main.collectionc", "alpha", instance, root);
        ResourceNode collectionproxy1 = addExcludedEntry("main.collectionproxyc", "beta", instance, collection1);
        ResourceNode gameobject1 = addEntry("main.goc", "delta", instance, collectionproxy1);

        Set<String> excludedResources = resourceGraph.createExcludedResourcesList();

        // Test
        RandomAccessFile outFileIndex = new RandomAccessFile(outputIndex, "rw");
        RandomAccessFile outFileData = new RandomAccessFile(outputData, "rw");
        List<ArchiveEntry> archiveEntries = instance.write(outFileIndex, outFileData, excludedResources);

        assertEquals(2, archiveEntries.size());
        assertEquals("/main.collectionproxyc", archiveEntries.get(0).getRelativeFilename());    // 987bcab01b929eb2c07877b224215c92
        assertEquals("/main.collectionc", archiveEntries.get(1).getRelativeFilename());         // 2c1743a391305fbf367df8e4f069f9f9
    }

    @SuppressWarnings("unused")
    @Test
    public void testWriteArchive_SiblingProxies() throws Exception {
        ManifestBuilder manifestBuilder = new ManifestBuilder();
        manifestBuilder.setResourceHashAlgorithm(HashAlgorithm.HASH_MD5);
        manifestBuilder.setResourceGraph(resourceGraph);

        ArchiveBuilder instance = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);

        ResourceNode root = resourceGraph.getRootNode();
        ResourceNode collection1 = addEntry("main.collectionc", "alpha", instance, root);
        ResourceNode collectionproxy1 = addEntry("level1.collectionproxyc", "beta", instance, collection1);
        ResourceNode collectionproxy2 = addExcludedEntry("level2.collectionproxyc", "delta", instance, collection1);
        ResourceNode gameobject1 = addEntry("level1.goc", "gamma", instance, collectionproxy1);
        ResourceNode gameobject2 = addEntry("level2.goc", "epsilon", instance, collectionproxy2);

        Set<String> excludedResources = resourceGraph.createExcludedResourcesList();

        // Test
        RandomAccessFile outFileIndex = new RandomAccessFile(outputIndex, "rw");
        RandomAccessFile outFileData = new RandomAccessFile(outputData, "rw");
        List<ArchiveEntry> archiveEntries = instance.write(outFileIndex, outFileData, excludedResources);

        assertEquals(4, archiveEntries.size());
        assertEquals("/level1.collectionproxyc", archiveEntries.get(0).getRelativeFilename());  // 617905b1d0e858ca35230357710cf5f2
        assertEquals("/main.collectionc", archiveEntries.get(1).getRelativeFilename());         // b32b3904944e63ed5a269caa47904645
        assertEquals("/level2.collectionproxyc", archiveEntries.get(2).getRelativeFilename());  // bc05302047f95ca60709254556402710
        assertEquals("/level1.goc", archiveEntries.get(3).getRelativeFilename());               // d25298c59a872b5bfd5473de7b36a4a4
    }

    @SuppressWarnings("unused")
    @Test
    public void testWriteArchive_SharedResourceExcludedProxy() throws Exception {
        ManifestBuilder manifestBuilder = new ManifestBuilder();
        manifestBuilder.setResourceHashAlgorithm(HashAlgorithm.HASH_MD5);
        manifestBuilder.setResourceGraph(resourceGraph);

        ArchiveBuilder instance = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);

        ResourceNode root = resourceGraph.getRootNode();
        ResourceNode collection1 = addEntry("main.collectionc", "alpha", instance, root);
        ResourceNode collectionproxy1 = addExcludedEntry("level1.collectionproxyc", "beta", instance, collection1);
        ResourceNode collectionproxy2 = addEntry("level2.collectionproxyc", "delta", instance, collection1);
        ResourceNode gameobject1 = addEntry("shared.goc", "gamma", instance, collectionproxy1);
        ResourceNode gameobject2 = addEntry("shared.goc", "gamma", instance, collectionproxy2);

        Set<String> excludedResources = resourceGraph.createExcludedResourcesList();

        // Test
        RandomAccessFile outFileIndex = new RandomAccessFile(outputIndex, "rw");
        RandomAccessFile outFileData = new RandomAccessFile(outputData, "rw");
        List<ArchiveEntry> archiveEntries = instance.write(outFileIndex, outFileData, excludedResources);

        assertEquals(4, archiveEntries.size());
        assertEquals("/shared.goc", archiveEntries.get(0).getRelativeFilename());
        assertEquals("/level1.collectionproxyc", archiveEntries.get(1).getRelativeFilename());  // 617905b1d0e858ca35230357710cf5f2
        assertEquals("/main.collectionc", archiveEntries.get(2).getRelativeFilename());         // b32b3904944e63ed5a269caa47904645
        assertEquals("/level2.collectionproxyc", archiveEntries.get(3).getRelativeFilename());  // bc05302047f95ca60709254556402710
    }

    @SuppressWarnings("unused")
    @Test
    public void testWriteArchive_DeepProxies() throws Exception {
        ManifestBuilder manifestBuilder = new ManifestBuilder();
        manifestBuilder.setResourceHashAlgorithm(HashAlgorithm.HASH_MD5);
        manifestBuilder.setResourceGraph(resourceGraph);

        ArchiveBuilder instance = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);

        ResourceNode root = resourceGraph.getRootNode();
        ResourceNode collection1 = addEntry("main.collectionc", "alpha", instance, root);
        ResourceNode collectionproxy1 = addEntry("level1.collectionproxyc", "beta", instance, collection1);
        ResourceNode collectionproxy2 = addExcludedEntry("level2.collectionproxyc", "delta", instance, collectionproxy1);
        ResourceNode gameobject1 = addEntry("level1.goc", "gamma", instance, collectionproxy1);
        ResourceNode gameobject2 = addEntry("level2.goc", "epsilon", instance, collectionproxy2);

        Set<String> excludedResources = resourceGraph.createExcludedResourcesList();

        // Test
        RandomAccessFile outFileIndex = new RandomAccessFile(outputIndex, "rw");
        RandomAccessFile outFileData = new RandomAccessFile(outputData, "rw");
        List<ArchiveEntry> archiveEntries = instance.write(outFileIndex, outFileData, excludedResources);

        assertEquals(4, archiveEntries.size());
        assertEquals("/level1.collectionproxyc", archiveEntries.get(0).getRelativeFilename());  // 617905b1d0e858ca35230357710cf5f2
        assertEquals("/main.collectionc", archiveEntries.get(1).getRelativeFilename());         // b32b3904944e63ed5a269caa47904645
        assertEquals("/level2.collectionproxyc", archiveEntries.get(2).getRelativeFilename());  // bc05302047f95ca60709254556402710
        assertEquals("/level1.goc", archiveEntries.get(3).getRelativeFilename());               // d25298c59a872b5bfd5473de7b36a4a4
    }

    @SuppressWarnings("unused")
    @Test
    public void testWriteArchive_ExcludedProxy() throws Exception {
        ManifestBuilder manifestBuilder = new ManifestBuilder();
        manifestBuilder.setResourceHashAlgorithm(HashAlgorithm.HASH_MD5);
        manifestBuilder.setResourceGraph(resourceGraph);

        ArchiveBuilder instance = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);
        ResourceNode root = resourceGraph.getRootNode();
        ResourceNode collection1 = addEntry("main.collectionc", "alpha", instance, root);
        ResourceNode collectionproxy1 = addEntry("level1.collectionproxyc", "beta", instance, collection1);
        ResourceNode collectionproxy2 = addExcludedEntry("level2.collectionproxyc", "delta", instance, collection1);
        ResourceNode gameobject11 = addEntry("level1.goc", "gamma", instance, collectionproxy1); // should be bundled
        ResourceNode gameobject2 = addEntry("level2.goc", "epsilon", instance, collectionproxy2); // should be excluded

        Set<String> excludedResources = resourceGraph.createExcludedResourcesList();

        // Test
        RandomAccessFile outFileIndex = new RandomAccessFile(outputIndex, "rw");
        RandomAccessFile outFileData = new RandomAccessFile(outputData, "rw");
        List<ArchiveEntry> archiveEntries = instance.write(outFileIndex, outFileData, excludedResources);

        assertEquals(4, archiveEntries.size());
        assertEquals("/level1.collectionproxyc", archiveEntries.get(0).getRelativeFilename());  // 617905b1d0e858ca35230357710cf5f2
        assertEquals("/main.collectionc", archiveEntries.get(1).getRelativeFilename());         // b32b3904944e63ed5a269caa47904645
        assertEquals("/level2.collectionproxyc", archiveEntries.get(2).getRelativeFilename());  // bc05302047f95ca60709254556402710
        assertEquals("/level1.goc", archiveEntries.get(3).getRelativeFilename());               // d25298c59a872b5bfd5473de7b36a4a4

    }

    @SuppressWarnings("unused")
    @Test
    public void testWriteArchive_ResourceInBundledAndExcludedProxies() throws Exception {
        ManifestBuilder manifestBuilder = new ManifestBuilder();
        manifestBuilder.setResourceHashAlgorithm(HashAlgorithm.HASH_MD5);
        manifestBuilder.setResourceGraph(resourceGraph);

        ArchiveBuilder instance = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);
        ResourceNode root = resourceGraph.getRootNode();
        ResourceNode collection1 = addEntry("main.collectionc", "alpha", instance, root);
        ResourceNode collectionproxy1 = addEntry("level1.collectionproxyc", "beta", instance, collection1);
        ResourceNode collectionproxy2 = addExcludedEntry("level2.collectionproxyc", "delta", instance, collection1);
        ResourceNode gameobject11 = addEntry("level1.goc", "gamma", instance, collectionproxy1); // should be bundled
        ResourceNode gameobject12 = addEntry("level1.goc", "gamma", instance, collectionproxy2);
        ResourceNode gameobject2 = addEntry("level2.goc", "epsilon", instance, collectionproxy2); // should be excluded
        ResourceNode gameobject3 = addEntry("level3.goc", "eta", instance, collectionproxy2); // should be excluded

        Set<String> excludedResources = resourceGraph.createExcludedResourcesList();

        // Test
        RandomAccessFile outFileIndex = new RandomAccessFile(outputIndex, "rw");
        RandomAccessFile outFileData = new RandomAccessFile(outputData, "rw");
        List<ArchiveEntry> archiveEntries = instance.write(outFileIndex, outFileData, excludedResources);

        assertEquals(4, archiveEntries.size());
        assertEquals("/level1.collectionproxyc", archiveEntries.get(0).getRelativeFilename());  // 617905b1d0e858ca35230357710cf5f2
        assertEquals("/main.collectionc", archiveEntries.get(1).getRelativeFilename());         // b32b3904944e63ed5a269caa47904645
        assertEquals("/level2.collectionproxyc", archiveEntries.get(2).getRelativeFilename());  // bc05302047f95ca60709254556402710
        assertEquals("/level1.goc", archiveEntries.get(3).getRelativeFilename());               // d25298c59a872b5bfd5473de7b36a4a4
    }

    @SuppressWarnings("unused")
    @Test
    public void testWriteArchive_DeepProxiesExcludeGrandparent() throws Exception {
        ManifestBuilder manifestBuilder = new ManifestBuilder();
        manifestBuilder.setResourceHashAlgorithm(HashAlgorithm.HASH_MD5);
        manifestBuilder.setResourceGraph(resourceGraph);

        ArchiveBuilder instance = new ArchiveBuilder(FilenameUtils.separatorsToSystem(contentRoot), manifestBuilder, 4, project);

        ResourceNode root = resourceGraph.getRootNode();
        ResourceNode collection1 = addEntry("main.collectionc", "alpha", instance, root);
        ResourceNode collectionproxy1 = addExcludedEntry("level1.collectionproxyc", "beta", instance, collection1);
        ResourceNode collectionproxy2 = addEntry("level2.collectionproxyc", "delta", instance, collectionproxy1);
        ResourceNode gameobject1 = addEntry("level1.goc", "gamma", instance, collectionproxy1);
        ResourceNode gameobject2 = addEntry("level2.goc", "epsilon", instance, collectionproxy2);

        Set<String> excludedResources = resourceGraph.createExcludedResourcesList();

        // Test
        RandomAccessFile outFileIndex = new RandomAccessFile(outputIndex, "rw");
        RandomAccessFile outFileData = new RandomAccessFile(outputData, "rw");
        List<ArchiveEntry> archiveEntries = instance.write(outFileIndex, outFileData, excludedResources);

        assertEquals(2, archiveEntries.size());
        assertEquals("/level1.collectionproxyc", archiveEntries.get(0).getRelativeFilename());  // 617905b1d0e858ca35230357710cf5f2
        assertEquals("/main.collectionc", archiveEntries.get(1).getRelativeFilename());         // b32b3904944e63ed5a269caa47904645
    }


}
