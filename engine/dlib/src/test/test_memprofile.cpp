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

#include <stdint.h>
#include <string.h> // memset
#include <stdlib.h> // posix_memalign
#include <new>
#if defined(__linux__) || defined(__EMSCRIPTEN__)
#include <malloc.h>
#endif
#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include "../dlib/memprofile.h"
#if defined(DM_PLATFORM_MACOS)
    #include <malloc/malloc.h>
#endif
#include "../dlib/profile/profile.h"
#if defined(DM_MEMORY_SCOPES)
    #include <dlib/buffer.h>
    #include <dlib/hash.h>
    #include <dlib/memory.h>
    #include <dlib/thread.h>
#endif

void* volatile g_dont_optimize = 0;

#if defined(DM_MEMORY_SCOPES)

// Verify exclusive attribution, scope restoration, and ownership across realloc and free.
TEST(dmMemProfile, NestedScopes)
{
    using namespace dmMemProfile;
    const HScope graphics = RegisterScope(0, "Graphics");
    const HScope textures = RegisterScope(graphics, "Textures");
    ScopeStats before[MAX_SCOPES], live[MAX_SCOPES], after[MAX_SCOPES];
    ASSERT_TRUE(AreScopesEnabled());
    uint32_t count = GetScopeStats(before);
    ASSERT_STREQ("Graphics/Textures", GetScopeName(textures));
    ASSERT_STREQ("Textures", GetScopeLabel(textures));
    ASSERT_EQ(graphics, GetScopeParent(textures));
    void* a;
    void* b;
    void* c;
    {
        DM_MEMORY_SCOPE("Graphics");
        a = Alloc(64);
        g_dont_optimize = a;
        {
            DM_MEMORY_SCOPE("Textures");
            b = Alloc(256);
            g_dont_optimize = b;
            a = Realloc(a, 1024);
            g_dont_optimize = a;
        }
        c = Alloc(128);
        g_dont_optimize = c;
    }
    void* d = Alloc(48);
    g_dont_optimize = d;
    GetScopeStats(live);
    uint64_t live_bytes[MAX_SCOPES];
    uint32_t live_count = GetScopeLiveBytes(live_bytes);
    Free(a);
    Free(b);
    Free(c);
    Free(d);
    GetScopeStats(after);

    ASSERT_EQ(count, live_count);
    ASSERT_EQ(2U, live[graphics].m_LiveCount - before[graphics].m_LiveCount);
    ASSERT_EQ(3U, live[graphics].m_TotalCount - before[graphics].m_TotalCount);
    ASSERT_GE(live[graphics].m_LiveBytes - before[graphics].m_LiveBytes, 1152U);
    ASSERT_EQ(1U, live[textures].m_LiveCount - before[textures].m_LiveCount);
    ASSERT_EQ(1U, live[0].m_LiveCount - before[0].m_LiveCount);
    for (uint32_t i = 0; i < count; ++i)
    {
        ASSERT_EQ(live[i].m_LiveBytes, live_bytes[i]);
        ASSERT_EQ(before[i].m_LiveBytes, after[i].m_LiveBytes);
        ASSERT_EQ(before[i].m_LiveCount, after[i].m_LiveCount);
        ASSERT_GE(after[i].m_PeakBytes, live[i].m_LiveBytes);
    }
}

// The C allocator must report each block once and keep its original owner across a resize.
TEST(dmMemProfile, CAllocationOwnership)
{
    using namespace dmMemProfile;
    const HScope owner = RegisterScopePath("Assets/Decode");
    ScopeStats stats[MAX_SCOPES];
    GetScopeStats(stats);
    const ScopeStats before = stats[owner];
    void* pixels;
    void* indices;
    void* aligned;
    {
        DM_MEMORY_SCOPE("Assets/Decode");
        pixels = Alloc(256);
        indices = Calloc(16, 8);
        aligned = AlignedAlloc(64, 512);
    }

    ASSERT_TRUE(pixels && indices && aligned);
    pixels = Realloc(pixels, 1024);
    ASSERT_TRUE(pixels != 0);
    GetScopeStats(stats);
    EXPECT_EQ(before.m_LiveCount + 3, stats[owner].m_LiveCount);
    EXPECT_EQ(before.m_TotalCount + 4, stats[owner].m_TotalCount);
    EXPECT_GE(stats[owner].m_LiveBytes, before.m_LiveBytes + 1024 + 128 + 512);
    Free(indices);
    Free(pixels);
    AlignedFree(aligned);
    GetScopeStats(stats);
    EXPECT_EQ(before.m_LiveCount, stats[owner].m_LiveCount);
    EXPECT_EQ(before.m_LiveBytes, stats[owner].m_LiveBytes);
}

// Nested private heap calls must not count backing storage or suppress the next native allocation.
TEST(dmMemProfile, PrivateHeapBacking)
{
    using namespace dmMemProfile;
    DM_MEMORY_SCOPE("PrivateHeap");
    const HScope owner = MemoryScopeGetCurrent();
    ScopeStats stats[MAX_SCOPES];
    GetScopeStats(stats);
    const ScopeStats before = stats[owner];
    {
        IgnoreAllocations outer;
        void* ptr;
        {
            IgnoreAllocations inner;
            ptr = Alloc(64);
            g_dont_optimize = ptr;
        }
        ptr = Realloc(ptr, 128);
        g_dont_optimize = ptr;
        Free(ptr);
    }

    void* ptr = Alloc(32);
    g_dont_optimize = ptr;
    GetScopeStats(stats);
    Free(ptr);
    EXPECT_EQ(before.m_TotalCount + 1, stats[owner].m_TotalCount);
    EXPECT_EQ(before.m_LiveCount + 1, stats[owner].m_LiveCount);
}

// A C++ array and a Defold aligned block must each be charged once, even without libc interposition.
TEST(dmMemProfile, NativeAllocationOwnership)
{
    using namespace dmMemProfile;
    const HScope owner = RegisterScopePath("Assets/Upload");
    ScopeStats stats[MAX_SCOPES];
    GetScopeStats(stats);
    const ScopeStats before = stats[owner];
    uint8_t* array;
    void* aligned;
    {
        DM_MEMORY_SCOPE("Assets/Upload");
        array = new uint8_t[128];
        g_dont_optimize = array;
        aligned = AlignedAlloc(32, 256);
        ASSERT_TRUE(aligned != 0);
    }

    GetScopeStats(stats);
    EXPECT_EQ(before.m_LiveCount + 2, stats[owner].m_LiveCount);
    EXPECT_EQ(before.m_TotalCount + 2, stats[owner].m_TotalCount);
    EXPECT_GE(stats[owner].m_LiveBytes, before.m_LiveBytes + 384);
    delete[] array;
    AlignedFree(aligned);
    GetScopeStats(stats);
    EXPECT_EQ(before.m_LiveCount, stats[owner].m_LiveCount);
    EXPECT_EQ(before.m_LiveBytes, stats[owner].m_LiveBytes);
}

#if defined(DM_PLATFORM_LINUX) || defined(DM_PLATFORM_MACOS) || defined(__EMSCRIPTEN__)
// Box2D v3 uses aligned_alloc on desktop. Count each allocation once and retain its owner through free.
TEST(dmMemProfile, AlignedAllocationOwnership)
{
    using namespace dmMemProfile;
    const HScope owner = RegisterScope(0, "Box2Dv3");
    ScopeStats stats[MAX_SCOPES];
    GetScopeStats(stats);
    const ScopeStats before = stats[owner];
    void* ptr;
    {
        DM_MEMORY_SCOPE("Box2Dv3");
        ptr = aligned_alloc(32, 1024);
        g_dont_optimize = ptr;
    }
    ASSERT_NE((void*)0, ptr);
    EXPECT_EQ(0U, (uintptr_t)ptr % 32);
    GetScopeStats(stats);
    EXPECT_EQ(before.m_LiveCount + 1, stats[owner].m_LiveCount);
    EXPECT_EQ(before.m_TotalCount + 1, stats[owner].m_TotalCount);
    EXPECT_GE(stats[owner].m_LiveBytes, before.m_LiveBytes + 1024);
    free(ptr);
    GetScopeStats(stats);
    EXPECT_EQ(before.m_LiveCount, stats[owner].m_LiveCount);
    EXPECT_EQ(before.m_LiveBytes, stats[owner].m_LiveBytes);
}
#endif

// Direct callers must get the Buffer scope without an engine startup wrapper.
TEST(dmMemProfile, BufferContextOwnership)
{
    using namespace dmMemProfile;
    const HScope buffer = RegisterScope(0, "Buffer");
    ScopeStats stats[MAX_SCOPES];
    GetScopeStats(stats);
    uint64_t before = stats[buffer].m_LiveBytes;
    dmBuffer::NewContext();
    GetScopeStats(stats);
    EXPECT_GT(stats[buffer].m_LiveBytes, before);
    dmBuffer::DeleteContext();
    GetScopeStats(stats);
    ASSERT_EQ(before, stats[buffer].m_LiveBytes);
}

// Direct and incremental hashes share one table, even when called from different scopes.
TEST(dmMemProfile, ReverseHashOwnership)
{
    using namespace dmMemProfile;
    bool enabled = dmHashIsReverseHashEnabled();
    const HScope caller = RegisterScope(0, "HashCaller");
    const HScope other = RegisterScope(0, "OtherHashCaller");
    const HScope hashes = RegisterScope(RegisterScope(0, "Debug"), "ReverseHash");
    ScopeStats before[MAX_SCOPES], after[MAX_SCOPES];
    uint32_t count = GetScopeStats(before);
    {
        DM_MEMORY_SCOPE("HashCaller");
        dmHashEnableReverseHash(true);
        dmHashString32("memory_test_reverse_32");
        EXPECT_EQ(caller, MemoryScopeGetCurrent());
    }
    {
        DM_MEMORY_SCOPE("OtherHashCaller");
        dmHashString64("memory_test_reverse_64");
        HashState64 state, clone;
        dmHashInit64(&state, true);
        dmHashUpdateBuffer64(&state, "incremental", 11);
        dmHashClone64(&clone, &state, true);
        dmHashFinal64(&state);
        dmHashFinal64(&clone);
        EXPECT_EQ(other, MemoryScopeGetCurrent());
    }
    uint32_t after_count = GetScopeStats(after);
    dmHashEnableReverseHash(enabled);
    ASSERT_EQ(count, after_count);
    ASSERT_GE(after[hashes].m_TotalCount, before[hashes].m_TotalCount + 4);
    ASSERT_EQ(before[caller].m_TotalCount, after[caller].m_TotalCount);
    ASSERT_EQ(before[other].m_TotalCount, after[other].m_TotalCount);
}

static dmMemProfile::HScope NestedTextureScope()
{
    DM_MEMORY_SCOPE("Textures");
    return MemoryScopeGetCurrent();
}

// A static call site must follow its current parent, and dynamic names must survive buffer reuse.
TEST(dmMemProfile, ScopeRegistration)
{
    using namespace dmMemProfile;
    char name[] = "Graphics";
    HScope graphics = RegisterScope(0, name);
    HScope textures;
    {
        DM_MEMORY_SCOPE_DYN(name);
        ASSERT_EQ(graphics, MemoryScopeGetCurrent());
        memcpy(name, "Models", sizeof("Models"));
        textures = NestedTextureScope();
        ASSERT_EQ(graphics, MemoryScopeGetCurrent());
    }
    ASSERT_EQ(0U, MemoryScopeGetCurrent());
    ASSERT_STREQ("Graphics/Textures", GetScopeName(textures));
    {
        DM_MEMORY_SCOPE_DYN(name);
        HScope other = NestedTextureScope();
        ASSERT_NE(textures, other);
        ASSERT_STREQ("Models/Textures", GetScopeName(other));
        {
            DM_MEMORY_SCOPE_DYN(graphics);
            ASSERT_EQ(textures, NestedTextureScope());
        }
        ASSERT_EQ(RegisterScope(0, name), MemoryScopeGetCurrent());
    }
    ASSERT_EQ(0U, MemoryScopeGetCurrent());
}

static HMemoryScope GetUploadScope()
{
    DM_MEMORY_SCOPE("Graphics");
    DM_MEMORY_SCOPE("Texture");
    return MemoryScopeGetCurrent();
}

static HMemoryScope FixedTextureScope()
{
    DM_MEMORY_SCOPE("Assets/Graphics/Texture");
    return MemoryScopeGetCurrent();
}

// A fixed literal shares the registered hierarchy across callers and restores each caller.
TEST(dmMemProfile, FixedScopePath)
{
    using namespace dmMemProfile;
    HScope texture;
    {
        DM_MEMORY_SCOPE("Loader");
        HScope loader = MemoryScopeGetCurrent();
        texture = FixedTextureScope();
        ASSERT_STREQ("Assets/Graphics/Texture", GetScopeName(texture));
        ASSERT_EQ(loader, MemoryScopeGetCurrent());
    }

    ASSERT_EQ(0U, MemoryScopeGetCurrent());
    ASSERT_EQ(texture, FixedTextureScope());
    DM_MEMORY_SCOPE("Assets");
    ASSERT_EQ(texture, GetUploadScope());
    DM_MEMORY_SCOPE("Other");
    HScope other = MemoryScopeGetCurrent();
    {
        DM_MEMORY_SCOPE("Assets/Graphics/Texture");
        ASSERT_EQ(texture, MemoryScopeGetCurrent());
        DM_MEMORY_SCOPE("Pixels");
        ASSERT_STREQ("Assets/Graphics/Texture/Pixels", GetScopeName(MemoryScopeGetCurrent()));
    }
    ASSERT_EQ(other, MemoryScopeGetCurrent());
    ASSERT_EQ(texture, FixedTextureScope());
    ASSERT_EQ(other, MemoryScopeGetCurrent());
}

// A call site can start at the root or run under another root, then restore its caller.
TEST(dmMemProfile, ImplicitRoots)
{
    using namespace dmMemProfile;
    const HMemoryScope upload = GetUploadScope();
    const HMemoryScope graphics = GetScopeParent(upload);
    ASSERT_STREQ("Graphics/Texture", GetScopeName(upload));
    ASSERT_EQ(0U, GetScopeParent(graphics));
    {
        DM_MEMORY_SCOPE("Resource");
        const HMemoryScope resource = MemoryScopeGetCurrent();
        ASSERT_NE(graphics, resource);
        ASSERT_EQ(0U, GetScopeParent(resource));
        ASSERT_STREQ("Resource/Graphics/Texture", GetScopeName(GetUploadScope()));
        ASSERT_EQ(resource, MemoryScopeGetCurrent());
    }
    ASSERT_EQ(0U, MemoryScopeGetCurrent());
    ASSERT_EQ(upload, GetUploadScope());
}

// C begin/end pairs and C++ guards must share the same thread state across early returns.
TEST(dmMemProfile, MixedScopeAPIs)
{
    ASSERT_TRUE(MemoryScopeIsEnabled());
    const HMemoryScope root = MemoryScopeRegister(0, "Owner");
    const HMemoryScope child = MemoryScopeRegister(root, "Textures");
    DM_MEMORY_SCOPE("Caller");
    const HMemoryScope caller = MemoryScopeGetCurrent();
    HMemoryScope previous = MemoryScopeBeginHandle(root);
    EXPECT_EQ(caller, previous);
    EXPECT_EQ(child, NestedTextureScope());
    EXPECT_EQ(root, MemoryScopeGetCurrent());
    {
        DM_MEMORY_SCOPE_DYN("Textures");
        EXPECT_EQ(child, MemoryScopeGetCurrent());
        {
            DM_MEMORY_SCOPE_DYN(root);
            EXPECT_EQ(child, NestedTextureScope());
            EXPECT_EQ(root, MemoryScopeGetCurrent());
        }
        EXPECT_EQ(child, MemoryScopeGetCurrent());
    }
    EXPECT_EQ(root, MemoryScopeGetCurrent());
    HMemoryScope parent = MemoryScopeBegin("Textures");
    EXPECT_EQ(root, parent);
    EXPECT_EQ(child, MemoryScopeGetCurrent());
    MemoryScopeEnd(parent);
    EXPECT_EQ(root, MemoryScopeGetCurrent());
    MemoryScopeEnd(previous);
    EXPECT_EQ(caller, MemoryScopeGetCurrent());

    HMemoryScope invalid;
    {
        DM_MEMORY_SCOPE_DYN((HMemoryScope)UINT16_MAX);
        invalid = MemoryScopeGetCurrent();
    }
    EXPECT_EQ(0U, invalid);
    EXPECT_EQ(caller, MemoryScopeGetCurrent());
}

// Invalid names must not create ambiguous paths or a second Unscoped row.
TEST(dmMemProfile, InvalidScopeNames)
{
    using namespace dmMemProfile;
    HScope parent = RegisterScope(0, "Parent");
    char name[128];
    memset(name, 'a', sizeof(name));
    name[sizeof(name) - 1] = 0;
    ASSERT_EQ(0U, RegisterScope(parent, name));
    ASSERT_EQ(0U, RegisterScope(0, ""));
    ASSERT_EQ(0U, RegisterScope(0, "Parent/Child"));
    ASSERT_EQ(0U, RegisterScope(parent, "Child/Leaf"));
    ASSERT_EQ(0U, RegisterScope(0, "Unscoped"));
    ASSERT_EQ(0U, MemoryScopeRegister(UINT16_MAX, "Child"));
    ASSERT_EQ(0U, RegisterScope(0, 0));
    ASSERT_STREQ("Unscoped", GetScopeLabel(0));
}

// Invalid fixed paths must not leave partial branches or register their tail as a root.
TEST(dmMemProfile, InvalidScopePaths)
{
    using namespace dmMemProfile;
    ScopeStats stats[MAX_SCOPES];
    uint32_t count = GetScopeStats(stats);
    {
        DM_MEMORY_SCOPE("/Leading");
        ASSERT_EQ(0U, MemoryScopeGetCurrent());
        DM_MEMORY_SCOPE("Trailing/");
        ASSERT_EQ(0U, MemoryScopeGetCurrent());
        DM_MEMORY_SCOPE("Empty//Part");
        ASSERT_EQ(0U, MemoryScopeGetCurrent());
        DM_MEMORY_SCOPE("Unscoped/Child");
        ASSERT_EQ(0U, MemoryScopeGetCurrent());
    }

    char path[129];
    memset(path, 'x', sizeof(path));
    path[1] = '/';
    path[sizeof(path) - 1] = 0;
    ASSERT_EQ(0U, RegisterScopePath(path));
    ASSERT_EQ(count, GetScopeStats(stats));
}

// A rejected root must populate the cache even when both handles are zero.
TEST(dmMemProfile, CachedUnscopedRoot)
{
    using namespace dmMemProfile;
    int32_atomic_t cache = 0;
    {
        ScopedTag tag("Unscoped", &cache);
        ASSERT_EQ(0U, MemoryScopeGetCurrent());
    }
    ASSERT_NE(0, dmAtomicLoadAcquire32(&cache));
    {
        DM_MEMORY_SCOPE("Parent");
        ScopedTag tag("Unscoped", &cache);
        ASSERT_STREQ("Parent/Unscoped", GetScopeName(MemoryScopeGetCurrent()));
    }
    ASSERT_EQ(0U, MemoryScopeGetCurrent());
}

// Growing the address table must neither lose existing owners nor charge its storage to their scope.
TEST(dmMemProfile, ScopeTableGrowth)
{
    using namespace dmMemProfile;
    const HScope read_scope = RegisterScope(0, "Read");
    ScopeStats before[MAX_SCOPES], live[MAX_SCOPES], after[MAX_SCOPES];
    const uint32_t count = 5000;
    void** blocks = new void*[count];
    GetScopeStats(before);
    {
        DM_MEMORY_SCOPE("Read");
        for (uint32_t i = 0; i < count; ++i)
        {
            blocks[i] = Alloc(16);
        }
    }
    GetScopeStats(live);
    for (uint32_t i = 0; i < count; ++i)
    {
        Free(blocks[i]);
    }

    GetScopeStats(after);
    delete[] blocks;
    ASSERT_EQ(count, live[read_scope].m_LiveCount - before[read_scope].m_LiveCount);
    ASSERT_EQ(count, live[read_scope].m_TotalCount - before[read_scope].m_TotalCount);
    ASSERT_EQ(before[read_scope].m_LiveBytes, after[read_scope].m_LiveBytes);
}

// The aggregate statistics must include separate scopes and retain cumulative totals after release.
TEST(dmMemProfile, TotalsAcrossScopes)
{
    using namespace dmMemProfile;
    Heap first = {};
    Heap second = {};
    first.m_Scope = RegisterScope(0, "FirstHeap");
    second.m_Scope = RegisterScope(0, "SecondHeap");
    Stats before, live, after;
    GetStats(&before);
    RecordHeapResize(&first, 0, 64);
    RecordHeapResize(&second, 0, 128);
    RecordHeapResize(&first, 64, 32);
    GetStats(&live);
    ReleaseHeap(&first);
    ReleaseHeap(&second);
    GetStats(&after);
    ASSERT_EQ(160, live.m_TotalActive - before.m_TotalActive);
    ASSERT_EQ(before.m_TotalActive, after.m_TotalActive);
    ASSERT_EQ(224, after.m_TotalAllocated - before.m_TotalAllocated);
    ASSERT_EQ(3, after.m_AllocationCount - before.m_AllocationCount);
}

#if defined(DM_HAS_THREADS)
static const uint32_t SCOPE_LOOKUPS = 64;

struct ScopeWorker
{
    int32_atomic_t* m_Start;
    HMemoryScope    m_Results[SCOPE_LOOKUPS];
    HMemoryScope    m_Shared[SCOPE_LOOKUPS];
};

static void RegisterOnWorker(void* data)
{
    ScopeWorker* worker = (ScopeWorker*)data;
    while (!dmAtomicLoadAcquire32(worker->m_Start))
    {
    }

    for (uint32_t i = 0; i < SCOPE_LOOKUPS; ++i)
    {
        DM_MEMORY_SCOPE_DYN((i & 1) ? "Update" : "Samplers");
        worker->m_Results[i] = NestedTextureScope();
        DM_MEMORY_SCOPE("Shared/Worker");
        worker->m_Shared[i] = MemoryScopeGetCurrent();
    }
}

// Samplers and Update share bucket 148. Concurrent lookups at one child call site must
// keep the two paths distinct and reuse the same handle for each path.
TEST(dmMemProfile, ConcurrentScopeRegistration)
{
    const uint32_t count = 4;
    ScopeWorker workers[count] = {};
    dmThread::Thread threads[count];
    int32_atomic_t start = 0;
    for (uint32_t i = 0; i < count; ++i)
    {
        workers[i].m_Start = &start;
        threads[i] = dmThread::New(RegisterOnWorker, 65536, &workers[i], "scope_register");
    }

    dmAtomicStoreRelease32(&start, 1);
    for (uint32_t i = 0; i < count; ++i)
    {
        dmThread::Join(threads[i]);
    }

    ASSERT_STREQ("Samplers/Textures", dmMemProfile::GetScopeName(workers[0].m_Results[0]));
    ASSERT_STREQ("Update/Textures", dmMemProfile::GetScopeName(workers[0].m_Results[1]));
    ASSERT_STREQ("Shared/Worker", dmMemProfile::GetScopeName(workers[0].m_Shared[0]));
    for (uint32_t i = 0; i < count; ++i)
    {
        for (uint32_t j = 0; j < SCOPE_LOOKUPS; ++j)
        {
            ASSERT_EQ(workers[0].m_Results[j & 1], workers[i].m_Results[j]);
            ASSERT_EQ(workers[0].m_Shared[0], workers[i].m_Shared[j]);
        }
    }
}

static void FreeOnWorker(void* data)
{
    DM_MEMORY_SCOPE("Sound");
    Free(data);
}

// A worker releasing a block must debit the allocating thread's original tag.
TEST(dmMemProfile, CrossThreadFree)
{
    using namespace dmMemProfile;
    const HScope preload = RegisterScope(0, "Preload");
    const HScope sound = RegisterScope(0, "Sound");
    ScopeStats before[MAX_SCOPES], live[MAX_SCOPES], after[MAX_SCOPES];
    GetScopeStats(before);
    void* ptr;
    {
        DM_MEMORY_SCOPE("Preload");
        ptr = Alloc(512);
    }
    GetScopeStats(live);
    dmThread::Thread worker = dmThread::New(FreeOnWorker, 65536, ptr, "scope_free");
    dmThread::Join(worker);
    GetScopeStats(after);
    ASSERT_EQ(before[preload].m_LiveCount + 1, live[preload].m_LiveCount);
    ASSERT_EQ(before[preload].m_LiveBytes, after[preload].m_LiveBytes);
    ASSERT_EQ(before[sound].m_LiveCount, after[sound].m_LiveCount);
}

struct ResizeWorker
{
    void*          m_Block;
    int32_atomic_t m_Done;
};

static const uint32_t RESIZE_COUNT = 4096;

static void ResizeOnWorker(void* data)
{
    ResizeWorker* worker = (ResizeWorker*)data;
    for (uint32_t i = 0; i < RESIZE_COUNT; ++i)
    {
        worker->m_Block = Realloc(worker->m_Block, i % 2 ? 64 : 1024);
    }

    dmAtomicStoreRelease32(&worker->m_Done, 1);
}

// Sampling during a cross-thread realloc must never show the block disappearing from its owner.
TEST(dmMemProfile, SampleDuringRealloc)
{
    using namespace dmMemProfile;
    const HScope scope = RegisterScope(0, "Recreate");
    ScopeStats before[MAX_SCOPES], sample[MAX_SCOPES];
    ASSERT_TRUE(AreScopesEnabled());
    GetScopeStats(before);
    ResizeWorker worker = {};
    {
        DM_MEMORY_SCOPE("Recreate");
        worker.m_Block = Alloc(64);
    }

    dmThread::Thread thread = dmThread::New(ResizeOnWorker, 65536, &worker, "scope_resize");
    bool valid = true;
    do
    {
        GetScopeStats(sample);
        valid &= sample[scope].m_LiveCount == before[scope].m_LiveCount + 1;
        valid &= sample[scope].m_LiveBytes >= before[scope].m_LiveBytes + 64;
        valid &= sample[scope].m_PeakBytes >= sample[scope].m_LiveBytes;
    } while (!dmAtomicLoadAcquire32(&worker.m_Done));

    dmThread::Join(thread);
    Free(worker.m_Block);
    GetScopeStats(sample);
    ASSERT_TRUE(valid);
    ASSERT_EQ(RESIZE_COUNT + 1, sample[scope].m_TotalCount - before[scope].m_TotalCount);
    ASSERT_EQ(before[scope].m_LiveBytes, sample[scope].m_LiveBytes);
    ASSERT_EQ(before[scope].m_LiveCount, sample[scope].m_LiveCount);
}

static const uint32_t NATIVE_BLOCKS = 1536;

struct NativeWorker
{
    void**          m_Blocks;
    int32_atomic_t* m_Start;
};

static void AllocateOnWorker(void* data)
{
    NativeWorker* worker = (NativeWorker*)data;
    while (!dmAtomicLoadAcquire32(worker->m_Start))
    {
    }

    {
        DM_MEMORY_SCOPE("PostCreate");
        for (uint32_t i = 0; i < NATIVE_BLOCKS; ++i)
        {
            worker->m_Blocks[i] = Alloc(32);
        }
    }

    DM_MEMORY_SCOPE("Destroy");
    for (uint32_t i = 0; i < NATIVE_BLOCKS; ++i)
    {
        worker->m_Blocks[i] = Realloc(worker->m_Blocks[i], 1024);
    }
}

// Concurrent shard growth and moving resizes must preserve the shared owner and its exact counts.
TEST(dmMemProfile, ConcurrentNativeAllocations)
{
    using namespace dmMemProfile;
    const uint32_t count = 4;
    const uint32_t blocks = count * NATIVE_BLOCKS;
    void** pointers = new void*[blocks];
    NativeWorker workers[count];
    dmThread::Thread threads[count];
    int32_atomic_t start = 0;
    ScopeStats before[MAX_SCOPES] = {}, live[MAX_SCOPES], after[MAX_SCOPES];
    ASSERT_TRUE(AreScopesEnabled());
    GetScopeStats(before);
    for (uint32_t i = 0; i < count; ++i)
    {
        workers[i].m_Blocks = pointers + i * NATIVE_BLOCKS;
        workers[i].m_Start = &start;
        threads[i] = dmThread::New(AllocateOnWorker, 65536, &workers[i], "scope_native");
    }

    dmAtomicStoreRelease32(&start, 1);
    for (uint32_t i = 0; i < count; ++i)
    {
        dmThread::Join(threads[i]);
    }

    GetScopeStats(live);
    for (uint32_t i = 0; i < blocks; ++i)
    {
        Free(pointers[i]);
    }

    delete[] pointers;
    GetScopeStats(after);

    const HScope scope = RegisterScope(0, "PostCreate");
    const HScope destroy = RegisterScope(0, "Destroy");
    ASSERT_EQ(blocks, live[scope].m_LiveCount - before[scope].m_LiveCount);
    ASSERT_GE(live[scope].m_LiveBytes - before[scope].m_LiveBytes, blocks * 1024U);
    ASSERT_EQ(blocks * 2, after[scope].m_TotalCount - before[scope].m_TotalCount);
    ASSERT_GE(after[scope].m_PeakBytes, live[scope].m_LiveBytes);
    ASSERT_EQ(before[scope].m_LiveBytes, after[scope].m_LiveBytes);
    ASSERT_EQ(before[scope].m_LiveCount, after[scope].m_LiveCount);
    ASSERT_EQ(before[destroy].m_TotalCount, after[destroy].m_TotalCount);
}

struct HeapWorker
{
    dmMemProfile::Heap m_Heap;
    int32_atomic_t*    m_Start;
};

static const uint32_t HEAP_BLOCKS = 4096;
static const uint64_t HEAP_BLOCK_SIZE = 256 * 1024;

static void GrowHeapOnWorker(void* data)
{
    using namespace dmMemProfile;
    HeapWorker* worker = (HeapWorker*)data;
    while (!dmAtomicLoadAcquire32(worker->m_Start))
    {
    }

    for (uint32_t i = 0; i < HEAP_BLOCKS; ++i)
    {
        RecordHeapResize(&worker->m_Heap, 0, HEAP_BLOCK_SIZE);
        RecordHeapResize(&worker->m_Heap, HEAP_BLOCK_SIZE, HEAP_BLOCK_SIZE * 2);
    }
}

// Concurrent heaps sharing a category must preserve 64-bit totals and the peak after release.
TEST(dmMemProfile, ConcurrentHeaps)
{
    using namespace dmMemProfile;
    const HScope scope = RegisterScope(0, "Heap");
    const uint32_t count = 4;
    HeapWorker workers[count] = {};
    dmThread::Thread threads[count];
    int32_atomic_t start = 0;
    ScopeStats before[MAX_SCOPES], live[MAX_SCOPES], after[MAX_SCOPES];
    ASSERT_TRUE(AreScopesEnabled());
    GetScopeStats(before);
    for (uint32_t i = 0; i < count; ++i)
    {
        workers[i].m_Heap.m_Scope = scope;
        workers[i].m_Start = &start;
        threads[i] = dmThread::New(GrowHeapOnWorker, 65536, &workers[i], "scope_heap");
    }

    dmAtomicStoreRelease32(&start, 1);
    for (uint32_t i = 0; i < count; ++i)
    {
        dmThread::Join(threads[i]);
    }

    GetScopeStats(live);
    for (uint32_t i = 0; i < count; ++i)
    {
        ReleaseHeap(&workers[i].m_Heap);
    }

    GetScopeStats(after);

    const uint64_t blocks = count * HEAP_BLOCKS;
    ASSERT_EQ(blocks, live[scope].m_LiveCount - before[scope].m_LiveCount);
    ASSERT_EQ(blocks * HEAP_BLOCK_SIZE * 2, live[scope].m_LiveBytes - before[scope].m_LiveBytes);
    ASSERT_EQ(blocks * 2, after[scope].m_TotalCount - before[scope].m_TotalCount);
    ASSERT_EQ(blocks * HEAP_BLOCK_SIZE * 3, after[scope].m_TotalBytes - before[scope].m_TotalBytes);
    ASSERT_EQ(live[scope].m_LiveBytes, after[scope].m_PeakBytes);
    ASSERT_EQ(before[scope].m_LiveBytes, after[scope].m_LiveBytes);
    ASSERT_EQ(before[scope].m_LiveCount, after[scope].m_LiveCount);
}
#endif

// Desktop hooks charge the usable size, which can vary with allocator bin reuse.
// Linked hooks see the requested size, including a four-byte new int[1] on web.
static int32_t ExpectedBytes(void* ptr, size_t requested)
{
#if defined(DM_PLATFORM_LINUX)
    return (int32_t)malloc_usable_size(ptr);
#elif defined(DM_PLATFORM_MACOS)
    return (int32_t)malloc_size(ptr);
#else
    return (int32_t)requested;
#endif
}

#if defined(DM_PLATFORM_LINUX) || defined(DM_PLATFORM_MACOS) || defined(__ANDROID__) || defined(__EMSCRIPTEN__)
TEST(dmMemProfile, TestMalloc)
{
    dmMemProfile::Stats stats1, stats2, stats3;
    dmMemProfile::GetStats(&stats1);
    void* p = malloc(1024);
    g_dont_optimize = p;
    int32_t bytes = ExpectedBytes(p, 1024);
    dmMemProfile::GetStats(&stats2);

    ASSERT_EQ(1, stats2.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(bytes, stats2.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats2.m_TotalAllocated - stats1.m_TotalAllocated);

    free(p);
    dmMemProfile::GetStats(&stats3);

    ASSERT_EQ(1, stats3.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(0, stats3.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats3.m_TotalAllocated - stats1.m_TotalAllocated);
}

TEST(dmMemProfile, TestCalloc)
{
    dmMemProfile::Stats stats1, stats2, stats3;
    dmMemProfile::GetStats(&stats1);
    void* p = calloc(1024, 1);
    g_dont_optimize = p;
    int32_t bytes = ExpectedBytes(p, 1024);
    dmMemProfile::GetStats(&stats2);

    ASSERT_EQ(1, stats2.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(bytes, stats2.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats2.m_TotalAllocated - stats1.m_TotalAllocated);

    free(p);
    dmMemProfile::GetStats(&stats3);

    ASSERT_EQ(1, stats3.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(0, stats3.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats3.m_TotalAllocated - stats1.m_TotalAllocated);
}

TEST(dmMemProfile, TestRealloc)
{
    dmMemProfile::Stats stats1, stats2, stats3;
    dmMemProfile::GetStats(&stats1);
    void* p = malloc(1024);
    g_dont_optimize = p;
    int32_t original_bytes = ExpectedBytes(p, 1024);
    memset(p, 0xcc, 1024);
    p = realloc(p, 1024);
    uint8_t *p8 = (uint8_t*) p;
    for (int i = 0; i < 1024; ++i)
        ASSERT_EQ((uint8_t) 0xcc, p8[i]);
    int32_t bytes = ExpectedBytes(p, 1024);
    dmMemProfile::GetStats(&stats2);

    ASSERT_EQ(2, stats2.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(bytes, stats2.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(original_bytes + bytes, stats2.m_TotalAllocated - stats1.m_TotalAllocated);

    free(p);
    dmMemProfile::GetStats(&stats3);

    ASSERT_EQ(2, stats3.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(0, stats3.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(original_bytes + bytes, stats3.m_TotalAllocated - stats1.m_TotalAllocated);
}

#ifndef _MSC_VER

#if !defined(__MACH__)
TEST(dmMemProfile, TestMemAlign)
{
    dmMemProfile::Stats stats1, stats2, stats3;
    dmMemProfile::GetStats(&stats1);

    void* p = memalign(16, 1024);
    g_dont_optimize = p;
    int32_t bytes = ExpectedBytes(p, 1024);
    dmMemProfile::GetStats(&stats2);

    ASSERT_EQ(1, stats2.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(bytes, stats2.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats2.m_TotalAllocated - stats1.m_TotalAllocated);

    free(p);
    dmMemProfile::GetStats(&stats3);

    ASSERT_EQ(1, stats3.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(0, stats3.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats3.m_TotalAllocated - stats1.m_TotalAllocated);
}
#endif


#if !defined(ANDROID)
TEST(dmMemProfile, TestPosixMemAlign)
{
    dmMemProfile::Stats stats1, stats2, stats3;
    dmMemProfile::GetStats(&stats1);

    void* p;
    posix_memalign(&p, 16, 1024);
    g_dont_optimize = p;
    int32_t bytes = ExpectedBytes(p, 1024);
    dmMemProfile::GetStats(&stats2);

    ASSERT_EQ(1, stats2.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(bytes, stats2.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats2.m_TotalAllocated - stats1.m_TotalAllocated);

    free(p);
    dmMemProfile::GetStats(&stats3);

    ASSERT_EQ(1, stats3.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(0, stats3.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats3.m_TotalAllocated - stats1.m_TotalAllocated);
}
#endif

#endif

#endif

#if defined(__APPLE__) || defined(DM_PLATFORM_LINUX)
static int g_NewHandlerCalls;

static void LastNewHandler()
{
    ++g_NewHandlerCalls;
    std::set_new_handler(0);
}

static void FirstNewHandler()
{
    ++g_NewHandlerCalls;
    std::set_new_handler(LastNewHandler);
}

// An impossible size must retry with the updated handler and leave nothrow new able to return null.
TEST(dmMemProfile, NewHandlerRetry)
{
    volatile size_t size = SIZE_MAX;
    g_NewHandlerCalls = 0;
    std::new_handler previous = std::set_new_handler(FirstNewHandler);
    void* ptr = ::operator new(size, std::nothrow);
    std::set_new_handler(previous);
    ASSERT_TRUE(ptr == 0);
    ASSERT_EQ(2, g_NewHandlerCalls);
}
#endif

TEST(dmMemProfile, TestNewDelete1)
{
    dmMemProfile::Stats stats1, stats2, stats3;
    dmMemProfile::GetStats(&stats1);
    int* p = new int;
    g_dont_optimize = p;
    int32_t bytes = ExpectedBytes(p, sizeof(int));
    dmMemProfile::GetStats(&stats2);

    ASSERT_EQ(1, stats2.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(bytes, stats2.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats2.m_TotalAllocated - stats1.m_TotalAllocated);

    delete p;
    dmMemProfile::GetStats(&stats3);

    ASSERT_EQ(1, stats3.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(0, stats3.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats3.m_TotalAllocated - stats1.m_TotalAllocated);
}

TEST(dmMemProfile, TestNewDelete2)
{
    dmMemProfile::Stats stats1, stats2, stats3;
    dmMemProfile::GetStats(&stats1);
    int* p = new int[1];
    g_dont_optimize = p;
    int32_t bytes = ExpectedBytes(p, sizeof(int));
    dmMemProfile::GetStats(&stats2);

    ASSERT_EQ(1, stats2.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(bytes, stats2.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats2.m_TotalAllocated - stats1.m_TotalAllocated);

    delete[] p;
    dmMemProfile::GetStats(&stats3);

    ASSERT_EQ(1, stats3.m_AllocationCount - stats1.m_AllocationCount);
    ASSERT_EQ(0, stats3.m_TotalActive - stats1.m_TotalActive);
    ASSERT_EQ(bytes, stats3.m_TotalAllocated - stats1.m_TotalAllocated);
}

#else

// Builds without scopes keep the disabled API available without linking allocation hooks.
TEST(dmMemProfile, Disabled)
{
    dmMemProfile::ScopeStats stats[dmMemProfile::MAX_SCOPES];
    DM_MEMORY_SCOPE("Ignored");
    ASSERT_FALSE(MemoryScopeIsEnabled());
    ASSERT_EQ(1U, dmMemProfile::GetScopeStats(stats));
    ASSERT_EQ(0U, stats[0].m_LiveBytes);
}

#endif

int main(int argc, char **argv)
{
    dmMemProfile::Initialize();
    ProfileInitialize();

    jc_test_init(&argc, argv);
    int ret = jc_test_run_all();
    ProfileFinalize();
    dmMemProfile::Finalize();
    return ret;
}
