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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <dlib/align.h>
#include <dlib/profile.h>
#include <dlib/time.h>
#include <script.h>

#if defined(DM_BENCHMARK_GAMEOBJECT)
#include <ddf/ddf.h>
#include <ddf/ddf_math.h>
#include <dlib/message.h>
#include <gameobject/component.h>
#include <gameobject/gameobject.h>
#include <gameobject/gameobject_ddf.h>
#include <gameobject/gameobject_props_lua.h>
#include <gameobject/lua_ddf.h>
#include <gameobject/script.h>
#include <resource/resource.h>

extern "C" void dmExportedSymbols();
#endif

#if defined(DM_BENCHMARK_GUI)
#include <gui.h>
#include <script/lua_source_ddf.h>
#endif

namespace
{
    const int BATCH_SIZE = 32;
    const int SAMPLE_COUNT = 9;
    const int ALLOCATION_ITERATIONS = 32768;
    const uint64_t SAMPLE_DURATION_US = 25000;
    const char* g_Filter = 0;
    int g_MeasuredCases = 0;

    static bool MatchesFilter(const char* label)
    {
        return !g_Filter || strstr(label, g_Filter) != 0;
    }

    struct AllocationCounter
    {
        lua_Alloc m_Allocator;
        void*     m_UserData;
        uint32_t  m_Allocations;
    };

    static void Require(bool condition, const char* message)
    {
        if (!condition)
        {
            fprintf(stderr, "%s\n", message);
            abort();
        }
    }

    static void CheckLuaStatus(lua_State* L, int status)
    {
        if (status != 0)
        {
            const char* message = lua_tostring(L, -1);
            fprintf(stderr, "Lua error %d: %s\n", status, message ? message : "non-string error");
            abort();
        }
    }

    static void* CountAllocations(void* userdata, void* ptr, size_t old_size, size_t new_size)
    {
        AllocationCounter* counter = (AllocationCounter*)userdata;
        counter->m_Allocations += (ptr == 0 && new_size != 0);
        return counter->m_Allocator(counter->m_UserData, ptr, old_size, new_size);
    }

    static int CompareSamples(const void* a, const void* b)
    {
        double lhs = *(const double*)a;
        double rhs = *(const double*)b;
        return (lhs > rhs) - (lhs < rhs);
    }

    template <typename Fixture>
    static uint64_t TimeBatch(const Fixture& fixture, void (*run)(const Fixture&, int), int iterations)
    {
        uint64_t start = dmTime::GetMonotonicTime();
        run(fixture, iterations);
        return dmTime::GetMonotonicTime() - start;
    }

    enum BatchMode
    {
        CALIBRATED_BATCH,
        FIXED_BATCH_AFTER_GC
    };

    template <typename Fixture>
    static void Measure(const char* label, const Fixture& fixture, void (*run)(const Fixture&, int),
                        int initial_iterations = ALLOCATION_ITERATIONS, BatchMode mode = CALIBRATED_BATCH)
    {
        if (!MatchesFilter(label))
        {
            return;
        }

        ++g_MeasuredCases;
        lua_State* L = fixture.m_L;
        int top = lua_gettop(L);
        lua_gc(L, LUA_GCCOLLECT, 0);

        // Warm the VM, then calibrate batches so timer resolution is negligible.
        run(fixture, initial_iterations);
        int iterations = initial_iterations;
        while (mode == CALIBRATED_BATCH && TimeBatch(fixture, run, iterations) < SAMPLE_DURATION_US && iterations < (1 << 26))
        {
            iterations *= 2;
        }

        double samples[SAMPLE_COUNT];
        for (int i = 0; i < SAMPLE_COUNT; ++i)
        {
            if (mode == FIXED_BATCH_AFTER_GC)
            {
                lua_gc(L, LUA_GCCOLLECT, 0);
            }

            samples[i] = 1000.0 * TimeBatch(fixture, run, iterations) / iterations;
        }

        qsort(samples, SAMPLE_COUNT, sizeof(samples[0]), CompareSamples);

        // Install the allocation counter after collecting the time samples.
        if (mode == FIXED_BATCH_AFTER_GC)
        {
            lua_gc(L, LUA_GCCOLLECT, 0);
        }

        AllocationCounter counter = {};
        counter.m_Allocator = lua_getallocf(L, &counter.m_UserData);
        lua_setallocf(L, CountAllocations, &counter);
        run(fixture, initial_iterations);
        lua_setallocf(L, counter.m_Allocator, counter.m_UserData);
        Require(lua_gettop(L) == top, "Benchmark left an unbalanced Lua stack.");

        printf("%-36s %8.2f ns  [%7.2f, %7.2f]  %7.3f alloc/op\n", label,
               samples[SAMPLE_COUNT / 2], samples[0], samples[SAMPLE_COUNT - 1],
               (double)counter.m_Allocations / initial_iterations);
    }

    static void PushChunkResult(lua_State* L, const char* source)
    {
        CheckLuaStatus(L, luaL_loadbuffer(L, source, strlen(source), "@benchmark_lua_calls.lua"));
        CheckLuaStatus(L, lua_pcall(L, 0, 1, 0));
    }

    static int Noop(lua_State*)
    {
        return 0;
    }

    static int NumberUnchecked(lua_State* L)
    {
        lua_pushnumber(L, lua_tonumber(L, 1));
        return 1;
    }

    static int NumberChecked(lua_State* L)
    {
        lua_pushnumber(L, luaL_checknumber(L, 1));
        return 1;
    }

    static int SumBatch(lua_State* L)
    {
        lua_Number first = luaL_checknumber(L, 1);
        lua_Number sum = 0;
        for (int i = 0; i < BATCH_SIZE; ++i)
        {
            sum += first + i;
        }

        lua_pushnumber(L, sum);
        return 1;
    }

    static int DotKnownVector3(lua_State* L)
    {
        // The benchmark supplies two vector3 values created before the loop.
        const dmVMath::Vector3* a = (const dmVMath::Vector3*)lua_touserdata(L, 1);
        const dmVMath::Vector3* b = (const dmVMath::Vector3*)lua_touserdata(L, 2);
        lua_pushnumber(L, dmVMath::Dot(*a, *b));
        return 1;
    }

    static int HasUserType(lua_State* L)
    {
        lua_pushboolean(L, dmScript::GetUserType(L, 1) != 0);
        return 1;
    }

    static int MeasureTableSize(lua_State* L)
    {
        lua_pushinteger(L, dmScript::CheckTableSize(L, 1));
        return 1;
    }

    static int SerializeTable(lua_State* L)
    {
        char DM_ALIGNED(16) buffer[512];
        lua_pushinteger(L, dmScript::CheckTable(L, buffer, sizeof(buffer), 1));
        return 1;
    }

#if defined(DM_BENCHMARK_GAMEOBJECT)
    static int ReadPropertyValue(lua_State* L)
    {
        dmGameObject::PropertyVar value;
        lua_pushboolean(L, dmGameObject::LuaToVar(L, 1, value) == dmGameObject::PROPERTY_RESULT_OK);
        return 1;
    }

#endif

    struct LuaLoop
    {
        lua_State* m_L;
        int        m_Ref;
        int        m_Stride;
        int        m_ValuePerItem;
        bool       m_ReturnsVector;
    };

    static void RunLuaLoop(const LuaLoop& loop, int iterations)
    {
        lua_State* L = loop.m_L;
        lua_rawgeti(L, LUA_REGISTRYINDEX, loop.m_Ref);
        lua_pushinteger(L, iterations);
        lua_pushinteger(L, loop.m_Stride);
        CheckLuaStatus(L, lua_pcall(L, 2, 2, 0));
        lua_Number count = iterations;
        lua_Number expected = loop.m_ValuePerItem ? count * loop.m_ValuePerItem : count * (count + 1) / 2;
        Require(lua_tonumber(L, -2) == expected, "Unexpected Lua loop sum.");
        if (loop.m_ReturnsVector)
        {
            dmVMath::Vector3* vector = dmScript::ToVector3(L, -1);
            Require(vector && vector->getX() == (float)iterations && vector->getY() == 2 && vector->getZ() == 3, "Unexpected vector3 result.");
        }

        lua_pop(L, 2);
    }

    static void MeasureLuaLoop(lua_State* L, const char* label, const char* setup, const char* body,
                               int stride = 1, int value_per_item = 0, bool returns_vector = false)
    {
        if (!MatchesFilter(label))
        {
            return;
        }

        char source[512];
        // Each case gets its own bytecode and traces, including the local and module lookup pair.
        snprintf(source, sizeof(source),
                 "return function(n, stride)\n"
                 "  local sum, last = 0, nil\n"
                 "  %s\n"
                 "  for i = 1, n, stride do %s end\n"
                 "  return sum, last\n"
                 "end", setup, body);
        PushChunkResult(L, source);
        LuaLoop loop = { L, luaL_ref(L, LUA_REGISTRYINDEX), stride, value_per_item, returns_vector };
        Measure(label, loop, RunLuaLoop);
        luaL_unref(L, LUA_REGISTRYINDEX, loop.m_Ref);
    }

    struct OperatorLoop
    {
        lua_State* m_L;
        int        m_FunctionIndex;
    };

    static void RunOperatorLoop(const OperatorLoop& loop, int iterations)
    {
        lua_State* L = loop.m_L;
        lua_pushvalue(L, loop.m_FunctionIndex);
        lua_pushinteger(L, iterations);
        CheckLuaStatus(L, lua_pcall(L, 1, 0, 0));
    }

    static void MeasureOperatorLoop(lua_State* L, const char* label, const char* source, int initial_iterations, BatchMode mode = CALIBRATED_BATCH)
    {
        // Loading the chunk also runs its setup, including large table round trips.
        if (!MatchesFilter(label))
        {
            return;
        }

        PushChunkResult(L, source);
        OperatorLoop loop = { L, lua_gettop(L) };
        Measure(label, loop, RunOperatorLoop, initial_iterations, mode);
        lua_pop(L, 1);
    }

    static void MeasureOperator(lua_State* L, const char* label, const char* setup, const char* expression, const char* expected_setup,
                                int initial_iterations = ALLOCATION_ITERATIONS)
    {
        char source[512];
        snprintf(source, sizeof(source),
                 "%s\n"
                 "return function(n)\n"
                 "  %s\n"
                 "  local result\n"
                 "  for i = 1, n do result = %s end\n"
                 "  assert(result == expected, 'Unexpected result for %s')\n"
                 "end", expected_setup, setup, expression, label);
        MeasureOperatorLoop(L, label, source, initial_iterations);
    }

    static void MeasureChangingSerialization(lua_State* L, const char* label, const char* setup, int initial_iterations)
    {
        char source[1024];
        // Keep values unique across batches. Verify the round trip in the warmup so decoding
        // contributes no allocations to the measurement, including for large payloads.
        snprintf(source, sizeof(source),
                 "%s\n"
                 "local serialize, offset = sys.serialize, 0\n"
                 "local size = #serialize(t)\n"
                 "return function(n)\n"
                 "  local start, bytes = offset, nil\n"
                 "  for i = 1, n do\n"
                 "    t[1] = start + i\n"
                 "    bytes = serialize(t)\n"
                 "  end\n"
                 "  offset = start + n\n"
                 "  assert(#bytes == size)\n"
                 "  if start == 0 then\n"
                 "    local copy = sys.deserialize(bytes)\n"
                 "    for k, v in pairs(t) do assert(copy[k] == v) end\n"
                 "  end\n"
                 "end", setup);
        MeasureOperatorLoop(L, label, source, initial_iterations);
    }

    static void MeasureSerializationAfterLargeSave(lua_State* L, const char* label, const char* setup)
    {
        char source[512];
        snprintf(source, sizeof(source),
                 "local t, large = {}, {string.rep('x', 513 * 1024)}\n"
                 "for i = 1, 256 do t[i] = i end\n"
                 "local payload = t\n"
                 "%s\n"
                 "local serialize = sys.serialize\n"
                 "return function(n)\n"
                 "  serialize(large)\n"
                 "  for i = 1, n do\n"
                 "    t[1] = t[1] + 1\n"
                 "    serialize(payload)\n"
                 "  end\n"
                 "end", setup);
        MeasureOperatorLoop(L, label, source, 160, FIXED_BATCH_AFTER_GC);
    }

    static void MeasureDeserialization(lua_State* L, const char* label, const char* setup, const char* check)
    {
        char source[768];
        snprintf(source, sizeof(source),
                 "%s\n"
                 "local bytes, decode = sys.serialize(t), sys.deserialize\n"
                 "return function(n)\n"
                 "  local copy\n"
                 "  for i = 1, n do copy = decode(bytes) end\n"
                 "  assert(%s)\n"
                 "end", setup, check);
        MeasureOperatorLoop(L, label, source, 4096);
    }

#if defined(DM_BENCHMARK_GAMEOBJECT)
    static bool DispatchInputAction(dmGameObject::HCollection collection, const dmGameObject::InputAction* action)
    {
        // Consuming an action clears it in place.
        dmGameObject::InputAction copy = *action;
        return dmGameObject::DispatchInput(collection, &copy, 1) == dmGameObject::UPDATE_RESULT_OK && copy.m_Consumed;
    }

#endif

#if defined(DM_BENCHMARK_GUI)
    static bool DispatchInputAction(dmGui::HScene scene, const dmGameObject::InputAction* action)
    {
        bool consumed = false;
        return dmGui::DispatchInput(scene, action, 1, &consumed) == dmGui::RESULT_OK && consumed;
    }

#endif

#if defined(DM_BENCHMARK_GAMEOBJECT) || defined(DM_BENCHMARK_GUI)
    template <typename Target>
    struct InputLoop
    {
        lua_State*                       m_L;
        Target                           m_Target;
        const dmGameObject::InputAction* m_Action;
    };

    template <typename Target>
    static void RunInputLoop(const InputLoop<Target>& loop, int iterations)
    {
        for (int i = 0; i < iterations; ++i)
        {
            Require(DispatchInputAction(loop.m_Target, loop.m_Action), "Input callback did not consume the expected action.");
        }
    }

    template <typename Target>
    static void MeasureInput(lua_State* L, Target target, const char* keyboard, const char* touch, const char* gamepad)
    {
        if (MatchesFilter(keyboard))
        {
            dmGameObject::InputAction action;
            action.m_ActionId = dmHashString64("bench_keyboard");
            action.m_Source = dmHID::INPUT_SOURCE_KEYBOARD;
            action.m_Value = 1;
            action.m_Pressed = 1;
            InputLoop<Target> loop = { L, target, &action };
            Measure(keyboard, loop, RunInputLoop<Target>, 8192);
        }

        if (MatchesFilter(touch))
        {
            dmGameObject::InputAction action;
            action.m_ActionId = dmHashString64("bench_touch");
            action.m_Source = dmHID::INPUT_SOURCE_TOUCH;
            action.m_PositionSet = 1;
            action.m_Count = 4;
            for (int i = 0; i < action.m_Count; ++i)
            {
                action.m_Touch[i].m_Id = i + 1;
                action.m_Touch[i].m_ScreenDY = -(i + 1);
            }

            InputLoop<Target> loop = { L, target, &action };
            Measure(touch, loop, RunInputLoop<Target>, 2048);
        }

        if (MatchesFilter(gamepad))
        {
            dmGameObject::InputAction action;
            action.m_ActionId = dmHashString64("bench_gamepad");
            action.m_Source = dmHID::INPUT_SOURCE_GAMEPAD;
            action.m_IsGamepad = 1;
            action.m_HasGamepadPacket = 1;
            action.m_GamepadPacket.m_Axis[0] = 0.5f;
            action.m_GamepadPacket.m_Axis[dmHID::MAX_GAMEPAD_AXIS_COUNT - 1] = -0.25f;
            action.m_GamepadPacket.m_Buttons[0] = 2;
            action.m_GamepadPacket.m_Hat[dmHID::MAX_GAMEPAD_HAT_COUNT - 1] = 4;
            InputLoop<Target> loop = { L, target, &action };
            Measure(gamepad, loop, RunInputLoop<Target>, 4096);
        }
    }

#endif

#if defined(DM_BENCHMARK_GAMEOBJECT)
    static void RunMessageLoop(const OperatorLoop& loop, int iterations)
    {
        dmGameObject::HInstance instance = dmGameObject::GetInstanceFromLua(loop.m_L);
        dmMessage::HSocket socket = dmGameObject::GetMessageSocket(dmGameObject::GetCollection(instance));
        // Include queue consumption in both timings and keep the number of live messages bounded.
        while (iterations > 0)
        {
            int batch = iterations < 128 ? iterations : 128;
            RunOperatorLoop(loop, batch);
            Require(dmMessage::Consume(socket) == (uint32_t)batch, "Expected one queued message per call.");
            iterations -= batch;
        }
    }

    static void MeasureMessageLoop(lua_State* L, const char* label, const char* setup, const char* call)
    {
        if (!MatchesFilter(label))
        {
            return;
        }

        char source[512];
        snprintf(source, sizeof(source), "%s\nreturn function(n) for i = 1, n do %s end end", setup, call);
        PushChunkResult(L, source);
        OperatorLoop loop = { L, lua_gettop(L) };
        Measure(label, loop, RunMessageLoop);
        lua_pop(L, 1);
    }

    static void MeasurePost(lua_State* L, const char* label, const char* message, const dmDDF::Descriptor* descriptor,
                            const char* fields, const char* call)
    {
        if (!MatchesFilter(label))
        {
            return;
        }

        Require(dmDDF::GetDescriptorFromHash(dmHashString64(message)) == descriptor, "Unexpected benchmark message descriptor.");
        char setup[256];
        snprintf(setup, sizeof(setup), "local f, target, id, t = msg.post, msg.url('object'), hash('%s'), %s", message, fields);
        MeasureMessageLoop(L, label, setup, call);
    }

    static int ClearBenchmarkAnimations(lua_State* L)
    {
        dmGameObject::HInstance instance = dmGameObject::GetInstanceFromLua(L);
        dmGameObject::CancelAnimations(dmGameObject::GetCollection(instance), instance);
        return 0;
    }

    struct SenderURLLoop
    {
        lua_State*     m_L;
        dmMessage::URL m_Expected;
    };

    static void RunSenderURLLoop(const SenderURLLoop& loop, int iterations)
    {
        for (int i = 0; i < iterations; ++i)
        {
            dmMessage::URL sender;
            Require(dmScript::GetURL(loop.m_L, &sender) && sender.m_Socket == loop.m_Expected.m_Socket &&
                    sender.m_Path == loop.m_Expected.m_Path && sender.m_Fragment == loop.m_Expected.m_Fragment,
                    "Incorrect sender URL.");
        }
    }

    static void MeasureSenderURL(lua_State* L)
    {
        const char* label = "sender URL (built-in getter)";
        if (!MatchesFilter(label))
        {
            return;
        }

        SenderURLLoop loop = {};
        loop.m_L = L;
        Require(dmScript::GetURL(L, &loop.m_Expected), "Missing script URL.");
        Measure(label, loop, RunSenderURLLoop);
    }

    static int MeasureGameObjectCalls(lua_State* L)
    {
        MeasureSenderURL(L);
        const char* url = "local target = msg.url('object'); local expected = true";
        const char* relative = "local target = 'object'; local expected = true";
        MeasureOperator(L, "go.exists (URL)", "local f = go.exists", "f(target)", url);
        MeasureOperator(L, "go.exists (relative)", "local f = go.exists", "f(target)", relative);
        const char* path_and_fragment = "local target = 'object#script'; local expected = msg.url('object'); expected.fragment = hash('script')";
        MeasureOperator(L, "msg.url (relative path and fragment)", "local f = msg.url", "f(target)", path_and_fragment);

        const char* url_target = "local target, expected = msg.url('object'), nil";
        const char* relative_target = "local target, expected = 'object', nil";
        // Clear the animation immediately so each iteration starts with an empty animation world.
        const char* animate = "local f, p, playback, easing, clear = go.animate, hash('position.x'), go.PLAYBACK_ONCE_FORWARD, go.EASING_LINEAR, native.clear_animations";
        const char* start_and_clear = "f(target, p, playback, 1, easing, 1); clear()";
        MeasureOperator(L, "go.animate + clear (URL)", animate, start_and_clear, url_target);
        MeasureOperator(L, "go.animate + clear (relative)", animate, start_and_clear, relative_target);
        const char* cancel = "local f, p = go.cancel_animations, hash('position.x')";
        MeasureOperator(L, "go.cancel_animations (URL) [no active animations]", cancel, "f(target, p)", url_target);
        MeasureOperator(L, "go.cancel_animations (relative) [no active animations]", cancel, "f(target, p)", relative_target);
        MeasureMessageLoop(L, "go.set_parent (URLs)", "local f, child, parent = go.set_parent, msg.url('object'), msg.url('parent')", "f(child, parent)");
        MeasureMessageLoop(L, "go.set_parent (relative strings)", "local f, child, parent = go.set_parent, 'object', 'parent'", "f(child, parent)");
        MeasureMessageLoop(L, "go.set_parent (hashes)", "local f, child, parent = go.set_parent, hash('object'), hash('parent')", "f(child, parent)");
        MeasureMessageLoop(L, "go.set_parent (detach URL)", "local f, child = go.set_parent, msg.url('object')", "f(child)");

        const dmDDF::Descriptor* enable = dmGameObjectDDF::Enable::m_DDFDescriptor;
        MeasurePost(L, "msg.post (enable, omitted)", "enable", enable, "{}", "f(target, id)");
        MeasurePost(L, "msg.post (enable, string id)", "enable", enable, "{}", "f(target, 'enable')");
        MeasurePost(L, "msg.post (enable, empty table)", "enable", enable, "{}", "f(target, id, t)");
        const dmDDF::Descriptor* set_parent = dmGameObjectDDF::SetParent::m_DDFDescriptor;
        MeasurePost(L, "msg.post (set_parent, defaults)", "set_parent", set_parent, "nil", "f(target, id)");
        MeasurePost(L, "msg.post (set_parent, fields)", "set_parent", set_parent, "{keep_world_transform = 1}", "f(target, id, t)");
        MeasurePost(L, "msg.post (transform, fields)", "transform", dmMath::Transform::m_DDFDescriptor,
                    "{rotation = vmath.quat(), translation = vmath.vector3(), scale = vmath.vector3(1)}", "f(target, id, t)");
        MeasurePost(L, "msg.post (component, fields)", "component_desc", dmGameObjectDDF::ComponentDesc::m_DDFDescriptor,
                    "{id = 'sprite', component = 'foo', position = vmath.vector3(), rotation = vmath.quat(), properties = {}}", "f(target, id, t)");
        MeasurePost(L, "msg.post (custom, omitted)", "bench_custom", 0, "nil", "f(target, id)");
        return 0;
    }

    static void RunGameObjectBenchmarks(dmScript::HContext context)
    {
        dmExportedSymbols();
        dmDDF::RegisterAllTypes();
        dmResource::NewFactoryParams params;
        params.m_MaxResources = 8;
        dmResource::HFactory factory = dmResource::NewFactory(&params, ".");
        Require(factory != 0, "Could not create the benchmark resource factory.");
        dmGameObject::HRegister regist = dmGameObject::NewRegister();
        dmGameObject::Initialize(regist, context);

        dmHashTable64<void*> contexts;
        contexts.SetCapacity(4, 4);
        contexts.Put(dmHashString64("goc"), regist);
        contexts.Put(dmHashString64("scriptc"), context);
        Require(dmResource::RegisterTypes(factory, &contexts) == dmResource::RESULT_OK, "Could not register benchmark resources.");
        dmGameObject::ComponentTypeCreateCtx component_ctx = {};
        component_ctx.m_Register = regist;
        component_ctx.m_Script = context;
        component_ctx.m_Factory = factory;
        Require(dmGameObject::CreateRegisteredComponentTypes(&component_ctx) == dmGameObject::RESULT_OK, "Could not register benchmark components.");
        dmGameObject::SortComponentTypes(regist);

        // Run inside a real .script instance so URL resolution takes the same path as in a game.
        const char source[] = "on_input = benchmark_on_input\nfunction init(self) benchmark_go_calls() end";
        dmLuaDDF::LuaModule module = {};
        module.m_Source.m_Filename = "/bench.script";
        module.m_Source.m_Script.m_Data = (uint8_t*)source;
        module.m_Source.m_Script.m_Count = sizeof(source) - 1;
        dmArray<uint8_t> module_bytes;
        Require(dmDDF::SaveMessageToArray(&module, module.m_DDFDescriptor, module_bytes) == dmDDF::RESULT_OK, "Could not encode the benchmark script.");
        Require(dmResource::AddFile(factory, "/bench.scriptc", module_bytes.Size(), module_bytes.Begin()) == dmResource::RESULT_OK, "Could not add the benchmark script.");

        dmGameObjectDDF::ComponentDesc component = {};
        component.m_Id = "script";
        component.m_Component = "/bench.scriptc";
        component.m_Position = dmVMath::Point3(0.0f);
        component.m_Rotation = dmVMath::Quat::identity();
        component.m_Scale = dmVMath::Vector3(1.0f);
        dmGameObjectDDF::PrototypeDesc prototype = {};
        prototype.m_Components.m_Data = &component;
        prototype.m_Components.m_Count = 1;
        dmArray<uint8_t> prototype_bytes;
        Require(dmDDF::SaveMessageToArray(&prototype, prototype.m_DDFDescriptor, prototype_bytes) == dmDDF::RESULT_OK, "Could not encode the benchmark game object.");
        Require(dmResource::AddFile(factory, "/bench.goc", prototype_bytes.Size(), prototype_bytes.Begin()) == dmResource::RESULT_OK, "Could not add the benchmark game object.");

        lua_State* L = dmScript::GetLuaState(context);
        lua_register(L, "benchmark_go_calls", MeasureGameObjectCalls);
        dmGameObject::HCollection collection = dmGameObject::NewCollection("bench_go", factory, regist, 8, 0);
        Require(collection != 0, "Could not create the benchmark collection.");
        dmGameObject::HInstance instance = dmGameObject::New(collection, "/bench.goc");
        Require(instance != 0, "Could not create the benchmark game object.");
        Require(dmGameObject::SetIdentifier(collection, instance, "object") == dmGameObject::RESULT_OK, "Could not name the benchmark game object.");
        dmGameObject::HInstance parent = dmGameObject::New(collection, 0);
        Require(parent != 0, "Could not create the benchmark parent.");
        Require(dmGameObject::SetIdentifier(collection, parent, "parent") == dmGameObject::RESULT_OK, "Could not name the benchmark parent.");
        Require(dmGameObject::Init(collection), "Game object benchmark failed.");
        dmGameObject::AcquireInputFocus(collection, instance);
        MeasureInput(L, collection, "go on_input (keyboard)", "go on_input (four touches)", "go on_input (raw gamepad)");
        lua_pushnil(L);
        lua_setglobal(L, "benchmark_go_calls");
        dmGameObject::DeleteRegister(regist);
        dmResource::DeleteFactory(factory);
    }

#endif

#if defined(DM_BENCHMARK_GUI)
    static int MeasureGuiLoop(lua_State* L)
    {
        const char* label = luaL_checkstring(L, 1);
        if (!MatchesFilter(label))
        {
            return 0;
        }

        luaL_checktype(L, 2, LUA_TFUNCTION);
        if (lua_gettop(L) == 3)
        {
            // Seed only the selected case, outside the measured loop.
            CheckLuaStatus(L, lua_pcall(L, 0, 0, 0));
        }

        OperatorLoop loop = { L, 2 };
        Measure(label, loop, RunOperatorLoop);
        return 0;
    }

    static void RunGuiBenchmarks(dmScript::HContext context)
    {
        dmGui::NewContextParams context_params;
        context_params.m_ScriptContext = context;
        dmGui::HContext gui = dmGui::NewContext(&context_params);
        dmGui::NewSceneParams scene_params;
        scene_params.m_MaxNodes = 1;
        dmGui::HScene scene = dmGui::NewScene(gui, &scene_params);
        dmGui::HScript script = dmGui::NewScript(gui);
        dmGui::SetSceneScript(scene, script);

        const char source[] =
            "on_input = benchmark_on_input\n"
            "function init(self)\n"
            "  local node = gui.new_text_node(vmath.vector3(), 'bench')\n"
            "  local v3, v4 = vmath.vector3(1, 2, 3), vmath.vector4(1, 2, 3, 0.5)\n"
            "  local seed, preserved = vmath.vector4(0, 0, 0, 0.25), vmath.vector4(1, 2, 3, 0.25)\n"
            "  local function measure(label, set, get, value, expected)\n"
            "    benchmark_gui_loop(label, function(n)\n"
            "      for i = 1, n do set(node, value) end\n"
            "      assert(get(node) == expected, label)\n"
            "    end, function() set(node, seed) end)\n"
            "  end\n"
            "  measure('gui.set_position (vector3)', gui.set_position, gui.get_position, v3, v3)\n"
            "  measure('gui.set_scale (vector3)', gui.set_scale, gui.get_scale, v3, v3)\n"
            "  measure('gui.set_color (vector3)', gui.set_color, gui.get_color, v3, preserved)\n"
            "  measure('gui.set_outline (vector3)', gui.set_outline, gui.get_outline, v3, preserved)\n"
            "  measure('gui.set_shadow (vector3)', gui.set_shadow, gui.get_shadow, v3, preserved)\n"
            "  measure('gui.set_color (vector4)', gui.set_color, gui.get_color, v4, v4)\n"
            "  local get_visible, set_visible = gui.get_visible, gui.set_visible\n"
            "  benchmark_gui_loop('gui.get_visible', function(n)\n"
            "    local visible\n"
            "    for i = 1, n do visible = get_visible(node) end\n"
            "    assert(visible == true)\n"
            "  end, function() set_visible(node, true) end)\n"
            "  benchmark_gui_loop('gui.set_visible', function(n)\n"
            "    for i = 1, n do set_visible(node, i % 2 == 0) end\n"
            "    assert(get_visible(node) == (n % 2 == 0))\n"
            "  end)\n"
            "  local set, color = gui.set, hash('color')\n"
            "  local function measure_color(label, value, expected)\n"
            "    benchmark_gui_loop(label, function(n)\n"
            "      for i = 1, n do set(node, color, value) end\n"
            "      assert(gui.get_color(node) == expected, label)\n"
            "    end, function() gui.set_color(node, seed) end)\n"
            "  end\n"
            "  measure_color('gui.set color (vector3)', v3, preserved)\n"
            "  measure_color('gui.set color (vector4)', v4, v4)\n"
            "  local rotation, q = hash('rotation'), vmath.quat_rotation_z(0.5)\n"
            "  benchmark_gui_loop('gui.set rotation (quat)', function(n)\n"
            "    for i = 1, n do set(node, rotation, q) end\n"
            "    assert(gui.get_rotation(node) == q)\n"
            "  end)\n"
            "end";
        dmLuaDDF::LuaSource lua_source = {};
        lua_source.m_Filename = "/bench.gui_script";
        lua_source.m_Script.m_Data = (uint8_t*)source;
        lua_source.m_Script.m_Count = sizeof(source) - 1;
        lua_State* L = dmScript::GetLuaState(context);
        lua_register(L, "benchmark_gui_loop", MeasureGuiLoop);
        Require(dmGui::SetScript(script, &lua_source) == dmGui::RESULT_OK, "Could not load the GUI benchmark.");
        Require(dmGui::InitScene(scene) == dmGui::RESULT_OK, "GUI benchmark failed.");
        MeasureInput(L, scene, "gui on_input (keyboard)", "gui on_input (four touches)", "gui on_input (raw gamepad)");
        Require(dmGui::FinalScene(scene) == dmGui::RESULT_OK, "Could not finalize the GUI benchmark.");
        lua_pushnil(L);
        lua_setglobal(L, "benchmark_gui_loop");
        dmGui::DeleteScene(scene);
        dmGui::DeleteScript(script);
        dmGui::DeleteContext(gui, context);
    }

#endif

    static void MeasureLuaToNative(lua_State* L)
    {
        const luaL_Reg methods[] = {
            { "noop", Noop },
            { "unchecked", NumberUnchecked },
            { "checked", NumberChecked },
            { "sum_batch", SumBatch },
            { "dot_known_vector3", DotKnownVector3 },
            { "has_user_type", HasUserType },
            { "table_size", MeasureTableSize },
            { "serialize_table", SerializeTable },
#if defined(DM_BENCHMARK_GAMEOBJECT)
            {
                "read_property_value", ReadPropertyValue
            },
            { "clear_animations", ClearBenchmarkAnimations },
#endif
            {
                0, 0
            },
        };
        luaL_register(L, "native", methods);
        lua_pop(L, 1);

        puts("\nLua to C++ (per loop item)");
        MeasureLuaLoop(L, "Lua loop", "", "sum = sum + i");
        MeasureLuaLoop(L, "native no-op (local)", "local f = native.noop", "f(); sum = sum + i");
        MeasureLuaLoop(L, "number round trip (unchecked)", "local f = native.unchecked", "sum = sum + f(i)");
        MeasureLuaLoop(L, "number round trip (checked)", "local f = native.checked", "sum = sum + f(i)");
        MeasureLuaLoop(L, "number round trip (module lookup)", "", "sum = sum + native.checked(i)");
        MeasureLuaLoop(L, "sum in batches of 32", "local f = native.sum_batch", "sum = sum + f(i)", BATCH_SIZE);
        MeasureOperator(L, "user type (vector3)", "local f, v = native.has_user_type, vmath.vector3()", "f(v)", "local expected = true");
        MeasureOperator(L, "user type (number)", "local f = native.has_user_type", "f(42)", "local expected = false");
        MeasureLuaLoop(L, "dot control (known vector3 types)", "local f = native.dot_known_vector3; local a, b = vmath.vector3(1, 2, 3), vmath.vector3(4, 5, 6)",
                       "sum = sum + f(a, b)", 1, 32);
        MeasureLuaLoop(L, "vmath.dot (vector3)", "local f = vmath.dot; local a, b = vmath.vector3(1, 2, 3), vmath.vector3(4, 5, 6)",
                       "sum = sum + f(a, b)", 1, 32);
        MeasureLuaLoop(L, "vmath.dot (vector4)", "local f = vmath.dot; local a, b = vmath.vector4(1, 2, 3, 4), vmath.vector4(5, 6, 7, 8)",
                       "sum = sum + f(a, b)", 1, 70);
        MeasureLuaLoop(L, "vmath.length_sqr (quat)", "local f = vmath.length_sqr; local q = vmath.quat(1, 2, 3, 4)",
                       "sum = sum + f(q)", 1, 30);
        MeasureLuaLoop(L, "vmath.vector3 (three numbers)", "local f = vmath.vector3", "last = f(i, 2, 3); sum = sum + i", 1, 0, true);
        MeasureOperator(L, "vmath.vector4 (four numbers)", "local f = vmath.vector4", "f(1, 2, 3, 4)",
                        "local expected = vmath.vector4(); expected.x, expected.y, expected.z, expected.w = 1, 2, 3, 4");
        MeasureOperator(L, "vmath.quat (four numbers)", "local f = vmath.quat", "f(1, 2, 3, 4)",
                        "local expected = vmath.quat(); expected.x, expected.y, expected.z, expected.w = 1, 2, 3, 4");
        MeasureOperator(L, "vmath.quat_rotation_x", "local f = vmath.quat_rotation_x", "f(0.5)",
                        "local expected = vmath.quat_axis_angle(vmath.vector3(1, 0, 0), 0.5)");
        MeasureOperator(L, "vmath.quat_rotation_y", "local f = vmath.quat_rotation_y", "f(0.5)",
                        "local expected = vmath.quat_axis_angle(vmath.vector3(0, 1, 0), 0.5)");
        MeasureOperator(L, "vmath.quat_rotation_z", "local f = vmath.quat_rotation_z", "f(0.5)",
                        "local expected = vmath.quat_axis_angle(vmath.vector3(0, 0, 1), 0.5)");
        MeasureOperator(L, "vmath.conj", "local f, q = vmath.conj, vmath.quat(1, 2, 3, 4)", "f(q)",
                        "local expected = vmath.quat(-1, -2, -3, 4)");
        MeasureOperator(L, "vmath.matrix4_rotation_x", "local f = vmath.matrix4_rotation_x", "f(0)",
                        "local expected = vmath.matrix4()");
        MeasureOperator(L, "vmath.matrix4 (identity)", "local f = vmath.matrix4", "f()",
                        "local expected = vmath.matrix4_translation(vmath.vector3())");
        MeasureOperator(L, "vmath.cross (vector3)", "local f = vmath.cross; local a, b = vmath.vector3(1, 0, 0), vmath.vector3(0, 1, 0)",
                        "f(a, b)", "local expected = vmath.vector3(0, 0, 1)");
        MeasureOperator(L, "vmath.rotate", "local f = vmath.rotate; local q, v = vmath.quat(0, 0, 1, 0), vmath.vector3(1, 2, 3)",
                        "f(q, v)", "local expected = vmath.vector3(-1, -2, 3)");
        const char* translation = "local expected = vmath.matrix4(); expected.m03, expected.m13, expected.m23 = 1, 2, 3";
        MeasureOperator(L, "vmath.matrix4_translation (vector3)", "local f, v = vmath.matrix4_translation, vmath.vector3(1, 2, 3)",
                        "f(v)", translation);
        MeasureOperator(L, "vmath.matrix4_translation (vector4)", "local f, v = vmath.matrix4_translation, vmath.vector4(1, 2, 3, -1)",
                        "f(v)", translation);

        puts("\nVmath arithmetic (per expression)");
        MeasureOperator(L, "vector3 + vector3", "local a, b = vmath.vector3(1, 2, 3), vmath.vector3(4, 5, 6)",
                        "a + b", "local expected = vmath.vector3(5, 7, 9)");
        MeasureOperator(L, "vector4 + vector4", "local a, b = vmath.vector4(1, 2, 3, 4), vmath.vector4(5, 6, 7, 8)",
                        "a + b", "local expected = vmath.vector4(6, 8, 10, 12)");
        MeasureOperator(L, "quat * quat", "local a, b = vmath.quat(0, 0, 1, 0), vmath.quat()",
                        "a * b", "local expected = vmath.quat(0, 0, 1, 0)");
        MeasureOperator(L, "matrix4 * vector4", "local a, b = vmath.matrix4_translation(vmath.vector3(1, 2, 3)), vmath.vector4(1, 2, 3, 1)",
                        "a * b", "local expected = vmath.vector4(2, 4, 6, 1)");
        MeasureOperator(L, "matrix4 * matrix4", "local a, b = vmath.matrix4(), vmath.matrix4()",
                        "a * b", "local expected = vmath.matrix4()");
        MeasureOperator(L, "matrix4 * scalar", "local a = vmath.matrix4()", "a * 2",
                        "local expected = vmath.matrix4()\n"
                        "expected.m00, expected.m11, expected.m22, expected.m33 = 2, 2, 2, 2");
        MeasureOperator(L, "scalar * matrix4", "local a = vmath.matrix4()", "2 * a",
                        "local expected = vmath.matrix4()\n"
                        "expected.m00, expected.m11, expected.m22, expected.m33 = 2, 2, 2, 2");

        puts("\nLua value marshaling");
        dmMessage::HSocket socket;
        Require(dmMessage::NewSocket("bench", &socket) == dmMessage::RESULT_OK, "Could not create the benchmark socket.");
#if defined(DM_BENCHMARK_GAMEOBJECT)
        const char* read_property = "local f = native.read_property_value";
        MeasureOperator(L, "property value (number)", read_property, "f(value)", "local value, expected = 42, true");
        MeasureOperator(L, "property value (vector3)", read_property, "f(value)", "local value, expected = vmath.vector3(), true");
        MeasureOperator(L, "property value (matrix4)", read_property, "f(value)", "local value, expected = vmath.matrix4(), true");
        MeasureOperator(L, "property value (hash)", read_property, "f(value)", "local value, expected = hash('id'), true");
        MeasureOperator(L, "property value (URL)", read_property, "f(value)", "local value, expected = msg.url('bench:/object#script'), true");
#endif
        const char* userdata_table =
            "local payload = {vmath.vector3(1,2,3), vmath.vector4(1,2,3,4), vmath.quat(), vmath.matrix4(), hash('id'), msg.url('bench:/object#script')}\n"
            "local expected = native.table_size(payload)\n"
            "assert(native.serialize_table(payload) == expected)";
        MeasureOperator(L, "table size (userdata payload)", "local f = native.table_size", "f(payload)", userdata_table);
        MeasureOperator(L, "serialize table (userdata payload)", "local f = native.serialize_table", "f(payload)", userdata_table);
        MeasureOperator(L, "serialize table (numbers)", "local f = native.serialize_table", "f(payload)",
                        "local payload = {1, 2, 3, 4, 5, 6}; local expected = native.table_size(payload)");
        const char* serialize = "local f = sys.serialize";
        MeasureOperator(L, "sys.serialize (empty)", serialize, "f(t)",
                        "local t = {}; local expected = sys.serialize(t)");
        MeasureOperator(L, "sys.serialize (4 nested tables)", serialize, "f(t)",
                        "local t = {a = {b = {c = {d = 1}}}}; local expected = sys.serialize(t)");
        MeasureOperator(L, "sys.serialize (16 numeric keys)", serialize, "f(t)",
                        "local t = {}; for i = 1, 16 do t[i] = i end; local expected = sys.serialize(t)");
        MeasureChangingSerialization(L, "sys.serialize (16 keys, changing)", "local t = {}; for i = 1, 16 do t[i] = i end", ALLOCATION_ITERATIONS);
        // This array serializes to 4092 bytes, just under 4 KiB.
        MeasureChangingSerialization(L, "sys.serialize (255 numbers, changing)", "local t = {}; for i = 1, 255 do t[i] = i end", 2048);
        // Each sample starts after a full collection and serializes arrays of 256 to 511 numbers.
        MeasureOperatorLoop(L, "sys.serialize (growing array)",
                            "local t, serialize, warmup = {}, sys.serialize, true\n"
                            "for i = 1, 255 do t[i] = i end\n"
                            "return function(n)\n"
                            "  local bytes\n"
                            "  for i = 256, 255 + n do\n"
                            "    t[i] = i\n"
                            "    bytes = serialize(t)\n"
                            "  end\n"
                            "  if warmup then\n"
                            "    local copy = sys.deserialize(bytes)\n"
                            "    assert(#copy == #t and copy[#t] == #t)\n"
                            "    warmup = false\n"
                            "  end\n"
                            "  for i = 256, 255 + n do t[i] = nil end\n"
                            "end", 256, FIXED_BATCH_AFTER_GC);
        // A large save must not make the writer repeat the array prefix when a later string fits.
        MeasureSerializationAfterLargeSave(L, "sys.serialize (256 numbers after 513 KiB)", "");
        MeasureSerializationAfterLargeSave(L, "sys.serialize (256 numbers + 4 KiB after 513 KiB)", "t[257] = string.rep('y', 4096)");
        MeasureSerializationAfterLargeSave(L, "sys.serialize (nested 256 numbers + 4 KiB after 513 KiB)",
                                           "t[257] = string.rep('y', 4096)\npayload = {items = t}");
        // A single call per sample keeps the weak cache cold while excluding GC from the timing.
        MeasureOperatorLoop(L, "sys.serialize (nested 256 numbers after GC)",
                            "local t, serialize = {}, sys.serialize\n"
                            "for i = 1, 256 do t[i] = i end\n"
                            "local payload = {items = t}\n"
                            "return function()\n"
                            "  t[1] = t[1] + 1\n"
                            "  serialize(payload)\n"
                            "end", 1, FIXED_BATCH_AFTER_GC);
        // Grow one table by 512 KiB per call and serialize a smaller, unrelated table in between.
        MeasureOperatorLoop(L, "sys.serialize (interleaved appends)",
                            "local t = {string.rep('x', 256 * 1024)}\n"
                            "local chunk = string.rep('y', 512 * 1024)\n"
                            "local other = {string.rep('s', 8192)}\n"
                            "local serialize = sys.serialize\n"
                            "return function(n)\n"
                            "  for i = 2, n + 1 do\n"
                            "    t[i] = chunk\n"
                            "    serialize(t)\n"
                            "    serialize(other)\n"
                            "  end\n"
                            "  for i = 2, n + 1 do t[i] = nil end\n"
                            "end", 10, FIXED_BATCH_AFTER_GC);
        MeasureOperator(L, "sys.serialize (16 string keys)", serialize, "f(t)",
                        "local t = {}; for i = 1, 16 do t['k' .. i] = i end; local expected = sys.serialize(t)");
        MeasureOperator(L, "sys.serialize (16 hash keys)", serialize, "f(t)",
                        "local t = {}; for i = 1, 16 do t[hash('k' .. i)] = i end; local expected = sys.serialize(t)");
        MeasureOperator(L, "sys.serialize (mixed keys)", serialize, "f(t)",
                        "local t = {}; for i = 1, 5 do t[i], t['k' .. i], t[hash('k' .. i)] = i, i, i end; local expected = sys.serialize(t)");
        MeasureOperator(L, "sys.serialize (nested 256 KiB string)", serialize, "f(t)",
                        "local t = {{string.rep('x', 256*1024)}}; local expected = sys.serialize(t); assert(sys.deserialize(expected)[1][1] == t[1][1])", 8);
        MeasureOperator(L, "sys.serialize (nested 513 KiB string)", serialize, "f(t)",
                        "local t = {{string.rep('x', 513*1024)}}; local expected = sys.serialize(t); assert(sys.deserialize(expected)[1][1] == t[1][1])", 8);
        MeasureChangingSerialization(L, "sys.serialize (513 KiB, changing)", "local t = {0, string.rep('x', 513*1024)}", 8);
        MeasureOperator(L, "sys.serialize (32768 numbers)", serialize, "f(t)",
                        "local t = {}; for i = 1, 32768 do t[i] = i end; local expected = sys.serialize(t); assert(#expected > 512*1024)", 8);
        MeasureDeserialization(L, "sys.deserialize (empty)", "local t = {}", "next(copy) == nil");
        MeasureDeserialization(L, "sys.deserialize (8 nested arrays)", "local t = {42}; for i = 2, 8 do t = {t} end",
                               "copy[1][1][1][1][1][1][1][1] == 42");
        MeasureDeserialization(L, "sys.deserialize (16 named fields)", "local t = {}; for i = 1, 16 do t['k' .. i] = i end",
                               "copy.k1 == 1 and copy.k16 == 16");
        MeasureDeserialization(L, "sys.deserialize (16 hash keys)", "local t = {}; for i = 1, 16 do t[hash('k' .. i)] = i end",
                               "copy[hash('k1')] == 1 and copy[hash('k16')] == 16");
        MeasureDeserialization(L, "sys.deserialize (nested named fields)",
                               "local t = {}; for i = 1, 4 do local row = {}; t['row' .. i] = row; for j = 1, 8 do row['k' .. j] = i * j end end",
                               "copy.row1.k1 == 1 and copy.row4.k8 == 32");
        MeasureDeserialization(L, "sys.deserialize (dense array)", "local t = {}; for i = 1, 64 do t[i] = i end",
                               "#copy == 64 and copy[1] == 1 and copy[64] == 64");
        MeasureDeserialization(L, "sys.deserialize (mixed keys)", "local t = {}; for i = 1, 8 do t[i], t['k' .. i] = i, -i end",
                               "#copy == 8 and copy[8] == 8 and copy.k8 == -8");
        Require(dmMessage::DeleteSocket(socket) == dmMessage::RESULT_OK, "Could not delete the benchmark socket.");
    }

    struct HashLoop
    {
        static const int KEY_COUNT = 8;
        lua_State*       m_L;
        dmhash_t         m_Keys[KEY_COUNT];
    };

    static void RunHashLoop(const HashLoop& loop, int iterations)
    {
        for (int i = 0; i < iterations; ++i)
        {
            dmScript::PushHash(loop.m_L, loop.m_Keys[i % HashLoop::KEY_COUNT]);
            lua_pop(loop.m_L, 1);
        }
    }

    static void MeasurePushHash(lua_State* L)
    {
        const char* live = "PushHash (live IDs)";
        const char* released = "PushHash (released, held by Lua)";
        if (!MatchesFilter(live) && !MatchesFilter(released))
        {
            return;
        }

        HashLoop loop = {};
        loop.m_L = L;
        lua_createtable(L, HashLoop::KEY_COUNT, 0);
        for (int i = 0; i < HashLoop::KEY_COUNT; ++i)
        {
            loop.m_Keys[i] = 0x5010200000000000ULL + i;
            dmScript::PushHash(L, loop.m_Keys[i]);
            lua_rawseti(L, -2, i + 1);
        }

        Measure(live, loop, RunHashLoop);
        for (int i = 0; i < HashLoop::KEY_COUNT; ++i)
        {
            dmScript::ReleaseHash(L, loop.m_Keys[i]);
        }

        Measure(released, loop, RunHashLoop);
        lua_pop(L, 1);
    }

    struct NativeLoop
    {
        lua_State*                 m_L;
        int                        m_FunctionRef;
        int                        m_FunctionIndex;
        int                        m_SelfIndex;
        int                        m_HandlerRef;
        dmScript::LuaCallbackInfo* m_Callback;
    };

    static void PushRegistryCall(const NativeLoop& loop)
    {
        lua_rawgeti(loop.m_L, LUA_REGISTRYINDEX, loop.m_FunctionRef);
        lua_pushvalue(loop.m_L, loop.m_SelfIndex);
    }

    static void StackCall(const NativeLoop& loop)
    {
        lua_pushvalue(loop.m_L, loop.m_FunctionIndex);
        lua_pushvalue(loop.m_L, loop.m_SelfIndex);
        lua_call(loop.m_L, 1, 0);
    }

    static void RegistryCall(const NativeLoop& loop)
    {
        PushRegistryCall(loop);
        lua_call(loop.m_L, 1, 0);
    }

    static void ProtectedCall(const NativeLoop& loop)
    {
        PushRegistryCall(loop);
        CheckLuaStatus(loop.m_L, lua_pcall(loop.m_L, 1, 0, 0));
    }

    static void DefoldCall(const NativeLoop& loop)
    {
        PushRegistryCall(loop);
        Require(dmScript::PCall(loop.m_L, 1, 0) == 0, "dmScript::PCall failed.");
    }

    static int BenchmarkErrorHandler(lua_State*)
    {
        return 1;
    }

    template <bool REUSE_HANDLER>
    static void CallWithHandler(const NativeLoop& loop)
    {
        // Use PCall's stack layout and a stand-in handler to measure the successful call path.
        lua_State* L = loop.m_L;
        PushRegistryCall(loop);
        if (REUSE_HANDLER)
        {
            lua_rawgeti(L, LUA_REGISTRYINDEX, loop.m_HandlerRef);
        }
        else
        {
            lua_pushcfunction(L, BenchmarkErrorHandler);
        }

        int handler_index = lua_gettop(L) - 2;
        lua_insert(L, handler_index);
        int status = lua_pcall(L, 1, 0, handler_index);
        lua_remove(L, handler_index);
        CheckLuaStatus(L, status);
    }

    static void CallbackSetup(const NativeLoop& loop)
    {
        Require(dmScript::SetupCallback(loop.m_Callback), "Callback setup failed.");
        lua_pop(loop.m_L, 2);  // Discard the function and self that a call would consume.
        dmScript::TeardownCallback(loop.m_Callback);
    }

    static void CallbackCall(const NativeLoop& loop)
    {
        Require(dmScript::InvokeCallback(loop.m_Callback, 0, 0), "Callback invocation failed.");
    }

    static void PushTimerArgs(lua_State* L, void*)
    {
        lua_pushinteger(L, 1);
        lua_pushnumber(L, 0.016);
    }

    static void CallbackCallWithArgs(const NativeLoop& loop)
    {
        Require(dmScript::InvokeCallback(loop.m_Callback, PushTimerArgs, 0), "Callback invocation failed.");
    }

    template <void(*Call)(const NativeLoop&)>
    static void RunNativeLoop(const NativeLoop& loop, int iterations)
    {
        for (int i = 0; i < iterations; ++i)
        {
            Call(loop);
        }
    }

    static int InstanceContext(lua_State* L)
    {
        lua_pushinteger(L, *(int*)lua_touserdata(L, 1));
        return 1;
    }

    static int InstanceId(lua_State* L)
    {
        lua_pushinteger(L, 1);
        return 1;
    }

    static int InstanceValid(lua_State* L)
    {
        lua_pushboolean(L, 1);
        return 1;
    }

    static void MeasureNativeToLua(lua_State* L)
    {
        const luaL_Reg meta[] = {
            { dmScript::META_GET_INSTANCE_CONTEXT_TABLE_REF, InstanceContext },
            { dmScript::META_GET_UNIQUE_SCRIPT_ID, InstanceId },
            { dmScript::META_TABLE_IS_VALID, InstanceValid },
            { 0, 0 },
        };
        luaL_newmetatable(L, "benchmark_lua_calls.instance");
        luaL_register(L, 0, meta);
        lua_pop(L, 1);
        lua_newtable(L);
        int context_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        *(int*)lua_newuserdata(L, sizeof(int)) = context_ref;
        luaL_getmetatable(L, "benchmark_lua_calls.instance");
        lua_setmetatable(L, -2);
        int self_index = lua_gettop(L);

        PushChunkResult(L, "return function(self) end");
        int function_index = lua_gettop(L);
        lua_pushvalue(L, self_index);
        dmScript::SetInstance(L);
        dmScript::LuaCallbackInfo* callback = dmScript::CreateCallback(L, function_index);
        Require(dmScript::IsCallbackValid(callback), "Could not create a valid benchmark callback.");
        lua_pushnil(L);
        dmScript::SetInstance(L);

        lua_pushvalue(L, function_index);
        int function_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        lua_pushcfunction(L, BenchmarkErrorHandler);
        int handler_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        NativeLoop loop = { L, function_ref, function_index, self_index, handler_ref, callback };

        puts("\nC++ to Lua hash userdata");
        MeasurePushHash(L);
        puts("\nC++ to Lua (same empty function and self argument)");
        Measure("lua_call (stack copy)", loop, RunNativeLoop<StackCall>);
        Measure("lua_call (registry lookup)", loop, RunNativeLoop<RegistryCall>);
        Measure("lua_pcall (no handler)", loop, RunNativeLoop<ProtectedCall>);
        Measure("dmScript::PCall", loop, RunNativeLoop<DefoldCall>);
        Measure("lua_pcall (new handler)", loop, RunNativeLoop<CallWithHandler<false> >);
        Measure("lua_pcall (reused handler)", loop, RunNativeLoop<CallWithHandler<true> >);
        Measure("callback setup + teardown", loop, RunNativeLoop<CallbackSetup>);
        Measure("InvokeCallback (profiler idle)", loop, RunNativeLoop<CallbackCall>);
        Measure("InvokeCallback (self + 2 args)", loop, RunNativeLoop<CallbackCallWithArgs>);

        const char* proxy_setup = "proxy callback setup + teardown";
        const char* proxy_call = "proxy InvokeCallback (self only)";
        const char* proxy_args = "proxy InvokeCallback (self + 2 args)";
        if (MatchesFilter(proxy_setup) || MatchesFilter(proxy_call) || MatchesFilter(proxy_args))
        {
            lua_pushvalue(L, LUA_GLOBALSINDEX);
            PushChunkResult(L, "return setmetatable({}, { __index = _G, __newindex = _G })");
            lua_replace(L, LUA_GLOBALSINDEX);
            Measure(proxy_setup, loop, RunNativeLoop<CallbackSetup>);
            Measure(proxy_call, loop, RunNativeLoop<CallbackCall>);
            Measure(proxy_args, loop, RunNativeLoop<CallbackCallWithArgs>);
            lua_replace(L, LUA_GLOBALSINDEX);
        }

        const char* profile = "InvokeCallback (profile naming)";
        if (MatchesFilter(profile))
        {
            ProfileInitialize();
            Measure(profile, loop, RunNativeLoop<CallbackCall>);
            ProfileFinalize();
        }

        dmScript::GetInstance(L);
        Require(lua_isnil(L, -1), "Callback changed the current script instance.");
        lua_pop(L, 1);
        dmScript::DestroyCallback(callback);
        luaL_unref(L, LUA_REGISTRYINDEX, handler_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, function_ref);
        luaL_unref(L, LUA_REGISTRYINDEX, context_ref);
        lua_pop(L, 2);
    }

    static void ConfigureJit(lua_State* L, bool jit_off)
    {
        lua_getglobal(L, "jit");
        if (lua_istable(L, -1))
        {
            if (jit_off)
            {
                lua_getfield(L, -1, "off");
                CheckLuaStatus(L, lua_pcall(L, 0, 0, 0));
            }

            lua_getfield(L, -1, "version");
            lua_getfield(L, -2, "status");
            CheckLuaStatus(L, lua_pcall(L, 0, 1, 0));
            printf("%s (JIT %s)\n", lua_tostring(L, -2), lua_toboolean(L, -1) ? "on" : "off");
            lua_pop(L, 2);
        }
        else
        {
            printf("%s\n", LUA_VERSION);
        }

        lua_pop(L, 1);
    }

}

int main(int argc, char** argv)
{
    bool jit_off = false;
    for (int i = 1; i < argc; ++i)
    {
        if (strcmp(argv[i], "--jit-off") == 0)
        {
            jit_off = true;
        }
        else if (strcmp(argv[i], "--filter") == 0 && i + 1 < argc)
        {
            g_Filter = argv[++i];
        }
        else
        {
            fprintf(stderr, "Usage: benchmark_lua_calls [--jit-off] [--filter substring]\n");
            return 1;
        }
    }

    dmScript::ContextParams params = {};
    dmScript::HContext context = dmScript::NewContext(params);
    dmScript::Initialize(context);
    lua_State* L = dmScript::GetLuaState(context);
    ConfigureJit(L, jit_off);
    printf("Median and range of %d samples in ns/op. Timings include GC.\n", SAMPLE_COUNT);
    puts("Allocation counts show fresh Lua blocks per operation in a separate pass.");
    puts("The profile naming case uses the profiler core with zero listeners.");
    MeasureLuaToNative(L);
    MeasureNativeToLua(L);
#if defined(DM_BENCHMARK_GAMEOBJECT) || defined(DM_BENCHMARK_GUI)
    PushChunkResult(L, "local keyboard, touch, gamepad = hash('bench_keyboard'), hash('bench_touch'), hash('bench_gamepad')\n"
                    "return function(self, id, action)\n"
                    "  if id == keyboard then return action.pressed and action.value == 1 end\n"
                    "  if id == touch then\n"
                    "    local touches = action.touch\n"
                    "    return touches and #touches == 4 and touches[4].id == 4 and touches[4].screen_dy == -4\n"
                    "  end\n"
                    "  if id ~= gamepad then return false end\n"
                    "  local axes, buttons, hats = action.gamepad_axis, action.gamepad_buttons, action.gamepad_hats\n"
                    "  return axes and buttons and hats and #axes == 32 and axes[1] == 0.5 and axes[32] == -0.25 and\n"
                    "    #buttons == 32 and buttons[2] == 1 and buttons[32] == 0 and #hats == 4 and hats[4] == 4\n"
                    "end");
    lua_setglobal(L, "benchmark_on_input");
#endif
#if defined(DM_BENCHMARK_GAMEOBJECT)
    RunGameObjectBenchmarks(context);
#endif
#if defined(DM_BENCHMARK_GUI)
    RunGuiBenchmarks(context);
#endif
    dmScript::Finalize(context);
    dmScript::DeleteContext(context);
    if (g_MeasuredCases == 0)
    {
        fprintf(stderr, "No benchmark matched '%s'.\n", g_Filter);
        return 1;
    }

    return 0;
}
