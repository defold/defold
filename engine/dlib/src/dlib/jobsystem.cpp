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


#include <stdio.h> // printf
#include <new>

#include <dmsdk/dlib/memprofile.hpp>
#include <dlib/thread.h> // We want the defines DM_HAS_THREADS

#include <dmsdk/dlib/dstrings.h>
#include <dmsdk/dlib/math.h>
#include <dmsdk/dlib/array.h>
#include <dmsdk/dlib/atomic.h>
#include <dmsdk/dlib/log.h>
#include <dmsdk/dlib/profile.h>
#include <dmsdk/dlib/time.h>
#include <dmsdk/dlib/object_pool.h>

#if defined(DM_HAS_THREADS)
    #include <dmsdk/dlib/condition_variable.h>
#endif

// On non threaded system, this is a place holder struct in order to make the client code cleaner
#include <dmsdk/dlib/mutex.h>

#include "jc/ringbuffer.h"
#include "jobsystem.h"

struct JobContext;

struct JobItem
{
    Job         m_Job;
    HJob        m_Parent;       // We can only have one parent task (no parent == INVALID_JOB)
    HJob        m_Sibling;      // Index to the next sibling (or INVALID_JOB)
    HJob        m_FirstChild;   // Index to the first child (or INVALID_JOB)
    HJob        m_LastChild;     // Index to the last child (or INVALID_JOB)
    uint64_t    m_TimeCreated;  // to help sorting, and avoid starvation
    uint32_t    m_Generation;   // Used to detect old handles
    int32_t     m_Result;       // The result after processing

    // Run this task only after the children have all completed
    int32_atomic_t  m_NumChildren;
    int32_atomic_t  m_NumChildrenCompleted;

    JobSystemStatus m_Status;
    uint8_t         m_CancelRequested:1;
    uint8_t         :7;
};

struct JobThreadContext
{
    struct JobContext*      m_Context;
    dmObjectPool<JobItem>   m_Items;
    jc::RingBuffer<HJob>    m_Work;         // Workload queue (currently fifo)
    jc::RingBuffer<HJob>    m_Done;         // Processed tasks, ready for callbacks
    uint32_t                m_Generation;

    dmMutex::HMutex         m_Mutex;        // On unsupported platforms, this is a null pointer
#if defined(DM_HAS_THREADS)
    dmConditionVariable::HConditionVariable m_WakeupCond;
    dmConditionVariable::HConditionVariable m_ProgressCond;
    bool                                    m_WaitingForProgress;
    bool                                    m_Run;
#endif
};

struct JobContext
{
#if defined(DM_HAS_THREADS)
    dmArray<dmThread::Thread> m_Threads;
    dmThread::TlsKey          m_UpdateThreadKey;
#endif
    JobThreadContext    m_ThreadContext;
    int32_atomic_t      m_Initialized;
    bool                m_UseThreads;
};

static const uint32_t   INVALID_INDEX   = 0xFFFFFFFF;
static const HJob       INVALID_JOB     = 0;    // we always start at generation=1, so we can never have a 0 handle

// ***********************************************************************************
static JobSystemStatus PutWork(JobThreadContext* ctx, HJob job);
static void PutDone(JobThreadContext* ctx, HJob job, JobSystemStatus status, int32_t result);

// ***********************************************************************************
// MISC

static inline uint64_t MakeHandle(uint32_t generation, uint32_t index)
{
    uint64_t handle = ((uint64_t)generation << 32) | index;
    return handle;
}

static inline uint32_t ToGeneration(HJob job)
{
    return (job >> 32) & 0xFFFFFFFF;
}

static inline uint32_t ToIndex(HJob job)
{
    return job & 0xFFFFFFFF;
}

static JobItem* GetJobItem(JobThreadContext* ctx, HJob hjob)
{
    uint32_t generation = ToGeneration(hjob);
    uint32_t index      = ToIndex(hjob);
    JobItem* item = ctx->m_Items.GetPtr(index);
    if (item == 0 || item->m_Generation != generation)
        return 0;
    return item;
}

static JobItem* CheckItem(JobThreadContext* ctx, HJob hjob)
{
    JobItem* item = GetJobItem(ctx, hjob);
    assert(item != 0); // Generation differed!
    return item;
}

// ***********************************************************************************
// Jobs

static void RemoveChildFromParent(JobThreadContext* ctx, HJob hchild)
{
    JobItem* child = GetJobItem(ctx, hchild);
    if (!child)
        return;

    JobItem* parent = GetJobItem(ctx, child->m_Parent);
    if (!parent)
    {
        return;
    }
    child->m_Parent = INVALID_JOB;

    HJob prev_hchild = INVALID_JOB;
    HJob cur_hchild = parent->m_FirstChild;

    while (cur_hchild != INVALID_JOB)
    {
        JobItem* child = GetJobItem(ctx, cur_hchild);
        HJob next_hchild = child->m_Sibling;

        if (cur_hchild == hchild)
        {
            if (prev_hchild == INVALID_JOB)
            {
                parent->m_FirstChild = next_hchild;
            }
            else
            {
                JobItem* prev_child = GetJobItem(ctx, prev_hchild);
                prev_child->m_Sibling = next_hchild;
            }

            if (parent->m_LastChild == hchild)
            {
                parent->m_LastChild = (prev_hchild == INVALID_JOB) ? next_hchild : prev_hchild;
            }

            child->m_Sibling = INVALID_JOB;
            return;
        }

        prev_hchild = cur_hchild;
        cur_hchild = next_hchild;
    }
}

// static void PrintParent(JobThreadContext* ctx, JobItem* parent)
// {
//     if (!parent)
//         return;

//     printf("Parent state: nc: %d  done: %d\n", dmAtomicGet32(&parent->m_NumChildren), dmAtomicGet32(&parent->m_NumChildrenCompleted));
//     HJob hchild = parent->m_FirstChild;
//     while (hchild != INVALID_JOB)
//     {
//         JobItem* child = GetJobItem(ctx, hchild);
//         if (child == 0)
//         {
//             printf("  child == 0!!! \n");
//             break; // We cannot iterate further
//         }

//         printf("  child: %llx (%u %u)  s: %d\n", hchild, ToGeneration(hchild), ToIndex(hchild), child->m_Status);

//         hchild = child->m_Sibling;
//     }
// }

static void FreeJob(JobThreadContext* ctx, HJob hjob)
{
    uint32_t generation = ToGeneration(hjob);
    uint32_t index = ToIndex(hjob);

    JobItem& item = ctx->m_Items.Get(index);
    assert(item.m_Generation == generation);

    RemoveChildFromParent(ctx, hjob);

    item.m_Generation = INVALID_INDEX;
    item.m_Status = JOBSYSTEM_STATUS_FREE;
    item.m_CancelRequested = 0;

    ctx->m_Items.Free(index, false);
}

JobSystemResult JobSystemSetParent(HJobContext context, HJob hchild, HJob hparent)
{
    JobThreadContext* ctx = &context->m_ThreadContext;
    DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);

    JobItem* item = CheckItem(ctx, hchild);
    JobItem* parent = CheckItem(ctx, hparent);

    assert(item->m_Status == JOBSYSTEM_STATUS_CREATED);
    assert(parent->m_Status <= JOBSYSTEM_STATUS_QUEUED); // If it has started to process, it's too late

    // You should only call setparent once per task
    assert(item->m_Parent == INVALID_JOB);
    assert(item->m_Sibling == INVALID_JOB);

    item->m_Parent = hparent;
    item->m_Sibling = INVALID_JOB;
    if (parent->m_FirstChild == INVALID_JOB)
    {
        parent->m_FirstChild = hchild;
        parent->m_LastChild = hchild;
    }
    else
    {
        JobItem* last_child = GetJobItem(ctx, parent->m_LastChild);
        last_child->m_Sibling = hchild;
        parent->m_LastChild = hchild;
    }
    dmAtomicIncrement32(&parent->m_NumChildren);

    // TODO: Make sure all the children inherit the priority of the parent

    return JOBSYSTEM_RESULT_OK;
}

HJob JobSystemCreateJob(HJobContext context, Job* job)
{
    JobThreadContext* ctx = &context->m_ThreadContext;

    uint32_t index;
    uint64_t generation;
    JobItem* item;
    DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);

    if (ctx->m_Items.Full())
        ctx->m_Items.OffsetCapacity(64);

    index = ctx->m_Items.Alloc();
    generation = ctx->m_Generation++;
    item = &ctx->m_Items.Get(index);

    // Workers can create jobs while another thread grows or compacts the pool.
    memset(item, 0, sizeof(JobItem));

    item->m_TimeCreated  = dmTime::GetMonotonicTime();
    item->m_Job          = *job;
    item->m_Generation   = generation;
    item->m_Status       = JOBSYSTEM_STATUS_CREATED;
    item->m_Parent       = INVALID_JOB;
    item->m_Sibling      = INVALID_JOB;
    item->m_FirstChild   = INVALID_JOB;
    item->m_LastChild    = INVALID_JOB;

    HJob hjob = MakeHandle(generation, index);
    return hjob;
}

JobSystemResult JobSystemPushJob(HJobContext context, HJob hjob)
{
    if (dmAtomicGet32(&context->m_Initialized) == 0)
    {
        return JOBSYSTEM_RESULT_ERROR;
    }

    JobThreadContext* ctx = &context->m_ThreadContext;

    JobSystemStatus status = PutWork(ctx, hjob);
    if (status == JOBSYSTEM_STATUS_CANCELED)
        return JOBSYSTEM_RESULT_CANCELED;

#if defined(DM_HAS_THREADS)
    if (ctx->m_WakeupCond)
    {
        dmConditionVariable::Signal(ctx->m_WakeupCond);
    }
#endif

    return JOBSYSTEM_RESULT_OK;
}

void* JobSystemGetContext(HJobContext context, HJob hjob)
{
    JobThreadContext* ctx = &context->m_ThreadContext;
    DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);
    JobItem* item = GetJobItem(ctx, hjob);
    if (!item)
        return 0;
    return item->m_Job.m_Context;
}

void* JobSystemGetData(HJobContext context, HJob hjob)
{
    JobThreadContext* ctx = &context->m_ThreadContext;
    DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);
    JobItem* item = GetJobItem(ctx, hjob);
    if (!item)
        return 0;
    return item->m_Job.m_Data;
}

static JobSystemResult CancelJobInternal(JobThreadContext* ctx, HJob hjob)
{
    JobItem* item = GetJobItem(ctx, hjob);
    if (!item)
        return JOBSYSTEM_RESULT_INVALID_HANDLE;

    JobSystemResult result = JOBSYSTEM_RESULT_CANCELED;

    if (item->m_Status == JOBSYSTEM_STATUS_PROCESSING || item->m_Status == JOBSYSTEM_STATUS_CALLBACK)
    {
        item->m_CancelRequested = 1;
        result = JOBSYSTEM_RESULT_PENDING;
    }
    else if (item->m_Status == JOBSYSTEM_STATUS_FINISHED)
    {
        item->m_Status = JOBSYSTEM_STATUS_CANCELED;
        item->m_Result = 0;
    }
    else
    {
        // Can only cancel queued/created items directly, but still wait on children when already canceled
        assert(item->m_Status == JOBSYSTEM_STATUS_CREATED || item->m_Status == JOBSYSTEM_STATUS_QUEUED || item->m_Status == JOBSYSTEM_STATUS_CANCELED);
        item->m_Status = JOBSYSTEM_STATUS_CANCELED;
    }

    HJob hchild = item->m_FirstChild;
    while (hchild != INVALID_JOB)
    {
        JobSystemResult childresult = CancelJobInternal(ctx, hchild);
        if (childresult == JOBSYSTEM_RESULT_INVALID_HANDLE)
        {
            break; // We cannot get the item pointer
        }

        JobItem* child = GetJobItem(ctx, hchild);
        if (child == 0)
        {
            break; // We cannot iterate further
        }

        if (childresult == JOBSYSTEM_RESULT_PENDING)
            result = JOBSYSTEM_RESULT_PENDING;

        hchild = child->m_Sibling;
    }

    return result;
}

JobSystemResult JobSystemCancelJob(HJobContext context, HJob hjob)
{
    JobThreadContext* ctx = &context->m_ThreadContext;
    DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);
    return CancelJobInternal(ctx, hjob);
}

// ***********************************************************************************
// Job Thread


static JobSystemStatus PutWork(JobThreadContext* ctx, HJob job)
{
    DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);

    uint32_t generation = ToGeneration(job);
    uint32_t index      = ToIndex(job);
    JobItem& item = ctx->m_Items.Get(index);
    assert(item.m_Generation == generation);

    if (item.m_Status != JOBSYSTEM_STATUS_CREATED)
        return item.m_Status;

    item.m_Status = JOBSYSTEM_STATUS_QUEUED;

    if (ctx->m_Work.Full())
        ctx->m_Work.OffsetCapacity(16);
    ctx->m_Work.Push(job);

#if defined(DM_HAS_THREADS)
    if (ctx->m_WaitingForProgress)
    {
        dmConditionVariable::Signal(ctx->m_ProgressCond);
    }

#endif

    return item.m_Status;
}

static void PutDone(JobThreadContext* ctx, HJob hjob, JobSystemStatus status, int32_t result)
{
    DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);

    uint32_t generation = ToGeneration(hjob);
    uint32_t index      = ToIndex(hjob);
    JobItem& item = ctx->m_Items.Get(index);
    assert(item.m_Generation == generation);

    if (status == JOBSYSTEM_STATUS_FINISHED && item.m_CancelRequested)
    {
        status = JOBSYSTEM_STATUS_CANCELED;
        result = 0;
    }

    item.m_Status = status;
    item.m_Result = result;

    if (item.m_Parent != INVALID_JOB)
    {
        JobItem* parent = GetJobItem(ctx, item.m_Parent);
        if (parent)
            dmAtomicIncrement32(&parent->m_NumChildrenCompleted);
    }

    // Keep parents alive until their remaining child callbacks can be canceled.
    // Otherwise, callback-free jobs need no owner-thread completion dispatch.
    if (!item.m_Job.m_Callback && item.m_FirstChild == INVALID_JOB)
        FreeJob(ctx, hjob);
    else
    {
        if (ctx->m_Done.Full())
            ctx->m_Done.OffsetCapacity(16);
        ctx->m_Done.Push(hjob);
    }

#if defined(DM_HAS_THREADS)
    if (ctx->m_WaitingForProgress)
    {
        dmConditionVariable::Signal(ctx->m_ProgressCond);
    }

#endif
}

static void CancelAllJobs(HJobContext context)
{
    JobThreadContext* ctx = &context->m_ThreadContext;
    DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);

    uint32_t size = ctx->m_Work.Size();
    for (uint32_t i = 0; i < size; ++i)
    {
        HJob hjob = ctx->m_Work[i];
        PutDone(ctx, hjob, JOBSYSTEM_STATUS_CANCELED, 0);
    }

    ctx->m_Work.Clear();
}

static void ProcessOneJob(JobThreadContext* ctx, HJob hjob)
{
    uint32_t generation = ToGeneration(hjob);
    uint32_t index      = ToIndex(hjob);

    Job job;
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);

        JobItem& item = ctx->m_Items.Get(index);
        assert(item.m_Generation == generation);

        // The item may have been cancelled just before
        bool finished = item.m_Status > JOBSYSTEM_STATUS_QUEUED;
        if (finished)
        {
            PutDone(ctx, hjob, item.m_Status, 0);
            return;
        }

        job = item.m_Job;

        // Make sure it cannot be canceled now
        item.m_Status = JOBSYSTEM_STATUS_PROCESSING;
    }

    // Don't keep the lock here, as the jobs may use their own locks, and it may easily lead to a dead lock
    HJobContext context = ctx->m_Context;
    int32_t result = job.m_Process(context, hjob, job.m_Context, job.m_Data);

    PutDone(ctx, hjob, JOBSYSTEM_STATUS_FINISHED, result);
}

static HJob SelectAndPopJob(JobThreadContext* ctx, uint64_t time, FJobFilter filter, void* filter_context, JobItem** out_item)
{
    uint32_t size = ctx->m_Work.Size();
    for (uint32_t i = 0; i < size;)
    {
        HJob hjob = ctx->m_Work[i];
        JobItem* item = GetJobItem(ctx, hjob);

        bool children_finished = item->m_NumChildren == item->m_NumChildrenCompleted;

        // Check if the item meets our criteria
        if (item->m_Status == JOBSYSTEM_STATUS_CANCELED && children_finished)
        {
            size--;
            ctx->m_Work.Erase(i);
            PutDone(ctx, hjob, JOBSYSTEM_STATUS_CANCELED, 0);
            continue;
        }

        if (!children_finished)
        {
            // Still waiting for the children to finish
            ++i;
            continue;
        }

        if (filter && !filter(&item->m_Job, filter_context))
        {
            ++i;
            continue;
        }

        // The item is selected and removed from the array
        ctx->m_Work.Erase(i);
        *out_item = item;
        return hjob;
    }
    *out_item = 0;
    return INVALID_JOB;
}

void JobSystemProcessOne(HJobContext context, bool wait, FJobFilter filter, void* filter_context)
{
#if !defined(DM_HAS_THREADS)
    (void)wait;
#endif
    JobThreadContext* ctx = &context->m_ThreadContext;
    HJob hjob;
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);
        JobItem* item = 0;
        hjob = SelectAndPopJob(ctx, 0, filter, filter_context, &item);
        if (hjob == INVALID_JOB)
        {
#if defined(DM_HAS_THREADS)
            if (wait && context->m_UseThreads && ctx->m_Done.Empty())
            {
                ctx->m_WaitingForProgress = true;
                dmConditionVariable::Wait(ctx->m_ProgressCond, ctx->m_Mutex);
                ctx->m_WaitingForProgress = false;
            }

#endif
            return;
        }
    }

    ProcessOneJob(ctx, hjob);
}

// Good for unit testing with/without threads enabled
static void UpdateSingleThread(JobThreadContext* ctx, uint64_t max_time)
{
    uint64_t tstart = dmTime::GetMonotonicTime();
    while (!ctx->m_Work.Empty())
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);
        JobItem* item = 0;
        HJob hjob = SelectAndPopJob(ctx, tstart, 0, 0, &item);
        if (hjob == INVALID_JOB)
            return; // we had no valid job this frame

        ProcessOneJob(ctx, hjob);

        uint64_t tend = dmTime::GetMonotonicTime();
        if (max_time == 0 || (tend-tstart) > max_time)
        {
            break;
        }
    }
}

#if defined(DM_HAS_THREADS)
static void JobThread(void* _ctx)
{
    JobThreadContext* ctx = (JobThreadContext*)_ctx;
    while (true)
    {
        HJob hjob = 0;
        {
            DM_MUTEX_SCOPED_LOCK(ctx->m_Mutex);

            if (!ctx->m_Run)
                break;

            while(ctx->m_Work.Empty())
            {
                dmConditionVariable::Wait(ctx->m_WakeupCond, ctx->m_Mutex);
                if (!ctx->m_Run)
                    return;
            }

            uint64_t time = dmTime::GetMonotonicTime();
            JobItem* item = 0;
            hjob = SelectAndPopJob(ctx, time, 0, 0, &item);
            if (hjob == INVALID_JOB)
                continue;
        }

        {
            DM_PROFILE("JobThreadProcess");
            ProcessOneJob(ctx, hjob);
        }
    }
}
#endif

static void ProcessFinishedJobs(HJobContext context, jc::RingBuffer<HJob>& items)
{
    JobThreadContext* ctx = &context->m_ThreadContext;

    uint32_t size = items.Size();
    for(uint32_t i = 0; i < size; ++i)
    {
        HJob hjob = items[i];

        JobItem item;
        {
            DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);
            JobItem* _item = GetJobItem(ctx, hjob);

            if (!_item)
            {
                continue;
            }

            item = *_item;
            _item->m_Status = JOBSYSTEM_STATUS_CALLBACK;
        }

        Job& job = item.m_Job;
        if (job.m_Callback)
        {
            // Don't keep the lock here, as the jobs may use their own locks, and it may easily lead to a dead lock
            // (this is generally on the main thread which is less problematic, but still)
            job.m_Callback(context, hjob, item.m_Status, job.m_Context, job.m_Data, item.m_Result);
        }

        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_ThreadContext.m_Mutex);
        FreeJob(ctx, hjob);
    }
}

HJobContext JobSystemCreate(const JobSystemCreateParams* create_params)
{
    DM_MEMORY_SCOPE("Jobs");
    if (create_params == 0)
        return 0;

    JobContext* context = new JobContext();
#if defined(DM_HAS_THREADS)
    context->m_UpdateThreadKey = dmThread::AllocTls();
    dmThread::SetTlsValue(context->m_UpdateThreadKey, context);
#endif
    context->m_Initialized = 1;

    context->m_ThreadContext.m_Context = context;
    context->m_ThreadContext.m_Generation = 1;

#if defined(DM_HAS_THREADS)
    uint32_t thread_count = create_params->m_ThreadCount;
    context->m_ThreadContext.m_WaitingForProgress = false;
    context->m_UseThreads = thread_count > 0;
    if (context->m_UseThreads)
    {
        context->m_ThreadContext.m_Mutex = dmMutex::New();
        context->m_ThreadContext.m_WakeupCond = dmConditionVariable::New();
        context->m_ThreadContext.m_ProgressCond = dmConditionVariable::New();
        context->m_ThreadContext.m_Run = true;

        context->m_Threads.SetCapacity(thread_count);
        context->m_Threads.SetSize(thread_count);

        for (int i = 0; i < thread_count; ++i)
        {
            char name_buf[32];
            const char* thread_name_prefix = create_params->m_ThreadNamePrefix ? create_params->m_ThreadNamePrefix : "defoldjob";
            // According to doc for pthread_set_name: https://man7.org/linux/man-pages/man3/pthread_setname_np.3.html
            assert(strlen(thread_name_prefix) < 16-3); // account for "_00"

            dmSnPrintf(name_buf, sizeof(name_buf), "%s_%d", thread_name_prefix, i);
            context->m_Threads[i] = dmThread::New(JobThread, 0x80000, (void*)&context->m_ThreadContext, name_buf);
        }
    }
    else
    {
        context->m_ThreadContext.m_Mutex = 0;
        context->m_ThreadContext.m_WakeupCond = 0;
        context->m_ThreadContext.m_ProgressCond = 0;
        context->m_ThreadContext.m_Run = false;
    }
#else
    context->m_UseThreads = false;
#endif
    return context;
}

void JobSystemDestroy(HJobContext context)
{
    if (!context)
        return;

    dmAtomicDecrement32(&context->m_Initialized); // accept no more jobs

    CancelAllJobs(context);

#if defined(DM_HAS_THREADS)
    if (context->m_UseThreads)
    {
        {
            DM_MUTEX_SCOPED_LOCK(context->m_ThreadContext.m_Mutex);

            context->m_ThreadContext.m_Run = false;

            dmConditionVariable::Broadcast(context->m_ThreadContext.m_WakeupCond);
        }

        for (int i = 0; i < context->m_Threads.Size(); ++i)
        {
            dmThread::Join(context->m_Threads[i]);
        }

        dmConditionVariable::Delete(context->m_ThreadContext.m_WakeupCond);
        dmConditionVariable::Delete(context->m_ThreadContext.m_ProgressCond);
        dmMutex::Delete(context->m_ThreadContext.m_Mutex);
    }
    dmThread::FreeTls(context->m_UpdateThreadKey);
#endif // DM_HAS_THREADS

    delete context;
}


uint32_t JobSystemGetWorkerCount(HJobContext context)
{
#if defined(DM_HAS_THREADS)
    return context->m_Threads.Size();
#else
    return 0;
#endif
}

static bool IsUpdateThread(HJobContext context)
{
#if defined(DM_HAS_THREADS)
    if (dmThread::GetTlsValue(context->m_UpdateThreadKey) != context)
    {
        dmLogError("Job callbacks must run on the thread that created the job context.");
        return false;
    }

#endif
    return true;
}

void JobSystemDispatchCompleted(HJobContext context, FJobFilter filter, void* filter_context)
{
    if (!IsUpdateThread(context))
    {
        return;
    }

    JobThreadContext* ctx = &context->m_ThreadContext;
    jc::RingBuffer<HJob> items;
    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(ctx->m_Mutex);
        uint32_t count = ctx->m_Done.Size();
        items.SetCapacity(count);
        // Rotate the original batch once, preserving order in both queues.
        for (uint32_t i = 0; i < count; ++i)
        {
            HJob handle = ctx->m_Done.Pop();
            JobItem* item = GetJobItem(ctx, handle);
            if (item && filter(&item->m_Job, filter_context))
            {
                items.Push(handle);
            }
            else
            {
                ctx->m_Done.Push(handle);
            }
        }
    }
    ProcessFinishedJobs(context, items);
}

void JobSystemUpdate(HJobContext context, uint64_t time_limit)
{
    DM_PROFILE("JobThreadUpdate");
    if (!IsUpdateThread(context))
    {
        return;
    }

    if (!context->m_UseThreads)
    {
        UpdateSingleThread(&context->m_ThreadContext, time_limit);
    }

    // Lock for as little as possible, by copying the items to an array owned by this thread
    jc::RingBuffer<HJob> items;

    {
        DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_ThreadContext.m_Mutex);
        items.Swap(context->m_ThreadContext.m_Done);
    }

    // Now do the callbacks
    ProcessFinishedJobs(context, items);
}
static void DebugPrintJob(JobThreadContext* ctx, HJob hjob)
{
    uint32_t generation = ToGeneration(hjob);
    uint32_t index      = ToIndex(hjob);
    printf("    job: %p  (gen: %u, idx: %u)\n", (void*)(uintptr_t)hjob, index, generation);
}

void JobSystemDebugPrintJobs(HJobContext context)
{
    DM_MUTEX_OPTIONAL_SCOPED_LOCK(context->m_ThreadContext.m_Mutex);

    JobThreadContext* ctx = &context->m_ThreadContext;

    printf("JOBSYSTEM: %p\n", context);
    printf("  DONE: sz: %u\n", ctx->m_Done.Size());
    for (uint32_t i = 0; i < ctx->m_Done.Size(); ++i)
    {
        HJob hjob = ctx->m_Done[i];
        DebugPrintJob(ctx, hjob);
    }
    printf("  QUEUE: sz: %u\n", ctx->m_Work.Size());
    for (uint32_t i = 0; i < ctx->m_Work.Size(); ++i)
    {
        HJob hjob = ctx->m_Work[i];
        DebugPrintJob(ctx, hjob);
    }
}
