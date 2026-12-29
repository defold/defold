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

#include <new>
#include <algorithm>
#include <stdio.h>
#include <dlib/dstrings.h>
#include <dlib/log.h>
#include <dlib/memory.h>
#include <dlib/hashtable.h>
#include <dlib/message.h>
#include <dlib/hash.h>
#include <dlib/array.h>
#include <dlib/index_pool.h>
#include <dlib/profile.h>
#include <dlib/math.h>
#include <dlib/vmath.h>
#include <dlib/mutex.h>
#include <ddf/ddf.h>
#include <input/input.h>
#include "gameobject.h"
#include "gameobject_script.h"
#include "gameobject_private.h"
#include "gameobject_props.h"
#include "gameobject_props_lua.h"
#include "gameobject_props_ddf.h"

#include "gameobject/gameobject_ddf.h"

#include <dmsdk/dlib/vmath.h>
#include <dmsdk/resource/resource.h>

#include <dmsdk/dlib/vmath.h>
#include <dmsdk/resource/resource.hpp>

DM_PROPERTY_GROUP(rmtp_GameObject, "Gameobjects", 0);

DM_PROPERTY_U32(rmtp_GOInstances, 0, PROFILE_PROPERTY_FRAME_RESET, "# alive go instances / frame", &rmtp_GameObject);
DM_PROPERTY_U32(rmtp_GODeleted, 0, PROFILE_PROPERTY_FRAME_RESET, "# deleted instances / frame", &rmtp_GameObject);

namespace dmGameObject
{
    DM_STATIC_ASSERT(sizeof(InputAction) == 464, Invalid_Struct_Size); // to avoid it accidentally growing

    const char* COLLECTION_MAX_INSTANCES_KEY = "collection.max_instances";
    const char* COLLECTION_MAX_INPUT_STACK_ENTRIES_KEY = "collection.max_input_stack_entries";
    const dmhash_t UNNAMED_IDENTIFIER = dmHashBuffer64("__unnamed__", strlen("__unnamed__"));
    const dmhash_t GAME_OBJECT_EXT = dmHashString64("goc");
#define ID_SEPARATOR_CHAR "/"
    const char* ID_SEPARATOR = ID_SEPARATOR_CHAR;
    const uint32_t MAX_DISPATCH_ITERATION_COUNT = 10;

    static Prototype EMPTY_PROTOTYPE;

    const uint16_t INVALID_COLLECTION_INDEX = 0xffff;
    const uint32_t MAX_COLLECTION_COUNT = 1U << 12;
    const uint32_t MAX_INSTANCE_COUNT = 1U << 20;

    const uint32_t INSTANCE_INDEX_BITS = 20;
    const uint32_t COLLECTION_INDEX_BITS = 12;
    const uint32_t COLLECTION_INDEX_SHIFT = INSTANCE_INDEX_BITS;
    const uint32_t INSTANCE_GENERATION_SHIFT = INSTANCE_INDEX_BITS + COLLECTION_INDEX_BITS;
    const uint64_t INSTANCE_INDEX_MASK = (1ULL << INSTANCE_INDEX_BITS) - 1;
    const uint64_t COLLECTION_INDEX_MASK = (1ULL << COLLECTION_INDEX_BITS) - 1;

    static HRegister g_Register = 0;

    const char* GetResultLiteral(Result result)
    {
    #define GAMEOBJECT_RESULT_TO_STR_CASE(x) case x: return #x;
        switch (result)
        {
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_OK);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_OUT_OF_RESOURCES);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_ALREADY_REGISTERED);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_IDENTIFIER_IN_USE);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_IDENTIFIER_ALREADY_SET);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_COMPONENT_NOT_FOUND);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_MAXIMUM_HIEARCHICAL_DEPTH);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_INVALID_OPERATION);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_RESOURCE_TYPE_NOT_FOUND);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_BUFFER_OVERFLOW);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_IDENTIFIER_INVALID);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_RESOURCE_ERROR);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_CHILD_NOT_FOUND);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_INVALID_PROPERTIES);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_UNABLE_TO_CREATE_COMPONENTS);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_UNABLE_TO_INIT_INSTANCE);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_INVALID_INSTANCE);
            GAMEOBJECT_RESULT_TO_STR_CASE(RESULT_UNKNOWN_ERROR);
        }
        return "<unknown dmGameObject::Result>";
    #undef GAMEOBJECT_RESULT_TO_STR_CASE
    }

    static uint16_t GetCollectionIndex(HCollection collection)
    {
        return (uint16_t)(collection & 0xffff);
    }

    static uint16_t GetCollectionGeneration(HCollection collection)
    {
        return (uint16_t)(collection >> 16);
    }

    static HCollection MakeCollectionHandle(uint16_t index, uint16_t generation)
    {
        return ((uint32_t)generation << 16) | index;
    }

    static HGameObject MakeInstanceHandle(uint32_t collection_index, uint32_t instance_index, uint32_t generation)
    {
        return ((uint64_t)generation << INSTANCE_GENERATION_SHIFT) |
               ((uint64_t)collection_index << COLLECTION_INDEX_SHIFT) |
               instance_index;
    }

    static uint32_t GetInstanceIndex(HGameObject instance)
    {
        return (uint32_t)(instance & INSTANCE_INDEX_MASK);
    }

    static uint16_t GetInstanceCollectionIndex(HGameObject instance)
    {
        return (uint16_t)((instance >> COLLECTION_INDEX_SHIFT) & COLLECTION_INDEX_MASK);
    }

    uint32_t GetInstanceGeneration(HGameObject instance)
    {
        return (uint32_t)(instance >> INSTANCE_GENERATION_SHIFT);
    }

    uint32_t GetGeneration(HGameObject instance)
    {
        return GetInstanceGeneration(instance);
    }

    static uint32_t AllocateInstanceGeneration(Collection* collection)
    {
        uint16_t collection_index = GetCollectionIndex(collection->m_HCollection);
        assert(collection_index < g_Register->m_CollectionRegistry.Size());
        CollectionRegistrySlot& slot = g_Register->m_CollectionRegistry[collection_index];
        assert(slot.m_Collection == collection);
        slot.m_InstanceGeneration = WrapIncrementU32(slot.m_InstanceGeneration);
        return slot.m_InstanceGeneration;
    }

    static void GrowCollectionRegistry()
    {
        uint32_t old_size = g_Register->m_CollectionRegistry.Size();
        uint32_t new_size = dmMath::Min(MAX_COLLECTION_COUNT, dmMath::Max(16U, old_size * 2));
        if (new_size == old_size)
            return;

        g_Register->m_CollectionRegistry.EnsureSize(new_size);
        for (uint32_t i = new_size; i-- > old_size;)
        {
            CollectionRegistrySlot& slot = g_Register->m_CollectionRegistry[i];
            slot.m_Collection = 0;
            slot.m_InstanceGeneration = 0;
            slot.m_Generation = 0;
            slot.m_NextFree = g_Register->m_FirstFreeCollection;
            g_Register->m_FirstFreeCollection = (uint16_t)i;
        }
    }

    static HCollection RegisterCollection(Collection* collection)
    {
        DM_MUTEX_SCOPED_LOCK(g_Register->m_Mutex);

        if (g_Register->m_FirstFreeCollection == INVALID_COLLECTION_INDEX)
            GrowCollectionRegistry();
        if (g_Register->m_FirstFreeCollection == INVALID_COLLECTION_INDEX)
            return 0;

        uint16_t index = g_Register->m_FirstFreeCollection;
        CollectionRegistrySlot& slot = g_Register->m_CollectionRegistry[index];
        g_Register->m_FirstFreeCollection = slot.m_NextFree;
        slot.m_NextFree = INVALID_COLLECTION_INDEX;
        slot.m_Collection = collection;
        slot.m_Generation = WrapIncrementU16(slot.m_Generation);
        return MakeCollectionHandle(index, slot.m_Generation);
    }

    static void UnregisterCollection(HCollection collection)
    {
        if (collection == 0)
            return;

        DM_MUTEX_SCOPED_LOCK(g_Register->m_Mutex);
        uint16_t index = GetCollectionIndex(collection);
        if (index >= g_Register->m_CollectionRegistry.Size())
            return;

        CollectionRegistrySlot& slot = g_Register->m_CollectionRegistry[index];
        uint16_t generation = GetCollectionGeneration(collection);
        if (slot.m_Collection && slot.m_Generation == generation)
        {
            slot.m_Collection = 0;
            slot.m_NextFree = g_Register->m_FirstFreeCollection;
            g_Register->m_FirstFreeCollection = index;
        }
    }

    Collection* GetCollectionFromHandle(HCollection collection)
    {
        if (!g_Register || collection == 0)
            return 0;

        uint16_t index = GetCollectionIndex(collection);
        if (index >= g_Register->m_CollectionRegistry.Size())
            return 0;

        CollectionRegistrySlot& slot = g_Register->m_CollectionRegistry[index];
        uint16_t generation = GetCollectionGeneration(collection);
        if (slot.m_Generation == generation)
            return slot.m_Collection;
        return 0;
    }

    HGameObject GetInstanceHandle(Collection* collection, const Instance* instance)
    {
        if (!collection || !instance || instance->m_Index == INVALID_INSTANCE_INDEX || instance->m_Generation == 0)
            return 0;

        uint16_t collection_index = GetCollectionIndex(collection->m_HCollection);
        if (!g_Register || collection_index >= g_Register->m_CollectionRegistry.Size() || instance->m_Index >= MAX_INSTANCE_COUNT)
            return 0;

        CollectionRegistrySlot& slot = g_Register->m_CollectionRegistry[collection_index];
        if (slot.m_Collection != collection)
            return 0;
        return MakeInstanceHandle(collection_index, instance->m_Index, instance->m_Generation);
    }

    Instance* GetInstanceFromHandle(HGameObject hinstance, Collection** out_collection)
    {
        if (out_collection)
            *out_collection = 0;
        if (!g_Register)
            return 0;

        uint32_t generation = GetInstanceGeneration(hinstance);
        if (generation == 0)
            return 0;

        uint16_t collection_index = GetInstanceCollectionIndex(hinstance);
        if (collection_index >= g_Register->m_CollectionRegistry.Size())
            return 0;

        uint32_t instance_index = GetInstanceIndex(hinstance);
        CollectionRegistrySlot& slot = g_Register->m_CollectionRegistry[collection_index];
        Collection* collection = slot.m_Collection;
        if (collection && instance_index < collection->m_Instances.Size())
        {
            Instance* instance = collection->m_Instances[instance_index];
            if (instance && instance->m_Generation == generation)
            {
                if (out_collection)
                    *out_collection = collection;
                return instance;
            }
        }

        return 0;
    }

    Instance* GetInstanceFromHandle(Collection* collection, HGameObject hinstance)
    {
        uint32_t generation = GetInstanceGeneration(hinstance);
        if (!collection || generation == 0 || GetInstanceCollectionIndex(hinstance) != GetCollectionIndex(collection->m_HCollection))
            return 0;

        uint32_t instance_index = GetInstanceIndex(hinstance);
        if (instance_index >= collection->m_Instances.Size())
            return 0;

        Instance* instance = collection->m_Instances[instance_index];
        return instance && instance->m_Generation == generation ? instance : 0;
    }

    static void Unlink(Collection* collection, Instance* instance);

#define PROP_FLOAT(var_name, prop_name)\
    const dmhash_t PROP_##var_name = dmHashString64(#prop_name);\

#define PROP_VECTOR3(var_name, prop_name)\
    const dmhash_t PROP_##var_name = dmHashString64(#prop_name);\
    const dmhash_t PROP_##var_name##_X = dmHashString64(#prop_name ".x");\
    const dmhash_t PROP_##var_name##_Y = dmHashString64(#prop_name ".y");\
    const dmhash_t PROP_##var_name##_Z = dmHashString64(#prop_name ".z");

#define PROP_QUAT(var_name, prop_name)\
    const dmhash_t PROP_##var_name = dmHashString64(#prop_name);\
    const dmhash_t PROP_##var_name##_X = dmHashString64(#prop_name ".x");\
    const dmhash_t PROP_##var_name##_Y = dmHashString64(#prop_name ".y");\
    const dmhash_t PROP_##var_name##_Z = dmHashString64(#prop_name ".z");\
    const dmhash_t PROP_##var_name##_W = dmHashString64(#prop_name ".w");

    static const dmhash_t PROP_SCALE_XY = dmHashString64("scale.xy");

    PROP_VECTOR3(POSITION, position);
    PROP_QUAT(ROTATION, rotation);
    PROP_VECTOR3(EULER, euler);
    PROP_VECTOR3(SCALE, scale);

    bool IsGameObjectTransformProperty(dmhash_t property_id)
    {
        return property_id == PROP_POSITION ||
               property_id == PROP_POSITION_X ||
               property_id == PROP_POSITION_Y ||
               property_id == PROP_POSITION_Z ||
               property_id == PROP_ROTATION ||
               property_id == PROP_ROTATION_X ||
               property_id == PROP_ROTATION_Y ||
               property_id == PROP_ROTATION_Z ||
               property_id == PROP_ROTATION_W ||
               property_id == PROP_EULER ||
               property_id == PROP_EULER_X ||
               property_id == PROP_EULER_Y ||
               property_id == PROP_EULER_Z ||
               property_id == PROP_SCALE ||
               property_id == PROP_SCALE_XY ||
               property_id == PROP_SCALE_X ||
               property_id == PROP_SCALE_Y ||
               property_id == PROP_SCALE_Z;
    }

    static void ResourceReloadedCallback(const ResourceReloadedParams* params);
    static void DoDeleteInstance(Collection* collection, Instance* instance);
    static bool InitInstance(Collection* collection, Instance* instance);
    static bool FinalInstance(Collection* collection, Instance* instance);

    static Collection* AllocCollection(dmResource::HFactory factory, HRegister regist, uint32_t max_instances);
    static bool CreateComponentWorlds(Collection* collection, uint32_t max_instances, dmGameObjectDDF::CollectionDesc* collection_desc);
    static void DeallocCollection(Collection* collection, HCollection original_handle);
    static bool InitCollection(Collection* collection);
    static bool FinalCollection(Collection* collection);

    static dmScript::HContext g_ScriptContext;

    Prototype::~Prototype()
    {
        dmMemory::AlignedFree(m_Components);
    }

    InputAction::InputAction()
    {
        memset(this, 0, sizeof(InputAction));
    }

    PropertyOptions::PropertyOptions()
    {
        memset(this, 0, sizeof(*this));
    }

    PropertyVar::PropertyVar()
    {
        DM_STATIC_ASSERT(sizeof(PropertyVar::m_URL) == sizeof(dmMessage::URL), Invalid_Struct_Alias_Size);

        m_Type = PROPERTY_TYPE_NUMBER;
        memset(this, 0, sizeof(*this));
    }

    PropertyVar::PropertyVar(float v)
    {
        m_Type = PROPERTY_TYPE_NUMBER;
        m_Number = v;
    }

    PropertyVar::PropertyVar(double v)
    {
        m_Type = PROPERTY_TYPE_NUMBER;
        m_Number = v;
    }

    PropertyVar::PropertyVar(dmhash_t v)
    {
        m_Type = PROPERTY_TYPE_HASH;
        m_Hash = v;
    }

    PropertyVar::PropertyVar(const dmMessage::URL& v)
    {
        m_Type = PROPERTY_TYPE_URL;
        dmMessage::URL* u = (dmMessage::URL*) m_URL;
        *u = v;
    }

    PropertyVar::PropertyVar(dmVMath::Vector3 v)
    {
        m_Type = PROPERTY_TYPE_VECTOR3;
        m_V4[0] = v.getX();
        m_V4[1] = v.getY();
        m_V4[2] = v.getZ();
    }

    PropertyVar::PropertyVar(dmVMath::Vector4 v)
    {
        m_Type = PROPERTY_TYPE_VECTOR4;
        m_V4[0] = v.getX();
        m_V4[1] = v.getY();
        m_V4[2] = v.getZ();
        m_V4[3] = v.getW();
    }

    PropertyVar::PropertyVar(dmVMath::Quat v)
    {
        m_Type = PROPERTY_TYPE_QUAT;
        m_V4[0] = v.getX();
        m_V4[1] = v.getY();
        m_V4[2] = v.getZ();
        m_V4[3] = v.getW();
    }

    PropertyVar::PropertyVar(bool v)
    {
        m_Type = PROPERTY_TYPE_BOOLEAN;
        m_Bool = v;
    }
    PropertyVar::PropertyVar(const char* v)
    {
        m_Type = PROPERTY_TYPE_TEXT;
        m_Text = v;
    }

    PropertyVar::PropertyVar(Matrix4 v)
    {
        m_Type   = PROPERTY_TYPE_MATRIX4;

        Vector4& c0 = v[0];
        float& v0   = c0[0];
        memcpy(m_M4, &v0, sizeof(m_M4));
    }

    Register::Register()
    {
        m_ComponentTypeCount = 0;
        memset(&m_ComponentWorldCallbacks, 0, sizeof(m_ComponentWorldCallbacks));
        m_ComponentWorldCreationStarted = false;
        m_FirstFreeCollection = INVALID_COLLECTION_INDEX;
        m_DefaultCollectionCapacity = DEFAULT_MAX_COLLECTION_CAPACITY;
        m_DefaultInputStackCapacity = DEFAULT_MAX_INPUT_STACK_CAPACITY;
        m_ContextRegistry = 0;
        m_Mutex = dmMutex::New();
        m_Prototypes.EnsureSize(16);
        m_PrototypeIndices.SetCapacity(16);
        memset(m_Prototypes.Begin(), 0, sizeof(Prototype*) * m_Prototypes.Size());
        EMPTY_PROTOTYPE.m_Index = m_PrototypeIndices.Pop();
        m_Prototypes[EMPTY_PROTOTYPE.m_Index] = &EMPTY_PROTOTYPE;
    }

    Register::~Register()
    {
        // Resource factories may outlive the register during engine shutdown.
        for (uint32_t i = 0; i < m_Prototypes.Size(); ++i)
        {
            if (m_Prototypes[i])
                m_Prototypes[i]->m_Index = INVALID_PROTOTYPE_INDEX;
        }
        dmMutex::Delete(m_Mutex);
    }

    bool RegisterPrototype(HRegister regist, Prototype* prototype)
    {
        assert(prototype->m_Index == INVALID_PROTOTYPE_INDEX);
        if (regist->m_PrototypeIndices.Remaining() == 0)
        {
            uint32_t old_capacity = regist->m_Prototypes.Size();
            if (old_capacity == INVALID_PROTOTYPE_INDEX)
            {
                dmLogError("The prototype buffer is full (maximum %u game object prototypes).", INVALID_PROTOTYPE_INDEX - 1);
                return false;
            }
            uint32_t capacity = dmMath::Min(old_capacity * 2, (uint32_t)INVALID_PROTOTYPE_INDEX);
            regist->m_Prototypes.EnsureSize(capacity);
            memset(regist->m_Prototypes.Begin() + old_capacity, 0, sizeof(Prototype*) * (capacity - old_capacity));
            regist->m_PrototypeIndices.SetCapacity((uint16_t)capacity);
        }
        prototype->m_Index = regist->m_PrototypeIndices.Pop();
        regist->m_Prototypes[prototype->m_Index] = prototype;
        return true;
    }

    void UnregisterPrototype(HRegister regist, Prototype* prototype)
    {
        assert(regist->m_Prototypes[prototype->m_Index] == prototype);
        regist->m_Prototypes[prototype->m_Index] = 0;
        regist->m_PrototypeIndices.Push(prototype->m_Index);
        prototype->m_Index = INVALID_PROTOTYPE_INDEX;
    }

    ComponentType::ComponentType()
    {
        memset(this, 0, sizeof(*this));
    }

    void Initialize(HRegister regist, dmScript::HContext context)
    {
        InitializeScript(context);
        g_ScriptContext = context;
    }

    HRegister NewRegister()
    {
        if (g_Register != 0)
        {
            assert(g_Register == 0);
            dmLogError("The game object register has already been created.");
            return 0;
        }
        g_Register = new Register();
        return g_Register;
    }

    Collection::Collection(dmResource::HFactory factory, HRegister regist, uint32_t max_instances, uint32_t max_input_stack_entries)
    {
        m_Factory = factory;
        m_Register = regist;
        m_CollectionResource = 0;
        memset(m_ComponentWorlds, 0, sizeof(m_ComponentWorlds));
        m_ComponentWorldsCreated = 0;
        m_Instances.EnsureSize(max_instances);
        m_InstanceIndices.SetCapacity(max_instances);
        m_WorldTransforms.EnsureSize(max_instances);
        m_LocalTransforms.EnsureSize(max_instances);
        m_ParentIndices.EnsureSize(max_instances);
        m_EulerRotations.m_FirstFreeIndex = INVALID_INSTANCE_INDEX;
        m_EulerRotations.m_PendingCount = 0;
        m_IDToInstance.SetCapacity(max_instances);
        m_InputFocusStack.SetCapacity(max_input_stack_entries);
        m_NameHash = 0;
        m_ComponentSocket = 0;
        m_FrameSocket = 0;

        m_GenCollectionInstanceCounter = 0;
        m_InstanceIdPool.SetCapacity(max_instances);
        m_InUpdate = 0;
        m_ToBeDeleted = 0;
        m_DirtyTransforms = 1;
        m_Initialized = 0;
        m_FixedAccumTime = 0.0f;
        m_FirstUpdate = 1;

        m_InstancesToDeleteHead = INVALID_INSTANCE_INDEX;
        m_InstancesToDeleteTail = INVALID_INSTANCE_INDEX;

        m_InstancesToAddHead = INVALID_INSTANCE_INDEX;
        m_InstancesToAddTail = INVALID_INSTANCE_INDEX;

        memset(&m_Instances[0], 0, sizeof(m_Instances[0]) * max_instances);
        memset(&m_LevelIndices[0], 0, sizeof(m_LevelIndices));
    }

    Result SetCollectionDefaultCapacity(HRegister regist, uint32_t capacity)
    {
        assert(regist != 0x0);
        if (capacity > MAX_INSTANCE_COUNT || capacity == 0)
            return RESULT_INVALID_OPERATION;
        regist->m_DefaultCollectionCapacity = capacity;
        return RESULT_OK;
    }

    uint32_t GetCollectionDefaultCapacity(HRegister regist)
    {
        assert(regist != 0x0);
        return regist->m_DefaultCollectionCapacity;
    }

    void SetContextRegistry(HRegister regist, HContextRegistry context_registry)
    {
        regist->m_ContextRegistry = context_registry;
    }

    HContextRegistry GetContextRegistry(HRegister regist)
    {
        return regist->m_ContextRegistry;
    }

    void SetInputStackDefaultCapacity(HRegister regist, uint32_t capacity)
    {
        assert(regist != 0x0);
        regist->m_DefaultInputStackCapacity = capacity;
    }

    static uint32_t GetInputStackDefaultCapacity(HRegister regist)
    {
        assert(regist != 0x0);
        return regist->m_DefaultInputStackCapacity;
    }

    void AddDynamicResourceHash(HCollection hcollection, dmhash_t resource_hash)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return;
        DM_MUTEX_SCOPED_LOCK(collection->m_Mutex);
        // The creating collection tracks each dynamic resource once so it can release
        // it when the collection is deleted. Avoid recording the same resource twice,
        // since that would release it twice.
        for (uint32_t i = 0; i < collection->m_DynamicResources.Size(); ++i)
        {
            if (collection->m_DynamicResources[i] == resource_hash)
            {
                return;
            }
        }
        if (collection->m_DynamicResources.Remaining() == 0)
        {
            collection->m_DynamicResources.OffsetCapacity(1);
        }
        collection->m_DynamicResources.Push(resource_hash);
    }

    void RemoveDynamicResourceHash(HCollection hcollection, dmhash_t resource_hash)
    {
        Collection* owner = GetCollectionFromHandle(hcollection);
        if (!owner)
            return;
        Register* regist = owner->m_Register;
        DM_MUTEX_SCOPED_LOCK(regist->m_Mutex);
        // Search every collection in the register to remove the actual owner's entry.
        // We need to do this to avoid the following scenario (#13002):
        //
        // 1. Collection A creates the resource and records its hash.
        // 2. Collection B calls resource.release().
        // 3. Searching only B finds nothing, so A's entry is still in the register.
        // 4. When A unloads, its stale entry resolves to a deleted descriptor and asserts.
        for (uint32_t collection_index = 0; collection_index < regist->m_Collections.Size(); ++collection_index)
        {
            Collection* collection = regist->m_Collections[collection_index];
            DM_MUTEX_SCOPED_LOCK(collection->m_Mutex);
            for (uint32_t resource_index = 0; resource_index < collection->m_DynamicResources.Size(); ++resource_index)
            {
                if (collection->m_DynamicResources[resource_index] == resource_hash)
                {
                    collection->m_DynamicResources.EraseSwap(resource_index);
                    break;
                }
            }
        }
    }

    static void ReleaseDynamicResources(Collection* collection)
    {
        DM_MUTEX_SCOPED_LOCK(collection->m_Mutex);
        for (int i = 0; i < collection->m_DynamicResources.Size(); ++i)
        {
            HResourceDescriptor rd = dmResource::FindByHash(collection->m_Factory, collection->m_DynamicResources[i]);
            if (!rd)
            {
                dmLogError("Unable to find '%s' when releasing dynamic resources", dmHashReverseSafe64(collection->m_DynamicResources[i]));
                continue;
            }
            void* resource = dmResource::GetResource(rd);
            dmResource::Release(collection->m_Factory, resource);
        }
        collection->m_DynamicResources.SetSize(0);
        collection->m_DynamicResources.SetCapacity(0);
    }

    void DeleteCollections(HRegister regist)
    {
        DM_MUTEX_SCOPED_LOCK(regist->m_Mutex);
        uint32_t collection_count = regist->m_Collections.Size();
        for (uint32_t i = 0; i < collection_count; ++i)
        {
            // TODO Note indexing of m_Collections is always 0 because DeleteCollection modifies the array.
            // Should be fixed by DEF-54
            Collection* collection = regist->m_Collections[0];
            DeleteCollection(collection);
        }
        regist->m_Collections.SetSize(0);
    }

    HCollection GetCollectionByHash(HRegister regist, dmhash_t socket_name)
    {
        DM_MUTEX_SCOPED_LOCK(regist->m_Mutex);
        uint32_t collection_count = regist->m_Collections.Size();
        for (uint32_t i = 0; i < collection_count; ++i)
        {
            Collection* collection = regist->m_Collections[i];
            if (collection->m_NameHash == socket_name)
                return collection->m_HCollection;
        }
        return 0;
    }

    void DeleteRegister(HRegister regist)
    {
        if (regist == 0 || regist != g_Register)
        {
            assert(regist != 0 && regist == g_Register);
            dmLogError("Invalid game object register passed to DeleteRegister.");
            return;
        }
        DeleteCollections(regist);
        delete regist;
        g_Register = 0;
    }

    uint32_t GetMaxComponentInstances(uint64_t name_hash, dmGameObjectDDF::CollectionDesc* collection_desc)
    {
        if (!collection_desc || collection_desc->m_ComponentTypes.m_Count == 0)
        {
            return 0xFFFFFFFF;
        }
        for (uint32_t i = 0; i < collection_desc->m_ComponentTypes.m_Count; ++i)
        {
            const dmGameObjectDDF::ComponenTypeDesc& type_desc = collection_desc->m_ComponentTypes[i];
            if (name_hash == type_desc.m_NameHash)
            {
                return type_desc.m_MaxCount;
            }
        }
        return 0;
    }

    Collection* AllocCollection(dmResource::HFactory factory, HRegister regist, uint32_t max_instances)
    {
        Collection* collection = new Collection(factory, regist, max_instances, GetInputStackDefaultCapacity(regist));
        collection->m_Mutex = dmMutex::New();

        return collection;
    }

    static bool CreateComponentWorlds(Collection* collection, uint32_t max_instances, dmGameObjectDDF::CollectionDesc* collection_desc)
    {
        HRegister regist = collection->m_Register;

        // Establish the boundary before callbacks, including failed/reentrant creation.
        regist->m_ComponentWorldCreationStarted = true;

        for (uint32_t i = 0; i < regist->m_ComponentTypeCount; ++i)
        {
            uint32_t max_components = GetMaxComponentInstances(regist->m_ComponentTypes[i].m_NameHash, collection_desc);
            if (regist->m_ComponentTypes[i].m_NewWorldFunction)
            {
                ComponentNewWorldParams params;
                params.m_Context = regist->m_ComponentTypes[i].m_Context;
                params.m_ComponentIndex = i;
                params.m_MaxComponentInstances = max_components;
                params.m_MaxInstances = max_instances;
                params.m_World = &collection->m_ComponentWorlds[i];
                params.m_Collection = collection->m_HCollection;
                DM_MEMORY_SCOPE_DYN(regist->m_ComponentTypes[i].m_MemoryScope);
                regist->m_ComponentTypes[i].m_NewWorldFunction(params);
            }

            // The game world must also be unwound if its owner notification fails.
            // Keep legacy NewWorld return handling unchanged in this internal addition.
            collection->m_ComponentWorldsCreated = i + 1;
            const ComponentWorldCallbacks& callbacks = regist->m_ComponentWorldCallbacks;
            if (callbacks.m_OnWorldCreated)
            {
                ComponentWorldCreateParams params;
                params.m_World = collection->m_ComponentWorlds[i];
                params.m_Context = regist->m_ComponentTypes[i].m_Context;
                params.m_Collection = collection->m_HCollection;
                params.m_ComponentIndex = i;
                params.m_MaxInstances = max_instances;
                params.m_MaxComponentInstances = max_components;
                if (!callbacks.m_OnWorldCreated(callbacks.m_Context, params))
                {
                    dmLogError("World creation notification failed for component '%s'.", regist->m_ComponentTypes[i].m_Name);
                    return false;
                }
            }
        }
        return true;
    }

    static void DeallocCollectionStorage(Collection* collection, HCollection original_handle)
    {
        HRegister regist = collection->m_Register;
        for (uint32_t i = 0; i < collection->m_ComponentWorldsCreated; ++i)
        {
            DM_MEMORY_SCOPE_DYN(regist->m_ComponentTypes[i].m_MemoryScope);
            DM_PROFILE_DYN(regist->m_ComponentTypes[i].m_Name, &regist->m_ComponentTypes[i].m_NameHash);

            ComponentDeleteWorldParams params;
            params.m_Context = regist->m_ComponentTypes[i].m_Context;
            params.m_World = collection->m_ComponentWorlds[i];
            if (regist->m_ComponentTypes[i].m_DeleteWorldFunction)
                regist->m_ComponentTypes[i].m_DeleteWorldFunction(params);
            collection->m_ComponentWorlds[i] = 0;
            const ComponentWorldCallbacks& callbacks = regist->m_ComponentWorldCallbacks;
            if (callbacks.m_OnWorldDeleted)
                callbacks.m_OnWorldDeleted(callbacks.m_Context, original_handle, i);
        }
        collection->m_ComponentWorldsCreated = 0;
        dmMutex::Delete(collection->m_Mutex);
    }

    void DeallocCollection(Collection* collection, HCollection original_handle)
    {
        DM_PROFILE("DeallocCollection");

        DeallocCollectionStorage(collection, original_handle);
        delete collection;
    }

    Result AttachCollection(Collection* collection, const char* name)
    {
        HRegister regist = collection->m_Register;

        // if there exists a collection with the same name and that collection
        // is to be deleted we immediately delete it so that we can attach the
        // the new one
        HCollection hexisting = GetCollectionByHash(regist, dmHashString64(name));
        Collection* existing_collection = GetCollectionFromHandle(hexisting);
        if (existing_collection && existing_collection->m_ToBeDeleted)
        {
            DeleteCollection(existing_collection);
        }

        char name_frame[128];
        dmStrlCpy(name_frame, name, sizeof(name_frame));
        dmStrlCat(name_frame, "_frame", sizeof(name_frame));
        const char* socket_names[] = {name, name_frame};
        dmMessage::HSocket* sockets[] = {&collection->m_ComponentSocket, &collection->m_FrameSocket};
        for (int i = 0; i < 2; ++i)
        {
            dmMessage::Result result = dmMessage::NewSocket(socket_names[i], sockets[i]);
            if (result != dmMessage::RESULT_OK)
            {
                for (int j = 0; j < i; ++j)
                {
                    dmMessage::DeleteSocket(*sockets[j]);
                    *sockets[j] = 0;
                }
                if (result == dmMessage::RESULT_SOCKET_EXISTS)
                {
                    dmLogError("The collection '%s' could not be created since there is already a socket with the same name.", socket_names[i]);
                }
                else if (result == dmMessage::RESULT_INVALID_SOCKET_NAME)
                {
                    dmLogError("The collection '%s' could not be created since the name is invalid for sockets.", socket_names[i]);
                }
                return RESULT_UNKNOWN_ERROR;
            }
        }

        // Spawned components can be initialized even when the collection itself is inactive.
        if (collection->m_InstanceIndices.Size())
        {
            for (uint32_t i = 0; i < collection->m_ComponentWorldsCreated; ++i)
            {
                FWorldReattached on_reattached = regist->m_ComponentTypes[i].m_OnWorldReattached;
                if (on_reattached)
                {
                    DM_MEMORY_SCOPE_DYN(regist->m_ComponentTypes[i].m_MemoryScope);
                    on_reattached(collection->m_ComponentWorlds[i], collection->m_ComponentSocket);
                }
            }
        }

        dmResource::RegisterResourceReloadedCallback(collection->m_Factory, ResourceReloadedCallback, collection);

        DM_MUTEX_SCOPED_LOCK(regist->m_Mutex);
        if (regist->m_Collections.Full())
        {
            regist->m_Collections.OffsetCapacity(4);
        }
        regist->m_Collections.Push(collection);
        return RESULT_OK;
    }

    void DetachCollection(Collection* collection, bool unregister_handle)
    {
        HRegister regist = collection->m_Register;

        {
            DM_MUTEX_SCOPED_LOCK(regist->m_Mutex);
            for (uint32_t i = 0; i < regist->m_Collections.Size(); ++i)
            {
                // TODO This design is not really thought through, since it modifies the m_Collections
                // member in a hidden context. Reported in DEF-54
                if (regist->m_Collections[i] == collection)
                {
                    // Resize m_Collections manually here instead of using EraseSwap.
                    // This is to keep m_Collections in their spawn order, otherwise we run the risk
                    // of deleting proxy collections before their parent/spawning which in turn is
                    // problematic since the "parent" are going to delete the proxy collections they spawned.
                    for (uint32_t j = i; j < regist->m_Collections.Size() - 1; ++j)
                    {
                        regist->m_Collections[j] = regist->m_Collections[j + 1];
                    }

                    regist->m_Collections.SetSize(regist->m_Collections.Size() - 1);
                    break;
                }
            }
        }

        dmResource::UnregisterResourceReloadedCallback(collection->m_Factory, ResourceReloadedCallback, collection);

        if (collection->m_ComponentSocket)
        {
            dmMessage::Consume(collection->m_ComponentSocket);
            dmMessage::DeleteSocket(collection->m_ComponentSocket);
            collection->m_ComponentSocket = 0;
        }
        if (collection->m_FrameSocket)
        {
            dmMessage::Consume(collection->m_FrameSocket);
            dmMessage::DeleteSocket(collection->m_FrameSocket);
            collection->m_FrameSocket = 0;
        }

        if (unregister_handle)
        {
            UnregisterCollection(collection->m_HCollection);
            collection->m_HCollection = 0;
        }
    }

    static void DetachCollection(Collection* collection)
    {
        DetachCollection(collection, true);
    }

    HCollection NewCollection(const char* name, dmResource::HFactory factory, HRegister regist, uint32_t max_instances, HCollectionDesc collection_desc)
    {
        if (max_instances == 0 || max_instances > MAX_INSTANCE_COUNT)
        {
            dmLogError("max_instances must be between 1 and %u", MAX_INSTANCE_COUNT);
            return 0;
        }

        uint32_t instances_in_collection = GetMaxComponentInstances(GAME_OBJECT_EXT, (dmGameObjectDDF::CollectionDesc*)collection_desc);
        if (instances_in_collection == 0)
        {
            instances_in_collection = max_instances;
        }
        else
        {
            instances_in_collection = dmMath::Min(max_instances, instances_in_collection);
        }
        Collection* collection = AllocCollection(factory, regist, instances_in_collection);
        if (!collection)
        {
            return 0;
        }

        collection->m_NameHash = dmHashString64(name); // Same as the socket name

        HCollection hcollection = RegisterCollection(collection);
        if (hcollection == 0)
        {
            dmMutex::Delete(collection->m_Mutex);
            delete collection;
            return 0;
        }
        collection->m_HCollection = hcollection;

        if (!CreateComponentWorlds(collection, max_instances, (dmGameObjectDDF::CollectionDesc*)collection_desc))
        {
            DeallocCollectionStorage(collection, hcollection);
            UnregisterCollection(hcollection);
            delete collection;
            return 0;
        }

        Result result = AttachCollection(collection, name);
        if (result != RESULT_OK)
        {
            DeallocCollectionStorage(collection, hcollection);
            UnregisterCollection(hcollection);
            delete collection;
            return 0;
        }
        return hcollection;
    }

    static uint32_t GetInstanceSpan(Collection* collection)
    {
        uint32_t instance_span = 0;
        for (uint32_t level = 0; level < MAX_HIERARCHICAL_DEPTH; ++level)
        {
            const dmArray<uint32_t>& indices = collection->m_LevelIndices[level];
            for (uint32_t i = 0; i < indices.Size(); ++i)
            {
                instance_span = dmMath::Max(instance_span, indices[i] + 1);
            }
        }
        return instance_span;
    }

    static void DoDeleteAll(Collection* collection)
    {
        // This will perform tons of unnecessary work to resolve and reorder
        // the hierarchies and other things but will serve as a nice test case
        uint32_t instance_span = GetInstanceSpan(collection);
        for (uint32_t i = 0; i < instance_span; ++i)
        {
            Instance* instance = collection->m_Instances[i];
            if (instance)
            {
                DoDeleteInstance(collection, instance);
            }
        }
    }

    void DeleteCollection(Collection* collection)
    {
        DM_PROFILE("DeleteCollection");

        // We mark the collection as beeing deleted here to avoid component
        // triggered recursive deletes to add gameobjects to the delayed delete list.
        //
        // For example, deleting a Spine component would mark bone gameobjects
        // to be deleted next frame. However, since DoDeleteAll just deletes all
        // instances directly, the entries in the "delayed delete list" might already
        // have been deleted, making it impossible to add the spine bones to this list.
        collection->m_ToBeDeleted = 1;

        FinalCollection(collection);
        DoDeleteAll(collection);
        ReleaseDynamicResources(collection);

        // Detach invalidates the public handle before world destruction. Owner
        // notifications still need the original identity to release their associations.
        HCollection original_handle = collection->m_HCollection;
        DetachCollection(collection);
        DeallocCollection(collection, original_handle);
    }

    // Really should be renamed "DelayDelete"
    void DeleteCollection(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (collection)
            collection->m_ToBeDeleted = 1;
    }

    uint32_t GetComponentTypeIndex(HCollection hcollection, dmhash_t type_hash)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return 0xFFFFFFFF;
        Register* regist = collection->m_Register;
        for (uint32_t i = 0; i < regist->m_ComponentTypeCount; ++i)
        {
            ComponentType* ct = &regist->m_ComponentTypes[i];
            if (ct->m_NameHash == type_hash)
            {
                return i;
            }
        }
        return 0xFFFFFFFF;
    }

    HComponentWorld GetWorld(HCollection hcollection, uint32_t component_type_index)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return 0;
        Register* regist = collection->m_Register;
        if (component_type_index < regist->m_ComponentTypeCount)
        {
            return collection->m_ComponentWorlds[component_type_index];
        }
        else
        {
            return 0x0;
        }
    }

    void* GetContext(HCollection hcollection, uint32_t component_type_index)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return 0;
        Register* regist = collection->m_Register;
        if (component_type_index < regist->m_ComponentTypeCount)
        {
            ComponentType* ct = &regist->m_ComponentTypes[component_type_index];
            return ct->m_Context;
        }
        else
        {
            return 0;
        }
    }

    ComponentType* FindComponentType(Register* regist, HResourceType resource_type, uint32_t* index)
    {
        for (uint32_t i = 0; i < regist->m_ComponentTypeCount; ++i)
        {
            ComponentType* ct = &regist->m_ComponentTypes[i];
            if (ct->m_ResourceType == resource_type)
            {
                if (index != 0x0)
                    *index = i;
                return ct;
            }
        }
        return 0;
    }

    uint32_t GetNumComponentTypes(HRegister regist)
    {
        return regist->m_ComponentTypeCount;
    }

    ComponentType* GetComponentType(HRegister regist, uint32_t index)
    {
        return &regist->m_ComponentTypes[index];
    }

    struct ComponentTypeSortPred
    {
        HRegister m_Register;
        ComponentTypeSortPred(HRegister regist) : m_Register(regist) {}

        bool operator ()(const uint16_t& a, const uint16_t& b) const
        {
            return m_Register->m_ComponentTypes[a].m_UpdateOrderPrio < m_Register->m_ComponentTypes[b].m_UpdateOrderPrio;
        }
    };

    Result RegisterComponentType(HRegister regist, const ComponentType& type)
    {
        if (regist->m_ComponentTypeCount == MAX_COMPONENT_TYPES)
            return RESULT_OUT_OF_RESOURCES;

        if (FindComponentType(regist, type.m_ResourceType, 0x0) != 0)
            return RESULT_ALREADY_REGISTERED;

        if ((type.m_UpdateFunction != 0x0 
            || type.m_FixedUpdateFunction != 0x0
            || type.m_LateUpdateFunction != 0x0) && type.m_AddToUpdateFunction == 0x0) {
            dmLogWarning("Registering an Update/FixedUpdate/LateUpdate function for '%s' requires the registration of an AddToUpdate function.", type.m_Name);
            return RESULT_INVALID_OPERATION;
        }

        regist->m_ComponentTypes[regist->m_ComponentTypeCount] = type;
        regist->m_ComponentTypes[regist->m_ComponentTypeCount].m_NameHash = dmHashString64(type.m_Name);
#if defined(DM_MEMORY_SCOPES)
        if (dmMemProfile::AreScopesEnabled())
        {
            dmMemProfile::HScope root = dmMemProfile::RegisterScope(0, "Component");
            regist->m_ComponentTypes[regist->m_ComponentTypeCount].m_MemoryScope = dmMemProfile::RegisterScope(root, type.m_Name);
        }

#endif
        regist->m_ComponentTypesOrder[regist->m_ComponentTypeCount] = regist->m_ComponentTypeCount;
        regist->m_ComponentTypeCount++;
        return RESULT_OK;
    }

    Result SetComponentWorldCallbacks(HRegister regist, const ComponentWorldCallbacks& callbacks)
    {
        if (!callbacks.m_OnWorldCreated || !callbacks.m_OnWorldDeleted || !callbacks.m_Render || regist->m_ComponentWorldCreationStarted)
        {
            return RESULT_INVALID_OPERATION;
        }
        else if (regist->m_ComponentWorldCallbacks.m_OnWorldCreated)
        {
            return RESULT_ALREADY_REGISTERED;
        }

        regist->m_ComponentWorldCallbacks = callbacks;
        return RESULT_OK;
    }

    void ClearComponentWorldCallbacks(HRegister regist)
    {
        memset(&regist->m_ComponentWorldCallbacks, 0, sizeof(regist->m_ComponentWorldCallbacks));
    }

    bool HasComponentWorldCreationStarted(HRegister regist)
    {
        return regist->m_ComponentWorldCreationStarted;
    }

    Result SetUpdateOrderPrio(HRegister regist, HResourceType resource_type, uint16_t prio)
    {
        bool found = false;
        for (uint32_t i = 0; i < regist->m_ComponentTypeCount; ++i)
        {
            if (regist->m_ComponentTypes[i].m_ResourceType == resource_type)
            {
                regist->m_ComponentTypes[i].m_UpdateOrderPrio = prio;
                found = true;
                break;
            }
        }
        if (!found)
        {
            return RESULT_RESOURCE_TYPE_NOT_FOUND;
        }

        return RESULT_OK;
    }

    void SortComponentTypes(HRegister regist)
    {
        std::sort(regist->m_ComponentTypesOrder, regist->m_ComponentTypesOrder + regist->m_ComponentTypeCount, ComponentTypeSortPred(regist));
    }


    static void EraseSwapLevelIndex(Collection* collection, Instance* instance)
    {
        /*
         * Remove instance from m_LevelIndices using an erase-swap operation
         */

        dmArray<uint32_t>& level = collection->m_LevelIndices[instance->m_Depth];
        assert(level.Size() > 0);
        assert(instance->m_LevelIndex < level.Size());

        uint32_t level_index = instance->m_LevelIndex;
        uint32_t swap_in_index = level.EraseSwap(level_index);
        Instance* swap_in_instance = collection->m_Instances[swap_in_index];
        assert(swap_in_instance->m_Index == swap_in_index);
        swap_in_instance->m_LevelIndex = level_index;
    }

    /*
     * Heuristic for expanding the level indices arrays:
     * * Increase capacity by 50%, but:
     * ** 10 elements as min
     * ** Up to max_instances as max
     */
    static void ExpandLevel(dmArray<uint32_t>& level, uint32_t max_instances)
    {
        const uint32_t min_offset = 10;
        const uint32_t max_offset = max_instances - level.Capacity();
        int32_t offset = dmMath::Min(max_offset, dmMath::Max(min_offset, level.Size() / 2));
        level.OffsetCapacity(offset);
    }

    static void InsertInstanceInLevelIndex(Collection* collection, Instance* instance)
    {
        /*
         * Insert instance in m_LevelIndices at level set in instance->m_Depth
         */
        dmArray<uint32_t>& level = collection->m_LevelIndices[instance->m_Depth];
        if (level.Full())
            ExpandLevel(level, collection->m_Instances.Size());
        assert(!level.Full());

        uint32_t level_index = level.Size();
        level.SetSize(level_index + 1);
        level[level_index] = instance->m_Index;
        instance->m_LevelIndex = level_index;
    }

    static Instance* AllocInstance(uint32_t index, Prototype* proto, const char* prototype_name) {
        // Count number of component userdata fields required
        uint32_t component_instance_userdata_count = 0;
        for (uint32_t i = 0; i < proto->m_ComponentCount; ++i)
        {
            Prototype::Component* component = &proto->m_Components[i];
            ComponentType* component_type = component->m_Type;
            if (!component_type)
            {
                dmLogError("Internal error. Component type #%d for '%s' not found.", i, prototype_name);
                assert(false);
            }
            if (component_type->m_InstanceHasUserData)
                component_instance_userdata_count++;
        }

        uint32_t component_userdata_size = sizeof(((Instance*)0)->m_ComponentInstanceUserData[0]);
        // NOTE: Allocate actual Instance with *all* component instance user-data accounted
        void* instance_memory = ::operator new (sizeof(Instance) + component_instance_userdata_count * component_userdata_size);
        Instance* instance = new(instance_memory) Instance(proto->m_Index, index);
        instance->m_ComponentInstanceUserDataCount = component_instance_userdata_count;
        return instance;
    }

    static void DeallocInstance(Instance* instance) {
        instance->~Instance();
        void* instance_memory = (void*) instance;

        // This is required for failing test
        // TODO: #ifdef on something...?
        // Clear all memory excluding ComponentInstanceUserData
        memset(instance_memory, 0xcc, sizeof(Instance));
        operator delete (instance_memory);
    }

    Instance* NewInstance(Collection* collection, Prototype* proto, const char* prototype_name) {
        if (collection->m_InstanceIndices.Remaining() == 0)
        {
            dmLogError("The game object instance could not be created since the buffer is full (%d). Increase the capacity with collection.max_instances", collection->m_InstanceIndices.Capacity());
            return 0;
        }
        uint32_t instance_index = collection->m_InstanceIndices.Pop();
        collection->m_LocalTransforms[instance_index].SetIdentity();
        collection->m_ParentIndices[instance_index] = INVALID_INSTANCE_INDEX;
        Instance* instance = AllocInstance(instance_index, proto, prototype_name);
        instance->m_Generation = AllocateInstanceGeneration(collection);
        assert(collection->m_Instances[instance_index] == 0);
        collection->m_Instances[instance_index] = instance;

        InsertInstanceInLevelIndex(collection, instance);

        return instance;
    }

    void UndoNewInstance(Collection* collection, Instance* instance) {
        Prototype* prototype = GetPrototype(collection, instance);
        if (prototype != &EMPTY_PROTOTYPE) {
            dmResource::Release(collection->m_Factory, prototype);
        }
        EraseSwapLevelIndex(collection, instance);

        if (collection->m_ParentIndices[instance->m_Index] != INVALID_INSTANCE_INDEX)
        {
            Unlink(collection, instance);
        }

        uint32_t instance_index = instance->m_Index;
        ReleaseEulerRotation(collection, GetInstanceHandle(collection, instance));
        operator delete ((void*)instance);
        collection->m_Instances[instance_index] = 0x0;
        collection->m_InstanceIndices.Push(instance_index);
        assert(collection->m_IDToInstance.Size() <= collection->m_InstanceIndices.Size());
    }

    CreateResult CreateComponents(Collection* collection, Instance* instance) {
        DM_PROFILE("CreateComponents");

        Prototype* proto = GetPrototype(collection, instance);
        uint32_t components_created = 0;
        uint32_t next_component_instance_data = 0;
        if (proto->m_ComponentCount > 0xFFFF ) {
            dmLogWarning("Too many components in game object: %u (max is 65536)", proto->m_ComponentCount);
            return CREATE_RESULT_TOO_MANY_COMPONENTS;
        }
        CreateResult r = CREATE_RESULT_OK;
        for (uint32_t i = 0; i < proto->m_ComponentCount; ++i)
        {
            Prototype::Component* component = &proto->m_Components[i];
            ComponentType* component_type = component->m_Type;
            assert(component_type);

            DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
            DM_PROFILE_DYN(component_type->m_Name, &component_type->m_NameHash);

            uintptr_t* component_instance_data = 0;
            if (component_type->m_InstanceHasUserData)
            {
                component_instance_data = &instance->m_ComponentInstanceUserData[next_component_instance_data++];
                *component_instance_data = 0;
            }
            assert(next_component_instance_data <= instance->m_ComponentInstanceUserDataCount);

            ComponentCreateParams params;
            params.m_Instance = GetInstanceHandle(collection, instance);
            params.m_Position = component->m_Position;
            params.m_Rotation = component->m_Rotation;
            params.m_Scale = component->m_Scale;
            params.m_ComponentIndex = i;
            params.m_Resource = component->m_Resource;
            params.m_World = collection->m_ComponentWorlds[component->m_TypeIndex];
            params.m_Context = component_type->m_Context;
            params.m_UserData = component_instance_data;
            params.m_PropertySet = component->m_PropertySet;
            CreateResult create_result =  component_type->m_CreateFunction(params);
            if (create_result == CREATE_RESULT_OK)
            {
                components_created++;
            }
            else
            {
                r = create_result;
                break;
            }
        }

        if (CREATE_RESULT_OK != r)
        {
            uint32_t next_component_instance_data = 0;
            for (uint32_t i = 0; i < components_created; ++i)
            {
                Prototype::Component* component = &proto->m_Components[i];
                ComponentType* component_type = component->m_Type;
                assert(component_type);
                uintptr_t* component_instance_data = 0;
                if (component_type->m_InstanceHasUserData)
                {
                    component_instance_data = &instance->m_ComponentInstanceUserData[next_component_instance_data++];
                }
                assert(next_component_instance_data <= instance->m_ComponentInstanceUserDataCount);

                ComponentDestroyParams params;
                params.m_Collection = collection->m_HCollection;
                params.m_Instance = GetInstanceHandle(collection, instance);
                params.m_World = collection->m_ComponentWorlds[component->m_TypeIndex];
                params.m_Context = component_type->m_Context;
                params.m_UserData = component_instance_data;
                DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
                component_type->m_DestroyFunction(params);
            }
        }

        return r;
    }

    static void DestroyComponents(Collection* collection, Instance* instance) {
        DM_PROFILE("DestroyComponents");

        HPrototype prototype = GetPrototype(collection, instance);
        uint32_t next_component_instance_data = 0;
        for (uint32_t i = 0; i < prototype->m_ComponentCount; ++i)
        {
            Prototype::Component* component = &prototype->m_Components[i];
            ComponentType* component_type = component->m_Type;

            DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
            DM_PROFILE_DYN(component_type->m_Name, &component_type->m_NameHash);

            uintptr_t* component_instance_data = 0;
            if (component_type->m_InstanceHasUserData)
            {
                component_instance_data = &instance->m_ComponentInstanceUserData[next_component_instance_data++];
            }
            assert(next_component_instance_data <= instance->m_ComponentInstanceUserDataCount);

            ComponentDestroyParams params;
            params.m_Collection = collection->m_HCollection;
            params.m_Instance = GetInstanceHandle(collection, instance);
            params.m_World = collection->m_ComponentWorlds[component->m_TypeIndex];
            params.m_Context = component_type->m_Context;
            params.m_UserData = component_instance_data;
            component_type->m_DestroyFunction(params);
        }
    }

    void* GetResource(Collection* collection, Instance* instance)
    {
        Prototype* prototype = GetPrototype(collection, instance);
        return prototype == &EMPTY_PROTOTYPE ? 0 : prototype;
    }

    HGameObject New(HCollection hcollection, const char* prototype_name) {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return 0;
        Prototype* proto;
        dmResource::HFactory factory = collection->m_Factory;
        if (prototype_name != 0x0)
        {
            dmResource::Result error = dmResource::Get(factory, prototype_name, (void**)&proto);
            if (error != dmResource::RESULT_OK)
            {
                return 0;
            }
        }
        else
        {
            proto = &EMPTY_PROTOTYPE;
        }
        Instance* instance = NewInstance(collection, proto, prototype_name);
        if (instance != 0) {
            collection->m_WorldTransforms[instance->m_Index] = dmTransform::ToMatrix4(collection->m_LocalTransforms[instance->m_Index]);
            CreateResult result = CreateComponents(collection, instance);
            if (result != CREATE_RESULT_OK) {
                // We can not call Delete here. Delete call DestroyFunction for every component
                ReleaseIdentifier(collection, instance);
                UndoNewInstance(collection, instance);
                instance = 0;
            }
        } else if (proto != &EMPTY_PROTOTYPE) {
            dmResource::Release(factory, proto);
        }
        return GetInstanceHandle(collection, instance);
    }

    dmhash_t CreateInstanceId()
    {
        static uint32_t index = 0;
        //20 bytes: '/'' + 'instance' + uint32 + null terminator = 1 + 8 + 10 + 1
        char buffer[32] = { 0 };
        int length = dmSnPrintf(buffer, sizeof(buffer), ID_SEPARATOR_CHAR "instance%d", index);
        index += 1;
        return dmHashBuffer64(buffer, (uint32_t)length);
    }

    uint32_t AcquireInstanceIndex(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return INVALID_INSTANCE_POOL_INDEX;

        DM_MUTEX_SCOPED_LOCK(collection->m_Mutex);
        uint32_t index = INVALID_INSTANCE_POOL_INDEX;
        if (collection->m_InstanceIdPool.Remaining() > 0)
        {
            index = collection->m_InstanceIdPool.Pop();
        }
        return index;
    }

    void ReleaseInstanceIndex(uint32_t index, Collection* collection)
    {
        DM_MUTEX_SCOPED_LOCK(collection->m_Mutex);
        collection->m_InstanceIdPool.Push(index);
    }

    void ReleaseInstanceIndex(uint32_t index, HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (collection)
            ReleaseInstanceIndex(index, collection);
    }

    void AssignInstanceIndex(uint32_t index, Instance* instance)
    {
        if (instance != 0x0)
        {
            instance->m_IdentifierIndex = index;
        }
    }

    void AssignInstanceIndex(uint32_t index, HGameObject hinstance)
    {
        Instance* instance = GetInstanceFromHandle(hinstance);
        if (instance)
            instance->m_IdentifierIndex = index;
    }

    static void GenerateUniqueCollectionInstanceId(Collection* collection, char* buf, uint32_t bufsize)
    {
        // global path
        const char* id_format = "%s__collection%u";
        uint32_t index = 0;
        {
            DM_MUTEX_SCOPED_LOCK(collection->m_Mutex);
            index = collection->m_GenCollectionInstanceCounter++;
        }
        dmSnPrintf(buf, bufsize, id_format, ID_SEPARATOR, index);
    }

    Result SetIdentifier(Collection* collection, Instance* instance, dmhash_t id)
    {
        if (collection->m_IDToInstance.Get(id))
            return RESULT_IDENTIFIER_IN_USE;

        if (instance->m_Identifier != UNNAMED_IDENTIFIER)
            return RESULT_IDENTIFIER_ALREADY_SET;

        HGameObject hinstance = GetInstanceHandle(collection, instance);
        assert(hinstance != 0);
        instance->m_Identifier = id;
        collection->m_IDToInstance.Put(id, hinstance);

        assert(collection->m_IDToInstance.Size() <= collection->m_InstanceIndices.Size());
        return RESULT_OK;
    }

    Result SetIdentifier(HCollection hcollection, HGameObject hinstance, dmhash_t id)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        Instance* instance = GetInstanceFromHandle(collection, hinstance);
        return instance ? SetIdentifier(collection, instance, id) : RESULT_INVALID_INSTANCE;
    }

    void ReleaseIdentifier(Collection* collection, Instance* instance)
    {
        if (instance->m_Identifier != UNNAMED_IDENTIFIER) {
            collection->m_IDToInstance.Erase(instance->m_Identifier);
            instance->m_Identifier = UNNAMED_IDENTIFIER;
        }
    }

    // Schedule instance to be added to update
    static void AddToUpdate(Collection* collection, Instance* instance)
    {
        // NOTE: Do not add to update twice.
        assert(instance->m_ToBeAdded == 0);
        if (instance->m_ToBeDeleted) {
            return;
        }
        instance->m_ToBeAdded = 1;
        uint32_t index = instance->m_Index;
        uint32_t tail = collection->m_InstancesToAddTail;
        if (tail != INVALID_INSTANCE_INDEX) {
            Instance* tail_instance = collection->m_Instances[tail];
            tail_instance->m_NextToAdd = index;
        } else {
            collection->m_InstancesToAddHead = index;
        }
        collection->m_InstancesToAddTail = index;
    }

    // Actually add instance to update
    static bool DoAddToUpdate(Collection* collection, Instance* instance) {
        bool add_to_update_result = true;
        if (instance)
        {
            instance->m_ToBeAdded = 0;
            if (instance->m_ToBeDeleted == 0) {
                assert(collection->m_Instances[instance->m_Index] == instance);

                uint32_t next_component_instance_data = 0;
                Prototype* prototype = GetPrototype(collection, instance);
                for (uint32_t i = 0; i < prototype->m_ComponentCount; ++i)
                {
                    Prototype::Component* component = &prototype->m_Components[i];
                    ComponentType* component_type = component->m_Type;

                    uintptr_t* component_instance_data = 0;
                    if (component_type->m_InstanceHasUserData)
                    {
                        component_instance_data = &instance->m_ComponentInstanceUserData[next_component_instance_data++];
                    }
                    assert(next_component_instance_data <= instance->m_ComponentInstanceUserDataCount);

                    if (component_type->m_AddToUpdateFunction)
                    {
                        ComponentAddToUpdateParams params;
                        params.m_Collection = collection->m_HCollection;
                        params.m_Instance = GetInstanceHandle(collection, instance);
                        params.m_World = collection->m_ComponentWorlds[component->m_TypeIndex];
                        params.m_Context = component_type->m_Context;
                        params.m_UserData = component_instance_data;
                        DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
                        CreateResult result = component_type->m_AddToUpdateFunction(params);
                        if (result != CREATE_RESULT_OK)
                        {
                            add_to_update_result = false;
                        }
                    }
                }
            }
        }

        return add_to_update_result;
    }

    // Actually add all scheduled instances to the update
    static bool DoAddToUpdate(Collection* collection) {
        if (collection->m_InUpdate) {
            dmLogError("Instances can not be added to update during the update.");
            return false;
        }
        uint32_t index = collection->m_InstancesToAddHead;
        bool result = true;
        while (index != INVALID_INSTANCE_INDEX) {
            Instance* instance = collection->m_Instances[index];
            if (!DoAddToUpdate(collection, instance)) {
                result = false;
            }
            index = instance->m_NextToAdd;
            instance->m_NextToAdd = INVALID_INSTANCE_INDEX;
        }
        collection->m_InstancesToAddHead = INVALID_INSTANCE_INDEX;
        collection->m_InstancesToAddTail = INVALID_INSTANCE_INDEX;
        return result;
    }

    static bool SetScriptPropertiesFromBuffer(Collection* collection, Instance* instance, const char *prototype_name, HPropertyContainer property_container)
    {
        uint32_t next_component_instance_data = 0;
        Prototype::Component* components = GetPrototype(collection, instance)->m_Components;
        uint32_t count = GetPrototype(collection, instance)->m_ComponentCount;
        for (uint32_t i = 0; i < count; ++i) {
            Prototype::Component& component = components[i];
            ComponentType* component_type = component.m_Type;
            uintptr_t* component_instance_data = 0;
            if (component_type->m_InstanceHasUserData)
            {
                component_instance_data = &instance->m_ComponentInstanceUserData[next_component_instance_data++];
            }

            if (strcmp(component.m_Type->m_Name, "scriptc") == 0 && component.m_Type->m_SetPropertiesFunction != 0x0)
            {
                ComponentSetPropertiesParams params;
                params.m_Instance = GetInstanceHandle(collection, instance);
                params.m_UserData = component_instance_data;

                if (property_container)
                    params.m_PropertySet.m_UserData = (uintptr_t)dmGameObject::PropertyContainerCopy(property_container);
                else
                    params.m_PropertySet.m_UserData = 0;

                params.m_PropertySet.m_GetPropertyCallback = PropertyContainerGetPropertyCallback;
                params.m_PropertySet.m_FreeUserDataCallback = PropertyContainerDestroyCallback;
                DM_MEMORY_SCOPE_DYN(component.m_Type->m_MemoryScope);
                PropertyResult result = component.m_Type->m_SetPropertiesFunction(params);
                if (result != PROPERTY_RESULT_OK)
                {
                    dmLogError("Could not load properties when spawning '%s'.", prototype_name);
                    return false;
                }
            }
        }
        return true;
    }

    // Supplied 'proto' will be released after this function is done.
    static Result SpawnInternal(Collection* collection, HPrototype proto, const char *prototype_name, dmhash_t id, HPropertyContainer property_container, const Point3& position, const Quat& rotation, const Vector3& scale, Instance** out_instance)
    {
        if (collection->m_ToBeDeleted) {
            dmLogWarning("Spawning is not allowed in the given collection because it is being deleted.");
            return RESULT_INVALID_OPERATION;
        }

        Instance* instance = dmGameObject::NewInstance(collection, proto, prototype_name);
        if (instance == 0) {
            return RESULT_OUT_OF_RESOURCES;
        }

        dmResource::IncRef(collection->m_Factory, proto);

        SetPosition(collection, instance, position);
        SetRotation(collection, instance, rotation);
        SetScale(collection, instance, scale);
        collection->m_WorldTransforms[instance->m_Index] = dmTransform::ToMatrix4(collection->m_LocalTransforms[instance->m_Index]);

        dmHashInit64(&instance->m_CollectionPathHashState, true);
        dmHashUpdateBuffer64(&instance->m_CollectionPathHashState, ID_SEPARATOR, strlen(ID_SEPARATOR));

        Result result = SetIdentifier(collection, instance, id);
        if (result != RESULT_OK) {
            if (result == RESULT_IDENTIFIER_IN_USE)
            {
                dmLogError("The identifier '%s' is already in use.", dmHashReverseSafe64(id));
                UndoNewInstance(collection, instance);
                return result;
            }
            else
            {
                // the other non-ok result for SetIdentifier can only be RESULT_IDENTIFIER_ALREADY_SET, which means we can still continue here
                result = RESULT_OK;
            }
        }

        bool success = CreateComponents(collection, instance) == CREATE_RESULT_OK;
        if (!success) {
            ReleaseIdentifier(collection, instance);
            UndoNewInstance(collection, instance);
            return RESULT_UNABLE_TO_CREATE_COMPONENTS;
        }

        success = SetScriptPropertiesFromBuffer(collection, instance, prototype_name, property_container);
        
        if (!success) {
            result = RESULT_INVALID_PROPERTIES;
        }
        else if (!InitInstance(collection, instance))
        {
            dmLogError("Could not initialize when spawning %s.", prototype_name);
            success = false;
            result = RESULT_UNABLE_TO_INIT_INSTANCE;
        }

        if (success) {
            AddToUpdate(collection, instance);
            instance->m_Generated = 1;
            *out_instance = instance;
        }
        else
        {
            Delete(collection, instance, false);
        }

        return result;
    }

    Result Spawn(HCollection hcollection, HPrototype proto, const char *prototype_name, dmhash_t id, HPropertyContainer property_container, const Point3& position, const Quat& rotation, const Vector3& scale, HInstance* out_instance)
    {
        if (!out_instance)
            return RESULT_INVALID_OPERATION;

        *out_instance = 0;
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return RESULT_INVALID_INSTANCE;

        Instance* instance = 0;
        Result result = SpawnInternal(collection, proto, prototype_name, id, property_container, position, rotation, scale, &instance);
        *out_instance = GetInstanceHandle(collection, instance);
        return result;
    }

    static void Unlink(Collection* collection, Instance* instance)
    {
        // Unlink "me" from parent
        if (collection->m_ParentIndices[instance->m_Index] != INVALID_INSTANCE_INDEX)
        {
            assert(instance->m_Depth > 0);
            Instance* parent = collection->m_Instances[collection->m_ParentIndices[instance->m_Index]];
            uint32_t index = parent->m_FirstChildIndex;
            Instance* prev_child = 0;
            while (index != INVALID_INSTANCE_INDEX)
            {
                Instance* child = collection->m_Instances[index];
                if (child == instance)
                {
                    if (prev_child)
                        prev_child->m_SiblingIndex = child->m_SiblingIndex;
                    else
                        parent->m_FirstChildIndex = child->m_SiblingIndex;

                    break;
                }

                prev_child = child;
                index = collection->m_Instances[index]->m_SiblingIndex;
            }
            instance->m_SiblingIndex = INVALID_INSTANCE_INDEX;
            collection->m_ParentIndices[instance->m_Index] = INVALID_INSTANCE_INDEX;
        }
    }

    static void MoveUp(Collection* collection, Instance* instance)
    {
        /*
         * Move instance up in hierarchy
         */

        assert(instance->m_Depth > 0);
        EraseSwapLevelIndex(collection, instance);
        instance->m_Depth--;
        InsertInstanceInLevelIndex(collection, instance);
    }

    static void MoveAllUp(Collection* collection, Instance* instance)
    {
        /*
         * Move all children up in hierarchy
         */

        uint32_t index = instance->m_FirstChildIndex;
        while (index != INVALID_INSTANCE_INDEX)
        {
            Instance* child = collection->m_Instances[index];
            // NOTE: This assertion is only valid if we processes the tree depth first
            // The order of MoveAllUp and MoveUp below is imperative
            // NOTE: This assert is not possible when moving more than a single step. TODO: ?
            //assert(child->m_Depth == instance->m_Depth + 1);
            MoveAllUp(collection, child);
            MoveUp(collection, child);
            index = collection->m_Instances[index]->m_SiblingIndex;
        }
    }

    static void ReparentChildNodes(Collection* collection, Instance* instance)
    {
        // Reparent child nodes
        uint32_t index = instance->m_FirstChildIndex;
        while (index != INVALID_INSTANCE_INDEX)
        {
            Instance* child = collection->m_Instances[index];
            assert(collection->m_ParentIndices[child->m_Index] == instance->m_Index);
            collection->m_ParentIndices[child->m_Index] = collection->m_ParentIndices[instance->m_Index];
            index = collection->m_Instances[index]->m_SiblingIndex;
        }

        // Add child nodes to parent
        if (collection->m_ParentIndices[instance->m_Index] != INVALID_INSTANCE_INDEX)
        {
            Instance* parent = collection->m_Instances[collection->m_ParentIndices[instance->m_Index]];
            uint32_t index = parent->m_FirstChildIndex;
            Instance* child = 0;
            while (index != INVALID_INSTANCE_INDEX)
            {
                child = collection->m_Instances[index];
                index = collection->m_Instances[index]->m_SiblingIndex;
            }

            // Child is last child if present
            if (child)
            {
                assert(child->m_SiblingIndex == INVALID_INSTANCE_INDEX);
                child->m_SiblingIndex = instance->m_FirstChildIndex;
            }
            else
            {
                assert(parent->m_FirstChildIndex == INVALID_INSTANCE_INDEX);
                parent->m_FirstChildIndex = instance->m_FirstChildIndex;
            }
        }
    }

    static Result CollectionSpawnFromDescInternal(Collection* collection, dmGameObjectDDF::CollectionDesc* collection_desc, 
        const char* id_prefix, InstancePropertyContainers *property_containers, InstanceIdMap *id_mapping, dmTransform::Transform const &transform)
    {
        // Path prefix for collection objects
        char root_path[32];
        HashState64 prefixHashState;
        dmHashInit64(&prefixHashState, true);
        if (!id_prefix)
        {
            GenerateUniqueCollectionInstanceId(collection, root_path, sizeof(root_path));
            dmHashUpdateBuffer64(&prefixHashState, root_path, strlen(root_path));
        }
        else
        {
            if (id_prefix[0] != *ID_SEPARATOR)
            {
                dmLogError("The id_prefix must start with the path specifier '%s', in this case: \"%s%s\"", ID_SEPARATOR, ID_SEPARATOR, id_prefix);
                return RESULT_IDENTIFIER_INVALID;
            }
            dmHashUpdateBuffer64(&prefixHashState, id_prefix, strlen(id_prefix));
        }

        // table for output ids
        uint32_t instance_count = collection_desc->m_Instances.m_Count;
        id_mapping->SetCapacity(dmMath::Max(1U, instance_count / 3), instance_count);

        dmArray<Instance*> new_instances;
        new_instances.SetCapacity(collection_desc->m_Instances.m_Count);

        Result result = RESULT_OK;

        for (uint32_t i = 0; i < collection_desc->m_Instances.m_Count; ++i)
        {
            const dmGameObjectDDF::InstanceDesc& instance_desc = collection_desc->m_Instances[i];
            Prototype* proto = 0x0;
            dmResource::HFactory factory = collection->m_Factory;
            dmGameObject::Instance* instance = 0x0;

            if (instance_desc.m_Prototype)
            {
                dmResource::Result error = dmResource::Get(factory, instance_desc.m_Prototype, (void**)&proto);
                if (error == dmResource::RESULT_OK) {
                    instance = dmGameObject::NewInstance(collection, proto, instance_desc.m_Prototype);
                    if (instance == 0) {
                        dmResource::Release(factory, proto);
                        result = RESULT_OUT_OF_RESOURCES;
                        break;
                    }
                }
            }

            if (!instance)
                continue;

            instance->m_Generated = 1;

            // support legacy pipeline which outputs 0 for Scale3 and scale in Scale
            Vector3 scale = instance_desc.m_Scale3;
            if (scale.getX() == 0 && scale.getY() == 0 && scale.getZ() == 0)
                    scale = Vector3(instance_desc.m_Scale, instance_desc.m_Scale, instance_desc.m_Scale);

            collection->m_LocalTransforms[instance->m_Index] = dmTransform::Transform(Vector3(instance_desc.m_Position), instance_desc.m_Rotation, scale);
            dmHashClone64(&instance->m_CollectionPathHashState, &prefixHashState, true);

            const char* path_end = strrchr(instance_desc.m_Id, *ID_SEPARATOR);
            if (path_end == 0x0) {
                dmLogError("The id of %s has an incorrect format, missing path specifier.", instance_desc.m_Id);
                result = RESULT_IDENTIFIER_INVALID;
            } else {
                dmHashUpdateBuffer64(&instance->m_CollectionPathHashState, instance_desc.m_Id, path_end - instance_desc.m_Id + 1);
            }

            // Construct the full new path id and store in the id mapping table (mapping from prefixless
            // to with the root_path or id_prefix added)
            HashState64 new_id_hs;
            dmHashClone64(&new_id_hs, &prefixHashState, true);
            dmHashUpdateBuffer64(&new_id_hs, instance_desc.m_Id, strlen(instance_desc.m_Id));
            dmhash_t new_id = dmHashFinal64(&new_id_hs);
            dmhash_t id = dmHashBuffer64(instance_desc.m_Id, strlen(instance_desc.m_Id));
            id_mapping->Put(id, new_id);
            new_instances.Push(instance);

            Result r = dmGameObject::SetIdentifier(collection, instance, new_id);
            if (r != dmGameObject::RESULT_OK)
            {
                result = r;
                if (r == RESULT_IDENTIFIER_IN_USE)
                {
                    dmLogError("Unable to set identifier %s%s. Identifier already in use.", id_prefix ? id_prefix : root_path, instance_desc.m_Id);
                }
                else
                {
                    dmLogError("Unable to set identifier %s%s. %s", id_prefix ? id_prefix : root_path, instance_desc.m_Id, dmHashReverseSafe64(new_id));
                }
            }
        }
        dmHashRelease64(&prefixHashState);

        if (result == RESULT_OK)
        {
            // Setup hierarchy
            for (uint32_t i = 0; i < collection_desc->m_Instances.m_Count; ++i)
            {
                const dmGameObjectDDF::InstanceDesc& instance_desc = collection_desc->m_Instances[i];

                dmhash_t *parent_id = id_mapping->Get(dmHashString64(instance_desc.m_Id));
                assert(parent_id);

                dmGameObject::Instance* parent = dmGameObject::GetInstanceFromIdentifier(collection, *parent_id);
                assert(parent);

                for (uint32_t j = 0; j < instance_desc.m_Children.m_Count; ++j)
                {
                    dmhash_t child_id = dmGameObject::GetAbsoluteIdentifier(parent, instance_desc.m_Children[j]);

                    // It is not always the case that 'parent' has had the path prefix prepended to its id, so it is necessary
                    // to see if a remapping exists.
                    dmhash_t *new_id = id_mapping->Get(child_id);
                    if (new_id)
                    {
                        child_id = *new_id;
                    }

                    dmGameObject::Instance* child = dmGameObject::GetInstanceFromIdentifier(collection, child_id);
                    if (child)
                    {
                        dmGameObject::Result r = dmGameObject::SetParent(collection, child, parent);
                        if (r != dmGameObject::RESULT_OK)
                        {
                            dmLogError("Unable to set '%s' as parent to '%s': %s", instance_desc.m_Id, instance_desc.m_Children[j], GetResultLiteral(r));
                            result = r;
                        }
                    }
                    else
                    {
                        dmLogError("Child not found: %s", instance_desc.m_Children[j]);
                        result = RESULT_CHILD_NOT_FOUND;
                    }
                }
            }
        }

        // Exit point 1: Before components are created.
        if (result != RESULT_OK)
        {
            for (uint32_t i=0;i!=new_instances.Size();i++)
            {
                ReleaseIdentifier(collection, new_instances[i]);
                UndoNewInstance(collection, new_instances[i]);
            }
            id_mapping->Clear();
            return result;
        }

        // Update the transform for all parent-less objects
        for (uint32_t i=0;i!=new_instances.Size();i++)
        {
            if (!GetParent(collection, new_instances[i]))
            {
                collection->m_LocalTransforms[new_instances[i]->m_Index] = dmTransform::Mul(transform, collection->m_LocalTransforms[new_instances[i]->m_Index]);
            }

            // world transforms need to be up to date in time for the script init calls
            collection->m_WorldTransforms[new_instances[i]->m_Index] = dmTransform::ToMatrix4(collection->m_LocalTransforms[new_instances[i]->m_Index]);
        }

        // Create components and set properties
        //
        // First set properties from the collection definition
        // Then look if there are any properties in the supplied property_buffers for the instance

        // After this point, instances are either removed (through undo) on error, or added
        // to the 'created' array from which they can be deleted on error.
        dmArray<Instance*> created;
        created.SetCapacity(collection_desc->m_Instances.m_Count);

        for (uint32_t i = 0; i < collection_desc->m_Instances.m_Count; ++i)
        {
            const dmGameObjectDDF::InstanceDesc& instance_desc = collection_desc->m_Instances[i];

            dmhash_t *instance_id = id_mapping->Get(dmHashString64(instance_desc.m_Id));
            assert(instance_id);

            dmGameObject::Instance* instance = dmGameObject::GetInstanceFromIdentifier(collection, *instance_id);
            bool success = dmGameObject::CreateComponents(collection, instance) == CREATE_RESULT_OK;
            if (success) {
                created.Push(instance);
                // Set properties
                uint32_t component_instance_data_index = 0;
                Prototype::Component* components = GetPrototype(collection, instance)->m_Components;
                uint32_t comp_count = GetPrototype(collection, instance)->m_ComponentCount;
                for (uint32_t comp_i = 0; comp_i < comp_count; ++comp_i)
                {
                    Prototype::Component& component = components[comp_i];
                    ComponentType* type = component.m_Type;
                    if (type->m_SetPropertiesFunction != 0x0)
                    {
                        if (!type->m_InstanceHasUserData)
                        {
                            DM_HASH_REVERSE_MEM(hash_ctx, 256);
                            dmLogError("Unable to set properties for the component '%s' in game object '%s' in collection '%s' since it has no ability to store them.", dmHashReverseSafe64Alloc(&hash_ctx, component.m_Id), instance_desc.m_Id, collection_desc->m_Name);
                            result = RESULT_INVALID_PROPERTIES;
                            break;
                        }

                        HPropertyContainer ddf_properties = 0x0;
                        uint32_t comp_prop_count = instance_desc.m_ComponentProperties.m_Count;
                        for (uint32_t prop_i = 0; prop_i < comp_prop_count; ++prop_i)
                        {
                            const dmGameObjectDDF::ComponentPropertyDesc& comp_prop = instance_desc.m_ComponentProperties[prop_i];
                            if (dmHashString64(comp_prop.m_Id) == component.m_Id)
                            {
                                ddf_properties = PropertyContainerCreateFromDDF(&comp_prop.m_PropertyDecls);
                                if (ddf_properties == 0x0)
                                {
                                    DM_HASH_REVERSE_MEM(hash_ctx, 256);
                                    dmLogError("Could not read properties parameters for the component '%s' in game object '%s' in collection '%s'.", dmHashReverseSafe64Alloc(&hash_ctx, component.m_Id), instance_desc.m_Id, collection_desc->m_Name);
                                    result = RESULT_INVALID_PROPERTIES;
                                }
                                break;
                            }
                        }

                        HPropertyContainer lua_properties = 0x0;
                        HPropertyContainer* instance_properties = property_containers->Get(dmHashString64(instance_desc.m_Id));
                        if (instance_properties != 0x0)
                        {
                            if (strcmp(type->m_Name, "scriptc") == 0)
                            {
                                // TODO: Investigate if it's enough to have one property set, (to save time/memory)
                                // and only register the Free function once (letting the first instance "own" it)
                                lua_properties = PropertyContainerCopy(*instance_properties);
                            }
                        }

                        if (result != RESULT_OK)
                        {
                            PropertyContainerDestroy(lua_properties);
                            PropertyContainerDestroy(ddf_properties);
                            break;
                        }

                        HPropertyContainer properties = 0x0;
                        if (ddf_properties != 0x0 && lua_properties !=0x0)
                        {
                            properties = PropertyContainerMerge(ddf_properties, lua_properties);
                            PropertyContainerDestroy(lua_properties);
                            PropertyContainerDestroy(ddf_properties);
                            if (properties == 0x0)
                            {
                                DM_HASH_REVERSE_MEM(hash_ctx, 256);
                                dmLogError("Could not merge properties parameters for the component '%s' in game object '%s' in collection '%s'", dmHashReverseSafe64Alloc(&hash_ctx, component.m_Id), instance_desc.m_Id, collection_desc->m_Name);
                                result = RESULT_INVALID_PROPERTIES;
                                break;
                            }
                        }
                        else
                        {
                            properties = ddf_properties ? ddf_properties : lua_properties;
                        }

                        ComponentSetPropertiesParams params;
                        params.m_Instance = GetInstanceHandle(collection, instance);

                        if (properties != 0x0)
                        {
                            params.m_PropertySet.m_GetPropertyCallback = PropertyContainerGetPropertyCallback;
                            params.m_PropertySet.m_FreeUserDataCallback = PropertyContainerDestroyCallback;
                            params.m_PropertySet.m_UserData = (uintptr_t)properties;
                        }

                        uintptr_t* component_instance_data = &instance->m_ComponentInstanceUserData[component_instance_data_index];
                        params.m_UserData = component_instance_data;

                        DM_MEMORY_SCOPE_DYN(type->m_MemoryScope);
                        PropertyResult r = type->m_SetPropertiesFunction(params);
                        if (r != PROPERTY_RESULT_OK)
                        {
                            DM_HASH_REVERSE_MEM(hash_ctx, 256);
                            dmLogError("Could not load properties for component '%s' when spawning '%s' in collection '%s'.", dmHashReverseSafe64Alloc(&hash_ctx, component.m_Id), instance_desc.m_Id, collection_desc->m_Name);
                            PropertyContainerDestroy(properties);
                            result = RESULT_INVALID_PROPERTIES;
                            break;
                        }
                    }
                    if (component.m_Type->m_InstanceHasUserData)
                        ++component_instance_data_index;
                }
            } else {
                ReparentChildNodes(collection, instance);
                Unlink(collection, instance);
                MoveAllUp(collection, instance);

                ReleaseIdentifier(collection, instance);
                UndoNewInstance(collection, instance);
                result = RESULT_UNABLE_TO_CREATE_COMPONENTS;
            }
        }

        if (result == RESULT_OK)
        {
            for (uint32_t i=0;i!=created.Size();i++)
            {
                if (!InitInstance(collection, created[i]))
                {
                    DM_HASH_REVERSE_MEM(hash_ctx, 256);
                    dmLogError("Could not initialize instance '%s' in collection '%s'.", dmHashReverseSafe64Alloc(&hash_ctx, created[i]->m_Identifier), collection_desc->m_Name);
                    result = RESULT_UNABLE_TO_INIT_INSTANCE;
                    break;
                }
            }
        }

        if (result != RESULT_OK)
        {
            // Fail cleanup
            for (uint32_t i=0;i!=created.Size();i++)
                dmGameObject::Delete(collection, created[i], false);
            id_mapping->Clear();
            return result;
        }

        for (uint32_t i=0;i!=created.Size();i++)
        {
            AddToUpdate(collection, created[i]);
        }

        return result;
    }

    Result SpawnFromCollection(HCollection hcollection, HCollectionDesc collection_desc, const char* id_prefix, 
        InstancePropertyContainers *property_containers,
        const Point3& position, const Quat& rotation, const Vector3& scale,
        InstanceIdMap *out_instances)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return RESULT_INVALID_INSTANCE;
        dmTransform::Transform transform;
        transform.SetTranslation(Vector3(position));
        transform.SetRotation(rotation);
        transform.SetScale(scale);

        return CollectionSpawnFromDescInternal(collection, (dmGameObjectDDF::CollectionDesc*)collection_desc, id_prefix, property_containers, out_instances, transform);
    }

    HGameObject Spawn(HCollection hcollection, HPrototype proto, const char* prototype_name, dmhash_t id, HPropertyContainer property_container, const Point3& position, const Quat& rotation, const Vector3& scale)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return 0;
        if (proto == 0x0) {
            dmLogError("No prototype to spawn from.");
            return 0;
        }

        Instance* instance;
        Result result = SpawnInternal(collection, proto, prototype_name, id, property_container, position, rotation, scale, &instance);
        if (result != RESULT_OK) {
            dmLogError("Could not spawn an instance of prototype %s.", prototype_name);
            return 0;
        }

        return GetInstanceHandle(collection, instance);
    }

    static void MoveDown(Collection* collection, Instance* instance)
    {
        /*
         * Move instance down in hierarchy
         */

        assert(instance->m_Depth < MAX_HIERARCHICAL_DEPTH - 1);
        EraseSwapLevelIndex(collection, instance);
        instance->m_Depth++;
        InsertInstanceInLevelIndex(collection, instance);
    }

    static void MoveAllDown(Collection* collection, Instance* instance)
    {
        /*
         * Move all children down in hierarchy
         */

        uint32_t index = instance->m_FirstChildIndex;
        while (index != INVALID_INSTANCE_INDEX)
        {
            Instance* child = collection->m_Instances[index];
            // NOTE: This assertion is only valid if we processes the tree depth first
            // The order of MoveAllUp and MoveUp below is imperative
            // NOTE: This assert is not possible when moving more than a single step. TODO: ?
            //assert(child->m_Depth == instance->m_Depth + 1);
            MoveAllDown(collection, child);
            MoveDown(collection, child);
            index = collection->m_Instances[index]->m_SiblingIndex;
        }
    }

    static bool InitComponents(Collection* collection, Instance* instance)
    {
        uint32_t next_component_instance_data = 0;
        Prototype* prototype = GetPrototype(collection, instance);
        bool init_result = true;
        for (uint32_t i = 0; i < prototype->m_ComponentCount; ++i)
        {
            Prototype::Component* component = &prototype->m_Components[i];
            ComponentType* component_type = component->m_Type;

            uintptr_t* component_instance_data = 0;
            if (component_type->m_InstanceHasUserData)
            {
                component_instance_data = &instance->m_ComponentInstanceUserData[next_component_instance_data++];
            }
            assert(next_component_instance_data <= instance->m_ComponentInstanceUserDataCount);

            if (component_type->m_InitFunction)
            {
                ComponentInitParams params;
                params.m_Collection = collection->m_HCollection;
                params.m_Instance = GetInstanceHandle(collection, instance);
                params.m_World = collection->m_ComponentWorlds[component->m_TypeIndex];
                params.m_Context = component_type->m_Context;
                params.m_UserData = component_instance_data;
                DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
                CreateResult result = component_type->m_InitFunction(params);
                if (result != CREATE_RESULT_OK)
                {
                    init_result = false;
                }
            }
        }
        return init_result;
    }

    static bool InitInstance(Collection* collection, Instance* instance)
    {
        if (instance)
        {
            if (instance->m_Initialized)
            {
                dmLogWarning("Instance '%s' is initialized twice, this may lead to undefined behaviour.", dmHashReverseSafe64(instance->m_Identifier));
            }
            else
            {
                instance->m_Initialized = 1;
            }

            assert(collection->m_Instances[instance->m_Index] == instance);

            // Update world transforms since some components might need them in their init-callback
            Matrix4* trans = &collection->m_WorldTransforms[instance->m_Index];
            if (collection->m_ParentIndices[instance->m_Index] == INVALID_INSTANCE_INDEX)
            {
                *trans = dmTransform::ToMatrix4(collection->m_LocalTransforms[instance->m_Index]);
            }
            else
            {
                const Matrix4* parent_trans = &collection->m_WorldTransforms[collection->m_ParentIndices[instance->m_Index]];
                *trans = (*parent_trans) * dmTransform::ToMatrix4(collection->m_LocalTransforms[instance->m_Index]);
            }
            return InitComponents(collection, instance);
        }

        return true;
    }

    static bool DispatchMessages(Collection* collection, dmMessage::HSocket* sockets, uint32_t socket_count);


    bool IsCollectionInitialized(Collection* collection)
    {
        return collection->m_Initialized;
    }

    static bool InitCollection(Collection* collection)
    {
        DM_PROFILE("Init");
        assert(collection->m_InUpdate == 0 && "Initializing instances during Update(.) is not permitted");

        // Update transform cache
        UpdateTransforms(collection);

        bool result = true;
        // Mark the live instances before callbacks so instances spawned from an
        // init callback are not initialized as part of this pass.
        uint32_t last_instance_index = 0;
        bool has_instances = false;
        for (uint32_t level = 0; level < MAX_HIERARCHICAL_DEPTH; ++level)
        {
            const dmArray<uint32_t>& indices = collection->m_LevelIndices[level];
            for (uint32_t i = 0; i < indices.Size(); ++i)
            {
                uint32_t instance_index = indices[i];
                collection->m_Instances[instance_index]->m_InitSnapshot = 1;
                last_instance_index = dmMath::Max(last_instance_index, instance_index);
                has_instances = true;
            }
        }

        uint32_t instance_count = has_instances ? last_instance_index + 1 : 0;
        for (uint32_t i = 0; i < instance_count; ++i)
        {
            Instance* instance = collection->m_Instances[i];
            if (instance && instance->m_InitSnapshot && !InitInstance(collection, instance))
            {
                result = false;
            }
        }
        for (uint32_t i = 0; i < instance_count; ++i)
        {
            Instance* instance = collection->m_Instances[i];
            if (instance && instance->m_InitSnapshot)
            {
                instance->m_InitSnapshot = 0;
                if (!DoAddToUpdate(collection, instance))
                {
                    result = false;
                }
            }
        }
        dmMessage::HSocket sockets[] = {collection->m_ComponentSocket, collection->m_FrameSocket};
        if (!DispatchMessages(collection, sockets, 2))
            result = false;

        collection->m_Initialized = 1;
        return result;
    }

    bool Init(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        return collection ? InitCollection(collection) : false;
    }

    static bool FinalComponents(Collection* collection, Instance* instance)
    {
        uint32_t next_component_instance_data = 0;
        Prototype* prototype = GetPrototype(collection, instance);
        for (uint32_t i = 0; i < prototype->m_ComponentCount; ++i)
        {
            Prototype::Component* component = &prototype->m_Components[i];
            ComponentType* component_type = component->m_Type;
            assert(component_type);

            uintptr_t* component_instance_data = 0;
            if (component_type->m_InstanceHasUserData)
            {
                component_instance_data = &instance->m_ComponentInstanceUserData[next_component_instance_data++];
            }
            assert(next_component_instance_data <= instance->m_ComponentInstanceUserDataCount);

            if (component_type->m_FinalFunction)
            {
                ComponentFinalParams params;
                params.m_Collection = collection->m_HCollection;
                params.m_Instance = GetInstanceHandle(collection, instance);
                params.m_World = collection->m_ComponentWorlds[component->m_TypeIndex];
                params.m_Context = component_type->m_Context;
                params.m_UserData = component_instance_data;
                DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
                CreateResult result = component_type->m_FinalFunction(params);
                if (result != CREATE_RESULT_OK)
                {
                    return false;
                }
            }
        }
        return true;
    }

    static bool FinalInstance(Collection* collection, Instance* instance)
    {
        if (instance)
        {
            if (instance->m_Initialized)
                instance->m_Initialized = 0;
            else
                dmLogWarning("%s", "Instance is finalized without being initialized, this may lead to undefined behaviour.");

            assert(collection->m_Instances[instance->m_Index] == instance);
            return FinalComponents(collection, instance);
        }

        return true;
    }

    static bool FinalCollection(Collection* collection)
    {
        DM_PROFILE("Final");
        assert(collection->m_InUpdate == 0 && "Finalizing instances during Update(.) is not permitted");

        bool result = true;
        uint32_t instance_span = GetInstanceSpan(collection);
        for (uint32_t i = 0; i < instance_span; ++i)
        {
            Instance* instance = collection->m_Instances[i];
            if (instance != 0x0 && instance->m_Initialized && ! FinalInstance(collection, instance))
            {
                result = false;
            }
        }

        collection->m_Initialized = 0;
        return result;
    }

    bool Final(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        return collection ? FinalCollection(collection) : false;
    }

    void Delete(Collection* collection, Instance* instance, bool recursive)
    {
        assert(collection->m_Instances[instance->m_Index] == instance);

        // NOTE: Do not add for delete twice.
        if (instance->m_ToBeDeleted)
            return;

        // NOTE: No point in deleting when the collection is being deleted
        // Actually dangerous, since we can be anywhere in the sequential game object destruction
        if (collection->m_ToBeDeleted)
            return;

        // If recursive, Delete child hierarchy recursively, child to parent order (leaf first).
        if(recursive)
        {
            uint32_t childIndex = instance->m_FirstChildIndex;
            while (childIndex != INVALID_INSTANCE_INDEX)
            {
                Instance* child = collection->m_Instances[childIndex];
                assert(collection->m_ParentIndices[child->m_Index] == instance->m_Index);
                childIndex = child->m_SiblingIndex;
                Delete(collection, child, true);
            }
        }

        // Delete instance
        instance->m_ToBeDeleted = 1;

        uint32_t index = instance->m_Index;
        uint32_t tail = collection->m_InstancesToDeleteTail;
        if (tail != INVALID_INSTANCE_INDEX) {
            Instance* tail_instance = collection->m_Instances[tail];
            tail_instance->m_NextToDelete = index;
        } else {
            collection->m_InstancesToDeleteHead = index;
        }
        collection->m_InstancesToDeleteTail = index;
    }

    void Delete(HCollection hcollection, HGameObject hinstance, bool recursive)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        Instance* instance = GetInstanceFromHandle(collection, hinstance);
        if (instance)
            Delete(collection, instance, recursive);
    }

    static void RemoveFromAddToUpdate(Collection* collection, Instance* instance)
    {
        uint32_t index = instance->m_Index;
        assert(collection->m_InstancesToAddTail == index || instance->m_NextToAdd != INVALID_INSTANCE_INDEX);
        uint32_t* prev_index_ptr = &collection->m_InstancesToAddHead;
        uint32_t prev_index = *prev_index_ptr;
        while (prev_index != index) {
            prev_index_ptr = &collection->m_Instances[prev_index]->m_NextToAdd;
            if (collection->m_InstancesToAddTail == *prev_index_ptr) {
                collection->m_InstancesToAddTail = prev_index;
            }
            prev_index = *prev_index_ptr;
        }
        *prev_index_ptr = instance->m_NextToAdd;
        if (prev_index_ptr == &collection->m_InstancesToAddHead && *prev_index_ptr == INVALID_INSTANCE_INDEX) { // If we unlinked the last item
            collection->m_InstancesToAddTail = INVALID_INSTANCE_INDEX;
        }
        instance->m_NextToAdd = INVALID_INSTANCE_INDEX;
        instance->m_ToBeAdded = 0;
    }

    static void DoDeleteInstance(Collection* collection, Instance* instance)
    {
        DM_PROFILE("DoDeleteInstance");
        CancelAnimations(collection, GetInstanceHandle(collection, instance));
        if (instance->m_ToBeAdded) {
            RemoveFromAddToUpdate(collection, instance);
        }
        dmResource::HFactory factory = collection->m_Factory;
        Prototype* prototype = GetPrototype(collection, instance);
        DestroyComponents(collection, instance);

        dmHashRelease64(&instance->m_CollectionPathHashState);
        if(instance->m_Generated)
        {
            dmScript::ReleaseHash(dmScript::GetLuaState(g_ScriptContext), instance->m_Identifier);
        }

        if (instance->m_IdentifierIndex < collection->m_InstanceIdPool.Capacity())
        {
            // The identifier (hash) for this gameobject comes from the pool!
            ReleaseInstanceIndex(instance->m_IdentifierIndex, collection);
        }
        ReleaseIdentifier(collection, instance);

        assert(collection->m_LevelIndices[instance->m_Depth].Size() > 0);
        assert(instance->m_LevelIndex < collection->m_LevelIndices[instance->m_Depth].Size());

        ReparentChildNodes(collection, instance);

        // Unlink "me" from parent
        Unlink(collection, instance);
        EraseSwapLevelIndex(collection, instance);
        MoveAllUp(collection, instance);

        if (instance->m_FirstChildIndex != INVALID_INSTANCE_INDEX)
        {
            collection->m_DirtyTransforms = 1;
        }

        if (prototype != &EMPTY_PROTOTYPE)
            dmResource::Release(factory, prototype);
        collection->m_InstanceIndices.Push(instance->m_Index);
        collection->m_Instances[instance->m_Index] = 0;

        // Erase from input stack
        HGameObject hinstance = GetInstanceHandle(collection, instance);
        bool found_instance = false;
        for (uint32_t i = 0; i < collection->m_InputFocusStack.Size(); ++i)
        {
            if (collection->m_InputFocusStack[i] == hinstance)
            {
                found_instance = true;
            }
            if (found_instance)
            {
                if (i < collection->m_InputFocusStack.Size() - 1)
                {
                    collection->m_InputFocusStack[i] = collection->m_InputFocusStack[i+1];
                }
            }
        }
        if (found_instance)
        {
            collection->m_InputFocusStack.Pop();
        }

        ReleaseEulerRotation(collection, hinstance);
        DeallocInstance(instance);

        assert(collection->m_IDToInstance.Size() <= collection->m_InstanceIndices.Size());
    }

    void DeleteAll(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return;
        uint32_t instance_span = GetInstanceSpan(collection);
        for (uint32_t i = 0; i < instance_span; ++i)
        {
            Instance* instance = collection->m_Instances[i];
            if (instance)
            {
                Delete(collection, instance, false);
            }
        }
    }

    Result SetIdentifier(Collection* collection, Instance* instance, const char* identifier)
    {
        dmhash_t id = dmHashBuffer64(identifier, strlen(identifier));
        return SetIdentifier(collection, instance, id);
    }

    Result SetIdentifier(HCollection hcollection, HInstance hinstance, const char* identifier)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        Instance* instance = GetInstanceFromHandle(collection, hinstance);
        return instance ? SetIdentifier(collection, instance, identifier) : RESULT_INVALID_INSTANCE;
    }

    dmhash_t GetIdentifier(HGameObject hinstance)
    {
        Instance* instance = GetInstanceFromHandle(hinstance);
        return instance ? instance->m_Identifier : 0;
    }

    dmhash_t GetAbsoluteIdentifier(Instance* instance, const char* identifier)
    {
        return GetAbsoluteIdentifier(instance, identifier, strlen(identifier));
    }

    dmhash_t GetAbsoluteIdentifier(Instance* instance, const char* identifier, uint32_t length)
    {
        // check for global id (/foo/bar)
        if (*identifier == *ID_SEPARATOR)
        {
            return dmHashBuffer64(identifier, length);
        }
        else
        {
            // Make a copy of the state.
            HashState64 tmp_state;
            dmHashClone64(&tmp_state, &instance->m_CollectionPathHashState, false);
            dmHashUpdateBuffer64(&tmp_state, identifier, length);
            return dmHashFinal64(&tmp_state);
        }
    }

    dmhash_t GetAbsoluteIdentifier(HGameObject hinstance, const char* identifier)
    {
        Instance* instance = GetInstanceFromHandle(hinstance);
        return instance && identifier ? GetAbsoluteIdentifier(instance, identifier) : 0;
    }

    static HGameObject GetInstanceHandleFromIdentifier(Collection* collection, dmhash_t identifier)
    {
        if (!collection)
            return 0;

        HGameObject* hinstance = collection->m_IDToInstance.Get(identifier);
        return hinstance ? *hinstance : 0;
    }

    Instance* GetInstanceFromIdentifier(Collection* collection, dmhash_t identifier)
    {
        return GetInstanceFromHandle(collection, GetInstanceHandleFromIdentifier(collection, identifier));
    }

    HGameObject GetInstanceFromIdentifier(HCollection hcollection, dmhash_t identifier)
    {
        return GetInstanceHandleFromIdentifier(GetCollectionFromHandle(hcollection), identifier);
    }

    bool IsValid(HGameObject instance)
    {
        return GetInstanceFromHandle(instance) != 0;
    }

    Result GetComponentIndex(Collection* collection, Instance* instance, dmhash_t component_id, uint16_t* component_index)
    {
        assert(instance != 0x0);
        Prototype* prototype = GetPrototype(collection, instance);
        for (uint32_t i = 0; i < prototype->m_ComponentCount; ++i)
        {
            Prototype::Component* component = &prototype->m_Components[i];
            if (component->m_Id == component_id)
            {
                *component_index = (uint16_t)i;
                return RESULT_OK;
            }
        }
        return RESULT_COMPONENT_NOT_FOUND;
    }

    Result GetComponentIndex(HInstance hinstance, dmhash_t component_id, uint16_t* component_index)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        if (instance)
            return GetComponentIndex(collection, instance, component_id, component_index);
        if (component_index)
            *component_index = 0;
        return RESULT_INVALID_INSTANCE;
    }

    Result GetComponentId(Collection* collection, Instance* instance, uint16_t component_index, dmhash_t* component_id)
    {
        assert(instance != 0x0);
        Prototype* prototype = GetPrototype(collection, instance);
        if (component_index < prototype->m_ComponentCount)
        {
            *component_id = prototype->m_Components[component_index].m_Id;
            return RESULT_OK;
        }
        return RESULT_COMPONENT_NOT_FOUND;
    }

    Result GetComponentId(HGameObject hinstance, uint16_t component_index, dmhash_t* component_id)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        if (instance)
            return GetComponentId(collection, instance, component_index, component_id);
        if (component_id)
            *component_id = 0;
        return RESULT_INVALID_INSTANCE;
    }

    dmMessage::URL GetComponentURL(HCollection hcollection, HGameObject owner, uint16_t component_index)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        Instance* instance = GetInstanceFromHandle(collection, owner);
        assert(instance);
        const Prototype* prototype = GetPrototype(collection, instance);
        assert(component_index < prototype->m_ComponentCount);

        dmMessage::URL url;
        url.m_Socket = collection->m_ComponentSocket;
        url.m_Path = instance->m_Identifier;
        url.m_Fragment = prototype->m_Components[component_index].m_Id;
        return url;
    }

    Result GetComponent(Collection* collection, Instance* instance, dmhash_t component_id, uint32_t* component_type, HComponent* out_component, HComponentWorld* out_world)
    {
        // TODO: We should probably not store user-data sparse.
        // A lot of loops just to find user-data such as the code below
        assert(instance != 0x0);
        const Prototype::Component* components = GetPrototype(collection, instance)->m_Components;
        uint32_t n = GetPrototype(collection, instance)->m_ComponentCount;
        uint32_t component_instance_data = 0;
        for (uint32_t i = 0; i < n; ++i)
        {
            const Prototype::Component* component = &components[i];
            const ComponentType* type = component->m_Type;
            if (component->m_Id == component_id)
            {
                *component_type = component->m_TypeIndex;

                dmGameObject::HComponentInternal user_data = 0;
                if (type->m_InstanceHasUserData)
                {
                    user_data = instance->m_ComponentInstanceUserData[component_instance_data];
                }

                dmGameObject::HComponentWorld world = 0;
                if (type->m_GetFunction || (out_world != 0))
                {
                    world = collection->m_ComponentWorlds[component->m_TypeIndex];
                }

                if (type->m_GetFunction)
                {
                    ComponentGetParams params = {world, user_data};
                    DM_MEMORY_SCOPE_DYN(type->m_MemoryScope);
                    *out_component = (dmGameObject::HComponent)type->m_GetFunction(params);
                }
                else
                {
                    *out_component = (dmGameObject::HComponent)user_data;
                }

                if (out_world != 0)
                {
                    *out_world = world;
                }
                return RESULT_OK;
            }

            if (type->m_InstanceHasUserData)
            {
                component_instance_data++;
            }
        }

        return RESULT_COMPONENT_NOT_FOUND;
    }

    Result GetComponent(HGameObject hinstance, dmhash_t component_id, uint32_t* component_type, HComponent* out_component, HComponentWorld* out_world)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        if (instance)
            return GetComponent(collection, instance, component_id, component_type, out_component, out_world);
        if (component_type)
            *component_type = 0;
        if (out_component)
            *out_component = 0;
        if (out_world)
            *out_world = 0;
        return RESULT_INVALID_INSTANCE;
    }

    ComponentLookupResult GetComponentFromURL(HCollection hcollection, const dmMessage::URL& receiver,
                                              const char* component_ext, HComponent* out_component, HComponentWorld* out_world, const char** out_actual_type)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection || receiver.m_Socket != collection->m_ComponentSocket)
        {
            return COMPONENT_LOOKUP_WRONG_COLLECTION;
        }

        Instance* instance = GetInstanceFromIdentifier(collection, receiver.m_Path);
        if (!instance)
        {
            return COMPONENT_LOOKUP_INSTANCE_NOT_FOUND;
        }

        HComponent component;
        HComponentWorld world;
        uint32_t type_index;
        if (GetComponent(collection, instance, receiver.m_Fragment, &type_index, &component, &world) != RESULT_OK)
        {
            return COMPONENT_LOOKUP_COMPONENT_NOT_FOUND;
        }

        if (component_ext)
        {
            HResourceType resource_type;
            if (dmResource::GetTypeFromExtension(collection->m_Factory, component_ext, &resource_type) != dmResource::RESULT_OK)
            {
                return COMPONENT_LOOKUP_UNKNOWN_TYPE;
            }

            const ComponentType* type = &collection->m_Register->m_ComponentTypes[type_index];
            if (type->m_ResourceType != resource_type)
            {
                if (out_actual_type)
                {
                    *out_actual_type = type->m_Name;
                }

                return COMPONENT_LOOKUP_WRONG_TYPE;
            }
        }

        if (out_component)
        {
            *out_component = component;
        }

        if (out_world)
        {
            *out_world = world;
        }

        return COMPONENT_LOOKUP_OK;
    }

    void SetBone(Instance* instance, bool bone)
    {
        instance->m_Bone = bone;
        instance->m_Generated = 1;
    }

    bool IsBone(Instance* instance)
    {
        return instance->m_Bone;
    }

    void SetBone(HGameObject hinstance, bool bone)
    {
        Instance* instance = GetInstanceFromHandle(hinstance);
        if (instance)
            SetBone(instance, bone);
    }

    bool IsBone(HGameObject hinstance)
    {
        Instance* instance = GetInstanceFromHandle(hinstance);
        return instance ? IsBone(instance) : false;
    }

    static uint32_t DoSetBoneTransforms(Collection* collection, dmTransform::Transform* component_transform, uint32_t first_index, dmTransform::Transform* transforms, uint32_t transform_count)
    {
        if (transform_count == 0)
            return 0;
        uint32_t current_index = first_index;
        uint32_t count = 0;
        while (current_index != INVALID_INSTANCE_INDEX)
        {
            Instance* instance = collection->m_Instances[current_index];
            if (instance->m_Bone)
            {
                collection->m_LocalTransforms[instance->m_Index] = transforms[count++];
                if (component_transform && count == 1)
                {
                    collection->m_LocalTransforms[instance->m_Index] = dmTransform::Mul(*component_transform, collection->m_LocalTransforms[instance->m_Index]);
                }
                if (count < transform_count)
                {
                    count += DoSetBoneTransforms(collection, 0x0, instance->m_FirstChildIndex, &transforms[count], transform_count - count);
                }
                if (transform_count == count)
                {
                    return count;
                }
            }
            current_index = instance->m_SiblingIndex;
        }
        return count;
    }

    uint32_t SetBoneTransforms(HGameObject hinstance, dmTransform::Transform& component_transform, dmTransform::Transform* transforms, uint32_t transform_count)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        if (!instance)
            return 0;
        uint32_t count = DoSetBoneTransforms(collection, &component_transform, instance->m_Index, transforms, transform_count);
        collection->m_DirtyTransforms |= count > 0 ? 1 : 0;
        return count;
    }

    static void DeleteBones(Collection* collection, uint32_t first_index) {
        uint32_t current_index = first_index;
        while (current_index != INVALID_INSTANCE_INDEX) {
            Instance* instance = collection->m_Instances[current_index];
            if (instance->m_Bone && instance->m_ToBeDeleted == 0) {
                DeleteBones(collection, instance->m_FirstChildIndex);
                // Delete children first, to avoid any unnecessary re-parenting
                Delete(collection, instance, false);
            }
            current_index = instance->m_SiblingIndex;
        }
    }

    void DeleteBones(HGameObject hparent) {
        Collection* collection = 0;
        Instance* parent = GetInstanceFromHandle(hparent, &collection);
        if (parent)
            DeleteBones(collection, parent->m_FirstChildIndex);
    }

    struct DispatchMessagesContext
    {
        Collection* m_Collection;
        bool m_Success;
    };

    void DispatchMessagesFunction(dmMessage::Message* message, void* user_ptr)
    {
        DispatchMessagesContext* context = (DispatchMessagesContext*) user_ptr;
        Collection* collection = context->m_Collection;

        Instance* instance = GetInstanceFromIdentifier(collection, message->m_Receiver.m_Path);
        if (instance == 0x0)
        {
            DM_HASH_REVERSE_MEM(hash_ctx, 512);
            const dmMessage::URL* sender = &message->m_Sender;
            const char* socket_name = dmMessage::GetSocketName(sender->m_Socket);
            const char* path_name = dmHashReverseSafe64Alloc(&hash_ctx, sender->m_Path);
            const char* fragment_name = dmHashReverseSafe64Alloc(&hash_ctx, sender->m_Fragment);

            dmLogError("Instance '%s' could not be found when dispatching message '%s' sent from %s:%s#%s",
                        dmHashReverseSafe64Alloc(&hash_ctx, message->m_Receiver.m_Path),
                        dmHashReverseSafe64Alloc(&hash_ctx, message->m_Id),
                        socket_name, path_name, fragment_name);

            context->m_Success = false;
            return;
        }
        if (message->m_Descriptor != 0)
        {
            dmDDF::Descriptor* descriptor = (dmDDF::Descriptor*)message->m_Descriptor;
            if (descriptor == dmGameObjectDDF::AcquireInputFocus::m_DDFDescriptor)
            {
                dmGameObject::AcquireInputFocus(collection, instance);
                return;
            }
            else if (descriptor == dmGameObjectDDF::ReleaseInputFocus::m_DDFDescriptor)
            {
                dmGameObject::ReleaseInputFocus(collection, instance);
                return;
            }
            else if (descriptor == dmGameObjectDDF::SetParent::m_DDFDescriptor)
            {
                dmGameObjectDDF::SetParent* sp = (dmGameObjectDDF::SetParent*)message->m_Data;
                dmGameObject::Instance* parent = 0;
                if (sp->m_ParentId != 0)
                {
                    parent = dmGameObject::GetInstanceFromIdentifier(context->m_Collection, sp->m_ParentId);
                    if (parent == 0)
                        dmLogWarning("Could not find parent instance with id '%s'.", dmHashReverseSafe64(sp->m_ParentId));

                }
                uint32_t old_parent = collection->m_ParentIndices[instance->m_Index];

                dmGameObject::Result result = dmGameObject::SetParent(collection, instance, parent);

                if (result == dmGameObject::RESULT_OK && old_parent != collection->m_ParentIndices[instance->m_Index])
                {
                    Matrix4 parent_t = Matrix4::identity();
                    if (parent)
                    {
                        parent_t = collection->m_WorldTransforms[parent->m_Index];
                    }

                    if (sp->m_KeepWorldTransform == 0)
                    {
                        collection->m_WorldTransforms[instance->m_Index] = parent_t * dmTransform::ToMatrix4(collection->m_LocalTransforms[instance->m_Index]);
                    }
                    else
                    {
                        collection->m_LocalTransforms[instance->m_Index] = dmTransform::ToTransform(inverse(parent_t) * collection->m_WorldTransforms[instance->m_Index]);
                    }
                }

                if (result != dmGameObject::RESULT_OK)
                    dmLogWarning("Error when setting parent of '%s' to '%s', error: %i.",
                                 dmHashReverseSafe64(instance->m_Identifier),
                                 dmHashReverseSafe64(sp->m_ParentId),
                                 result);
                return;
            }
        }
        Prototype* prototype = GetPrototype(collection, instance);

        if (message->m_Receiver.m_Fragment != 0)
        {
            uint16_t component_index;
            Result result = GetComponentIndex(collection, instance, message->m_Receiver.m_Fragment, &component_index);
            if (result != RESULT_OK)
            {
                DM_HASH_REVERSE_MEM(hash_ctx, 512);
                const dmMessage::URL* sender = &message->m_Sender;
                const char* socket_name = dmMessage::GetSocketName(sender->m_Socket);
                const char* path_name = dmHashReverseSafe64Alloc(&hash_ctx, sender->m_Path);
                const char* fragment_name = dmHashReverseSafe64Alloc(&hash_ctx, sender->m_Fragment);

                dmLogError("Component '%s#%s' could not be found when dispatching message '%s' sent from %s:%s#%s",
                            dmHashReverseSafe64Alloc(&hash_ctx, message->m_Receiver.m_Path),
                            dmHashReverseSafe64Alloc(&hash_ctx, message->m_Receiver.m_Fragment),
                            dmHashReverseSafe64Alloc(&hash_ctx, message->m_Id),
                            socket_name, path_name, fragment_name);
                context->m_Success = false;
                return;
            }
            Prototype::Component* component = &prototype->m_Components[component_index];
            ComponentType* component_type = component->m_Type;
            assert(component_type);

            if (component_type->m_OnMessageFunction)
            {
                // TODO: Not optimal way to find index of component instance data
                uint32_t next_component_instance_data = 0;
                for (uint32_t i = 0; i < component_index; ++i)
                {
                    ComponentType* ct = prototype->m_Components[i].m_Type;
                    assert(component_type);
                    if (ct->m_InstanceHasUserData)
                    {
                        next_component_instance_data++;
                    }
                }

                uintptr_t* component_instance_data = 0;
                if (component_type->m_InstanceHasUserData)
                {
                    component_instance_data = &instance->m_ComponentInstanceUserData[next_component_instance_data];
                }
                {
                    DM_PROFILE("OnMessageFunction");
                    ComponentOnMessageParams params;
                    params.m_Instance = GetInstanceHandle(collection, instance);
                    params.m_World = collection->m_ComponentWorlds[component->m_TypeIndex];
                    params.m_Context = component_type->m_Context;
                    params.m_UserData = component_instance_data;
                    params.m_Message = message;
                    DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
                    UpdateResult res = component_type->m_OnMessageFunction(params);
                    if (res != UPDATE_RESULT_OK)
                        context->m_Success = false;
                }
            }
            else
            {
                // TODO User-friendly error message here...
                dmLogWarning("Component type is missing OnMessage function");
            }
        }
        else // broadcast
        {
            uint32_t next_component_instance_data = 0;
            for (uint32_t i = 0; i < prototype->m_ComponentCount; ++i)
            {
                Prototype::Component* component = &prototype->m_Components[i];
                ComponentType* component_type = component->m_Type;
                assert(component_type);

                if (component_type->m_OnMessageFunction)
                {
                    uintptr_t* component_instance_data = 0;
                    if (component_type->m_InstanceHasUserData)
                    {
                        component_instance_data = &instance->m_ComponentInstanceUserData[next_component_instance_data++];
                    }
                    {
                        DM_PROFILE("OnMessageFunction");
                        ComponentOnMessageParams params;
                        params.m_Instance = GetInstanceHandle(collection, instance);
                        params.m_World = collection->m_ComponentWorlds[component->m_TypeIndex];
                        params.m_Context = component_type->m_Context;
                        params.m_UserData = component_instance_data;
                        params.m_Message = message;
                        DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
                        UpdateResult res = component_type->m_OnMessageFunction(params);
                        if (res != UPDATE_RESULT_OK)
                            context->m_Success = false;
                    }
                }
                else
                {
                    if (component_type->m_InstanceHasUserData)
                    {
                        ++next_component_instance_data;
                    }
                }
            }
        }
    }

    static bool DispatchMessages(Collection* collection, dmMessage::HSocket* sockets, uint32_t socket_count)
    {
        DM_PROFILE("DispatchMessages");

        DispatchMessagesContext ctx;
        ctx.m_Collection = collection;
        ctx.m_Success = true;
        bool iterate = true;
        uint32_t iteration_count = 0;
        while (iterate && iteration_count < MAX_DISPATCH_ITERATION_COUNT)
        {
            iterate = false;
            for (uint32_t i = 0; i < socket_count; ++i)
            {
                if (!dmMessage::HasMessages(sockets[i]))
                {
                    continue; // no need to try to update or send anything
                }
                // Make sure the transforms are updated if we are about to dispatch messages
                if (collection->m_DirtyTransforms)
                {
                    UpdateTransforms(collection);
                }
                uint32_t message_count = dmMessage::Dispatch(sockets[i], &DispatchMessagesFunction, (void*) &ctx);
                if (message_count)
                {
                    iterate = true;
                }
            }
            ++iteration_count;
        }

        return ctx.m_Success;
    }

    bool DispatchMessages(HCollection hcollection, dmMessage::HSocket* sockets, uint32_t socket_count)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        return collection ? DispatchMessages(collection, sockets, socket_count) : false;
    }

    void UpdateTransforms(Collection* collection)
    {
        DM_PROFILE("UpdateTransforms");

        CommitPendingEulerRotations(collection);

        // Calculate world transforms
        dmTransform::Transform* local_transforms = collection->m_LocalTransforms.Begin();
        Matrix4* world_transforms = collection->m_WorldTransforms.Begin();
        uint32_t* parents = collection->m_ParentIndices.Begin();
        // First root-level instances
        dmArray<uint32_t>& root_level = collection->m_LevelIndices[0];
        uint32_t root_count = root_level.Size();
        for (uint32_t i = 0; i < root_count; ++i)
        {
            uint32_t index = root_level[i];
            world_transforms[index] = dmTransform::ToMatrix4(local_transforms[index]);
            uint32_t parent_index = parents[index];
            assert(parent_index == INVALID_INSTANCE_INDEX);
        }

        for (uint32_t level_i = 1; level_i < MAX_HIERARCHICAL_DEPTH; ++level_i)
        {
            dmArray<uint32_t>& level = collection->m_LevelIndices[level_i];
            uint32_t instance_count = level.Size();
            for (uint32_t i = 0; i < instance_count; ++i)
            {
                uint32_t index = level[i];
                Matrix4* trans = &world_transforms[index];

                uint32_t parent_index = parents[index];
                assert(parent_index != INVALID_INSTANCE_INDEX);

                Matrix4* parent_trans = &world_transforms[parent_index];
                Matrix4 own = dmTransform::ToMatrix4(local_transforms[index]);
                *trans = *parent_trans * own;
            }
        }

        collection->m_DirtyTransforms = false;
    }

    void UpdateTransforms(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (collection)
            UpdateTransforms(collection);
    }

    void UpdateTransformsForInstance(Collection* collection, Instance* instance)
    {
        DM_PROFILE("UpdateTransformsForInstance");

        // Build ancestor chain from root to the target instance
        Instance* chain[MAX_HIERARCHICAL_DEPTH];
        uint32_t  count = 0;

        Instance* n = instance;
        while (n && count < MAX_HIERARCHICAL_DEPTH)
        {
            chain[count++] = n;
            if (collection->m_ParentIndices[n->m_Index] == INVALID_INSTANCE_INDEX)
                break;
            n = collection->m_Instances[collection->m_ParentIndices[n->m_Index]];
        }

        // Reverse iterate: parent first, then child, ... , target
        for (int32_t i = (int32_t)count - 1; i >= 0; --i)
        {
            Instance* cur = chain[i];
            CommitPendingEulerRotation(collection, cur);
            Matrix4 own = dmTransform::ToMatrix4(collection->m_LocalTransforms[cur->m_Index]);
            if (collection->m_ParentIndices[cur->m_Index] == INVALID_INSTANCE_INDEX)
            {
                collection->m_WorldTransforms[cur->m_Index] = own;
            }
            else
            {
                Matrix4& parent_world = collection->m_WorldTransforms[collection->m_ParentIndices[cur->m_Index]];
                collection->m_WorldTransforms[cur->m_Index] = parent_world * own;
            }
        }
        // Note: Do not modify collection->m_DirtyTransforms here; other branches remain stale.
    }

    enum UpdateFunctionType
    {
        UPDATE_FUNCTION_TYPE_FIXED_UPDATE,
        UPDATE_FUNCTION_TYPE_UPDATE,
        UPDATE_FUNCTION_TYPE_LATE_UPDATE
    };

    static bool UpdateComponentFunction(Collection* collection, uint32_t component_type_count, UpdateFunctionType function_type, ComponentsUpdateParams& update_params)
    {
        DM_PROFILE("UpdateComponentFunction");

        bool ret = true;
        for (uint32_t i = 0; i < component_type_count; ++i)
        {
            uint16_t update_index = collection->m_Register->m_ComponentTypesOrder[i];
            ComponentType* component_type = &collection->m_Register->m_ComponentTypes[update_index];

            // Avoid to call UpdateTransforms for each/all component types.
            if (component_type->m_ReadsTransforms && collection->m_DirtyTransforms)
            {
                UpdateTransforms(collection);
            }

            // TODO: Could be stored in an array in component type, and just use the function type as index
            ComponentsUpdate func = 0;
            switch(function_type)
            {
                case UPDATE_FUNCTION_TYPE_UPDATE:
                {
                    func = component_type->m_UpdateFunction;
                    break;
                }
                case UPDATE_FUNCTION_TYPE_FIXED_UPDATE:
                {
                    func = component_type->m_FixedUpdateFunction;
                    break;
                }
                case UPDATE_FUNCTION_TYPE_LATE_UPDATE:
                {
                    func = component_type->m_LateUpdateFunction;
                    break;
                }
            }

            if (func)
            {
                DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
                DM_PROFILE_DYN(component_type->m_Name, &component_type->m_NameHash);
                update_params.m_World = collection->m_ComponentWorlds[update_index];
                update_params.m_Context = component_type->m_Context;

                ComponentsUpdateResult update_result;
                update_result.m_TransformsUpdated = false;
                UpdateResult res = func(update_params, update_result);
                if (res != UPDATE_RESULT_OK)
                    ret = false;

                // Mark the collections transforms as dirty if this component has updated
                // them in its update function.
                if (update_result.m_TransformsUpdated)
                {
                    collection->m_DirtyTransforms = 1;
                }
            }

            if (!DispatchMessages(collection, &collection->m_ComponentSocket, 1))
            {
                ret = false;
            }
        }

        return ret;
    }

    static bool Update(Collection* collection, const UpdateContext* update_context)
    {
        DM_PROFILE("Update");
        DM_PROPERTY_ADD_U32(rmtp_GOInstances, collection->m_InstanceIndices.Size());

        assert(collection != 0x0);

        // Add to update
        DoAddToUpdate(collection);

        collection->m_InUpdate = 1;

        bool ret = true;


        UpdateContext dynamic_update_context;
        dynamic_update_context = *update_context;

        // pass it as unscaled time
        if (update_context->m_TimeScale > 0.001f )
        {
            dynamic_update_context.m_AccumFrameTime = collection->m_FixedAccumTime / update_context->m_TimeScale;
        }
        else
        {
            dynamic_update_context.m_AccumFrameTime = collection->m_FixedAccumTime;
        }

        uint32_t num_fixed_steps = 0;
        UpdateContext fixed_update_context;
        if (update_context->m_FixedUpdateFrequency != 0 && update_context->m_TimeScale > 0.001f)
        {
            if (collection->m_FirstUpdate)
            {
                collection->m_FirstUpdate = 0;
                collection->m_FixedAccumTime = update_context->m_AccumFrameTime * update_context->m_TimeScale;
            }

            const float time = collection->m_FixedAccumTime + update_context->m_DT; // Add the scaled time
            const float fixed_frequency = update_context->m_FixedUpdateFrequency;
            // If the proxy is slowed down, we want e.g. the physics to be slowed down as well
            const float fixed_dt = (1.0f / (float)fixed_frequency) * update_context->m_TimeScale;
            num_fixed_steps = (uint32_t)(time / fixed_dt);
            // Store the remainder for the next frame
            collection->m_FixedAccumTime = time - (num_fixed_steps * fixed_dt);

            if (num_fixed_steps != 0)
            {
                fixed_update_context = dynamic_update_context;
                fixed_update_context.m_DT = fixed_dt;
            }
        }

        /* The overall function order is as follows:
        *
        * - For each function "UpdateFn" in ["Update", "LateUpdateFn]:
        *   - For each component type:
        *       - Call type->UpdateFn()
        *       - Flush messages (if necessary)
        *       - Update transforms (if necessary)
        *
        * Note that FixedUpdate is only called if the project has the setting enabled.
        * In that case, the loop looks like above, but with one extra function in the list:
        *
        * - For each function "UpdateFn" in ["FixedUpdate", "Update", "LateUpdateFn]:
        *   - same as above: for each component type...
        *
        * When using fixed physics update, we call into the fixed update functions for each component type.
        * Currently, only the Script and CollisionObject components support this function.
        *
        * To summarize, the default update loop looks like:
        *
        *     script update(), animation, ..., physics update, ...
        *
        * With fixed update enabled, the update loop looks like:
        *
        *     [script fixed_update(), physics fixed update], animation, ...,
        */

        ComponentsUpdateParams update_params;
        update_params.m_Collection = collection->m_HCollection;
        update_params.m_UpdateContext = &dynamic_update_context;

        ComponentsUpdateParams fixed_update_params;
        fixed_update_params.m_Collection = collection->m_HCollection;
        fixed_update_params.m_UpdateContext = &fixed_update_context;

        uint32_t component_type_count = collection->m_Register->m_ComponentTypeCount;

        // See gamesys.cpp for list of priorities for each component type.
        // These priorities ensure the update order between components.
        // I.e. collectionproxy, script, animation, collision ...

        // 1. for each fixed step, call component's fixed update
        //      - Lua fixed_update() (comp_script.cpp)
        //      - CompCollisionObjectFixedUpdate() (comp_collision_object.cpp)
        // Keep running subsequent update phases after a component error. The engine
        // still renders the collection, and late update prepares component render data.
        for (uint32_t step = 0; step < num_fixed_steps; ++step)
        {
            if (!UpdateComponentFunction(collection, component_type_count, UPDATE_FUNCTION_TYPE_FIXED_UPDATE, fixed_update_params))
                ret = false;
        }

        // 2. call component's regular update
        if (!UpdateComponentFunction(collection, component_type_count, UPDATE_FUNCTION_TYPE_UPDATE, update_params))
            ret = false;

        // 3. call component's late update
        if (!UpdateComponentFunction(collection, component_type_count, UPDATE_FUNCTION_TYPE_LATE_UPDATE, update_params))
            ret = false;

        collection->m_InUpdate = 0;
        if (collection->m_DirtyTransforms)
        {
            UpdateTransforms(collection);
        }

        return ret;
    }

    bool Update(HCollection hcollection, const UpdateContext* update_context)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        return collection ? Update(collection, update_context) : false;
    }

    bool Render(HCollection hcollection)
    {
        DM_PROFILE("Render");

        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return false;

        // Update normally resolves transforms, but PreRender or another game-side
        // caller can change them before Render. Dispatch the final hierarchy.
        if (collection->m_DirtyTransforms)
            UpdateTransforms(collection);

        bool ret = true;
        uint32_t component_types = collection->m_Register->m_ComponentTypeCount;
        for (uint32_t i = 0; i < component_types; ++i)
        {
            uint16_t update_index = collection->m_Register->m_ComponentTypesOrder[i];
            ComponentType* component_type = &collection->m_Register->m_ComponentTypes[update_index];
            const ComponentWorldCallbacks& callbacks = collection->m_Register->m_ComponentWorldCallbacks;
            if (callbacks.m_Render || component_type->m_RenderFunction)
            {
                DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
                DM_PROFILE_DYN(component_type->m_Name, &component_type->m_NameHash);
                ComponentsRenderParams params;
                params.m_Collection = hcollection;
                params.m_World = collection->m_ComponentWorlds[update_index];
                params.m_Context = component_type->m_Context;
                UpdateResult res = callbacks.m_Render
                    ? callbacks.m_Render(callbacks.m_Context, update_index, params, component_type->m_RenderFunction)
                    : component_type->m_RenderFunction(params);
                if (res != UPDATE_RESULT_OK)
                    ret = false;
            }
        }
        return ret;
    }

    static bool DispatchAllSockets(Collection* collection) {
        bool result = true;
        dmMessage::HSocket sockets[] =
        {
                // Some components might have sent messages in their final()
                collection->m_ComponentSocket,
                // Frame dispatch, handle e.g. spawning
                collection->m_FrameSocket
        };
        if (!DispatchMessages(collection, sockets, 2))
            result = false;
        return result;
    }

    static bool PostUpdate(Collection* collection)
    {
        DM_PROFILE("PostUpdate");
        assert(collection != 0x0);
        HRegister regist = collection->m_Register;
        assert(regist);

        bool result = true;

        uint32_t component_types = regist->m_ComponentTypeCount;
        for (uint32_t i = 0; i < component_types; ++i)
        {
            uint16_t update_index = regist->m_ComponentTypesOrder[i];
            ComponentType* component_type = &regist->m_ComponentTypes[update_index];

            if (component_type->m_PostUpdateFunction)
            {
                DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
                DM_PROFILE_DYN(component_type->m_Name, &component_type->m_NameHash);
                ComponentsPostUpdateParams params;
                params.m_Collection = collection->m_HCollection;
                params.m_World = collection->m_ComponentWorlds[update_index];
                params.m_Context = component_type->m_Context;
                UpdateResult res = component_type->m_PostUpdateFunction(params);
                if (res != UPDATE_RESULT_OK && result)
                    result = false;
            }
        }

        uint32_t instances_deleted = 0;

        if (collection->m_InstancesToDeleteHead != INVALID_INSTANCE_INDEX) {
            // Arbitrary max pass count to only guard for unexpected cycles and infinite hangs, see clause after while
            uint32_t max_pass_count = 10;
            uint32_t pass_count = 0;
            while (collection->m_InstancesToDeleteHead != INVALID_INSTANCE_INDEX && pass_count < max_pass_count) {
                ++pass_count;
                // Save the list and clear the head and tail
                uint32_t head = collection->m_InstancesToDeleteHead;
                collection->m_InstancesToDeleteHead = INVALID_INSTANCE_INDEX;
                collection->m_InstancesToDeleteTail = INVALID_INSTANCE_INDEX;

                uint32_t index = head;
                while (index != INVALID_INSTANCE_INDEX) {
                    Instance* instance = collection->m_Instances[index];

                    assert(collection->m_Instances[instance->m_Index] == instance);
                    assert(instance->m_ToBeDeleted);
                    if (instance->m_Initialized) {
                        if (!FinalInstance(collection, instance) && result) {
                            result = false;
                        }
                    }
                    index = instance->m_NextToDelete;
                }

                if (!DispatchAllSockets(collection)) {
                    result = false;
                }

                // Reset to iterate for actual deletion
                index = head;
                while (index != INVALID_INSTANCE_INDEX) {
                    Instance* instance = collection->m_Instances[index];

                    assert(collection->m_Instances[instance->m_Index] == instance);
                    assert(instance->m_ToBeDeleted);
                    index = instance->m_NextToDelete;
                    DoDeleteInstance(collection, instance);
                    ++instances_deleted;
                }
            }
            if (pass_count == max_pass_count) {
                dmLogWarning("Creation/deletion cycles encountered, postponing to next frame to avoid infinite hang.");
            }
        } else {
            // Dispatch messages even if there are no deletion happening
            if (!DispatchAllSockets(collection)) {
                result = false;
            }
        }

        DM_PROPERTY_ADD_U32(rmtp_GODeleted, instances_deleted);

        return result;
    }

    bool PostUpdate(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        return collection ? PostUpdate(collection) : false;
    }

    bool PostUpdate(HRegister regist)
    {
        DM_PROFILE("PostUpdateRegister");

        assert(regist != 0x0);

        bool result = true;

        DM_MUTEX_SCOPED_LOCK(regist->m_Mutex);
        uint32_t collection_count = regist->m_Collections.Size();
        uint32_t i = 0;
        while (i < collection_count)
        {
            Collection* collection = regist->m_Collections[i];
            if (collection->m_ToBeDeleted)
            {
                DeleteCollection(collection);
                --collection_count;
            }
            else
            {
                ++i;
            }
        }

        return result;
    }

    static UpdateResult DispatchInputAction(Collection* collection, InputAction& input_action)
    {
        if (input_action.m_ActionId != 0 || input_action.m_PositionSet || input_action.m_AccelerationSet)
        {
            // iterate stacks from top to bottom
            uint32_t stack_size = collection->m_InputFocusStack.Size();
            for (uint32_t k = 0; k < stack_size; ++k)
            {
                HGameObject hinstance = collection->m_InputFocusStack[stack_size - 1 - k];
                Instance* instance = GetInstanceFromHandle(collection, hinstance);
                if (!instance)
                {
                    continue;
                }
                Prototype* prototype = GetPrototype(collection, instance);
                uint32_t components_size = prototype->m_ComponentCount;

                InputResult res = INPUT_RESULT_IGNORED;
                uint32_t next_component_instance_data = 0;
                for (uint32_t l = 0; l < components_size; ++l)
                {
                    ComponentType* component_type = prototype->m_Components[l].m_Type;
                    assert(component_type);
                    if (component_type->m_OnInputFunction)
                    {
                        uintptr_t* component_instance_data = 0;
                        if (component_type->m_InstanceHasUserData)
                        {
                            component_instance_data = &instance->m_ComponentInstanceUserData[next_component_instance_data];
                        }
                        ComponentOnInputParams params;
                        params.m_Instance = GetInstanceHandle(collection, instance);
                        params.m_InputAction = &input_action;
                        params.m_Context = component_type->m_Context;
                        params.m_UserData = component_instance_data;
                        DM_MEMORY_SCOPE_DYN(component_type->m_MemoryScope);
                        InputResult comp_res = component_type->m_OnInputFunction(params);
                        if (comp_res == INPUT_RESULT_CONSUMED)
                        {
                            res = comp_res;
                        }
                        else if (comp_res == INPUT_RESULT_UNKNOWN_ERROR)
                        {
                            return UPDATE_RESULT_UNKNOWN_ERROR;
                        }
                    }
                    if (component_type->m_InstanceHasUserData)
                    {
                        next_component_instance_data++;
                    }
                }
                if (res == INPUT_RESULT_CONSUMED)
                {
                    memset(&input_action, 0, sizeof(InputAction));
                    input_action.m_Consumed = 1;
                    break;
                }
            }
        }
        return UPDATE_RESULT_OK;
    }

    UpdateResult DispatchInput(Collection* collection, InputAction* input_actions, uint32_t input_action_count)
    {
        DM_PROFILE("DispatchInput");
        for (uint32_t i = 0; i < input_action_count; ++i)
        {
            UpdateResult result = DispatchInputAction(collection, input_actions[i]);
            if (result != UPDATE_RESULT_OK)
            {
                return result;
            }
        }
        return UPDATE_RESULT_OK;
    }

    UpdateResult DispatchInput(HCollection hcollection, InputAction* input_actions, uint32_t input_action_count)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        return collection ? DispatchInput(collection, input_actions, input_action_count) : UPDATE_RESULT_UNKNOWN_ERROR;
    }

    static void CopyInputAction(const dmInput::InputAction& source, InputAction* action)
    {
        action->m_ActionId = source.m_ActionId;
        action->m_Value = source.m_Value;
        action->m_X = source.m_Position.m_X;
        action->m_Y = source.m_Position.m_Y;
        action->m_DX = source.m_Position.m_DX;
        action->m_DY = source.m_Position.m_DY;
        action->m_ScreenX = source.m_Position.m_ScreenX;
        action->m_ScreenY = source.m_Position.m_ScreenY;
        action->m_ScreenDX = source.m_Position.m_ScreenDX;
        action->m_ScreenDY = source.m_Position.m_ScreenDY;
        action->m_AccX = source.m_AccX;
        action->m_AccY = source.m_AccY;
        action->m_AccZ = source.m_AccZ;
        action->m_Count = source.m_Count;
        action->m_GamepadIndex = source.m_GamepadIndex;
        action->m_UserID = source.m_UserID;
        action->m_IsGamepad = source.m_IsGamepad;
        action->m_GamepadUnknown = source.m_GamepadUnknown;
        action->m_GamepadDisconnected = source.m_GamepadDisconnected;
        action->m_GamepadConnected = source.m_GamepadConnected;
        action->m_HasGamepadPacket = source.m_HasGamepadPacket;
        action->m_HasText = source.m_HasText;
        action->m_Pressed = source.m_Pressed;
        action->m_Released = source.m_Released;
        action->m_Repeated = source.m_Repeated;
        action->m_PositionSet = source.m_PositionSet;
        action->m_AccelerationSet = source.m_AccelerationSet;
        action->m_Source = source.m_Source;
        if (source.m_HasGamepadPacket)
        {
            action->m_GamepadPacket = source.m_GamepadPacket;
            if (source.m_GamepadConnected)
            {
                memcpy(action->m_GamepadName, source.m_GamepadName, source.m_Count + 1);
            }
        }
        else if (source.m_HasText)
        {
            memcpy(action->m_Text, source.m_Text, source.m_Count);
        }
        else if (source.m_Count > 0)
        {
            memcpy(action->m_Touch, source.m_Touch, source.m_Count * sizeof(dmHID::Touch));
        }

        if (source.m_GamepadConnected)
        {
            action->m_GamepadGuid = source.m_GamepadGuid;
        }
    }

    UpdateResult DispatchInput(HCollection hcollection, dmInput::HContext input)
    {
        DM_PROFILE("DispatchInput");
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
        {
            return UPDATE_RESULT_UNKNOWN_ERROR;
        }
        dmInput::ActionIterator iterator = dmInput::IterateActions(input);
        while (dmInput::ActionIterateNext(&iterator))
        {
            const dmInput::InputAction* source = dmInput::GetInputAction(&iterator);
            if (source->m_Consumed)
            {
                continue;
            }
            InputAction action;
            CopyInputAction(*source, &action);
            UpdateResult result = DispatchInputAction(collection, action);
            if (result != UPDATE_RESULT_OK)
            {
                return result;
            }
            if (action.m_Consumed)
            {
                dmInput::ConsumeAction(&iterator);
            }
        }
        return UPDATE_RESULT_OK;
    }

    void AcquireInputFocus(Collection* collection, Instance* instance)
    {
        HGameObject hinstance = GetInstanceHandle(collection, instance);
        bool found = false;
        for (uint32_t i = 0; i < collection->m_InputFocusStack.Size(); ++i)
        {
            if (collection->m_InputFocusStack[i] == hinstance)
            {
                found = true;
            }
            if (found && i < collection->m_InputFocusStack.Size() - 1)
            {
                collection->m_InputFocusStack[i] = collection->m_InputFocusStack[i + 1];
            }
        }
        if (found)
        {
            collection->m_InputFocusStack.Pop();
        }
        if (!collection->m_InputFocusStack.Full())
        {
            collection->m_InputFocusStack.Push(hinstance);
        }
        else
        {
            dmLogWarning("Input focus could not be acquired since the buffer is full (%d).", collection->m_InputFocusStack.Size());
        }
    }

    void ReleaseInputFocus(Collection* collection, Instance* instance)
    {
        HGameObject hinstance = GetInstanceHandle(collection, instance);
        bool found = false;
        for (uint32_t i = 0; i < collection->m_InputFocusStack.Size(); ++i)
        {
            if (collection->m_InputFocusStack[i] == hinstance)
            {
                found = true;
            }
            if (found && i < collection->m_InputFocusStack.Size() - 1)
            {
                collection->m_InputFocusStack[i] = collection->m_InputFocusStack[i + 1];
            }
        }
        if (found)
        {
            collection->m_InputFocusStack.Pop();
        }
    }

    void AcquireInputFocus(HCollection hcollection, HInstance hinstance)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        Instance* instance = GetInstanceFromHandle(collection, hinstance);
        if (instance)
            AcquireInputFocus(collection, instance);
    }

    void ReleaseInputFocus(HCollection hcollection, HInstance hinstance)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        Instance* instance = GetInstanceFromHandle(collection, hinstance);
        if (instance)
            ReleaseInputFocus(collection, instance);
    }

    dmResource::HFactory GetFactory(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        return collection ? collection->m_Factory : 0;
    }

    HCollection GetCollection(HGameObject instance)
    {
        Collection* collection = 0;
        return GetInstanceFromHandle(instance, &collection) ? collection->m_HCollection : 0;
    }

    dmResource::HFactory GetFactory(HInstance instance)
    {
        Collection* collection = 0;
        return GetInstanceFromHandle(instance, &collection) ? collection->m_Factory : 0;
    }

    HRegister GetRegister(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        return collection ? collection->m_Register : 0;
    }

    dmMessage::HSocket GetMessageSocket(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        return collection ? collection->m_ComponentSocket : 0;
    }

    dmMessage::HSocket GetFrameMessageSocket(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        return collection ? collection->m_FrameSocket : 0;
    }

    void SetPosition(Collection* collection, Instance* instance, Point3 position)
    {
        collection->m_LocalTransforms[instance->m_Index].SetTranslation(Vector3(position));
        collection->m_DirtyTransforms = 1;
    }

    Point3 GetPosition(Collection* collection, Instance* instance)
    {
        return Point3(collection->m_LocalTransforms[instance->m_Index].GetTranslation());
    }

    void SetRotation(Collection* collection, Instance* instance, Quat rotation)
    {
        collection->m_LocalTransforms[instance->m_Index].SetRotation(rotation);
        collection->m_DirtyTransforms = 1;
    }

    Quat GetRotation(Collection* collection, Instance* instance)
    {
        return collection->m_LocalTransforms[instance->m_Index].GetRotation();
    }

    void SetScale(Collection* collection, Instance* instance, float scale)
    {
        collection->m_LocalTransforms[instance->m_Index].SetUniformScale(scale);
        collection->m_DirtyTransforms = 1;
    }

    void SetScale(Collection* collection, Instance* instance, Vector3 scale)
    {
        collection->m_LocalTransforms[instance->m_Index].SetScale(scale);
        collection->m_DirtyTransforms = 1;
    }

    void SetScaleXY(Collection* collection, Instance* instance, float scale_x, float scale_y)
    {
        collection->m_LocalTransforms[instance->m_Index].SetScaleXY(scale_x, scale_y);
        collection->m_DirtyTransforms = 1;
    }

    float GetUniformScale(Collection* collection, Instance* instance)
    {
        return collection->m_LocalTransforms[instance->m_Index].GetUniformScale();
    }

    Vector3 GetScale(Collection* collection, Instance* instance)
    {
        return collection->m_LocalTransforms[instance->m_Index].GetScale();
    }

    Point3 GetWorldPosition(Collection* collection, Instance* instance)
    {
        Vector4 translation = collection->m_WorldTransforms[instance->m_Index].getCol(3);
        return Point3(translation.getX(), translation.getY(), translation.getZ());
    }

    Quat GetWorldRotation(Collection* collection, Instance* instance)
    {
        Matrix4 world_transform = collection->m_WorldTransforms[instance->m_Index];
        dmTransform::ResetScale(&world_transform);
        return Quat(world_transform.getUpper3x3());
    }

    float GetWorldUniformScale(Collection* collection, Instance* instance)
    {
        Vector3 scale = GetWorldScale(collection, instance);
        return dmMath::Max<float>(scale.getX(), dmMath::Max<float>(scale.getY(), scale.getZ()));
    }

    Vector3 GetWorldScale(Collection* collection, Instance* instance)
    {
        return dmTransform::ExtractScale(collection->m_WorldTransforms[instance->m_Index]);
    }

    /*
        dmTransform::ToMatrix a dmTransform::Transform from the world transform.
        When this is not possible, nonsense will be returned.
    */
    dmTransform::Transform GetWorldTransform(Collection* collection, Instance* instance)
    {
        Matrix4 mtx = collection->m_WorldTransforms[instance->m_Index];
        return dmTransform::ToTransform(mtx);
    }

    const Matrix4 & GetWorldMatrix(Collection* collection, Instance* instance)
    {
        return collection->m_WorldTransforms[instance->m_Index];
    }

    const Collection* GetComponentCollection(HCollection collection)
    {
        return GetCollectionFromHandle(collection);
    }

    const Matrix4& GetComponentWorldMatrix(const Collection* collection, HGameObject owner)
    {
        // Components are destroyed before their owner's slot can be reused.
        assert(GetInstanceCollectionIndex(owner) == GetCollectionIndex(collection->m_HCollection));
        return collection->m_WorldTransforms[GetInstanceIndex(owner)];
    }

    Result SetParent(Collection* collection, Instance* child, Instance* parent)
    {
        if (parent == 0 && collection->m_ParentIndices[child->m_Index] == INVALID_INSTANCE_INDEX)
            return RESULT_OK;

        if (parent != 0 && parent->m_Depth >= MAX_HIERARCHICAL_DEPTH-1)
        {
            dmLogError("Unable to set parent to child. Parent at maximum depth %d", MAX_HIERARCHICAL_DEPTH-1);
            return RESULT_MAXIMUM_HIEARCHICAL_DEPTH;
        }

        if (parent != 0)
        {
            uint32_t index = parent->m_Index;
            while (index != INVALID_INSTANCE_INDEX)
            {
                Instance* i = collection->m_Instances[index];

                if (i == child)
                {
                    dmLogError("Unable to set parent to child. Child is present in tree above parent. Unsupported");
                    return RESULT_INVALID_OPERATION;

                }
                index = collection->m_ParentIndices[i->m_Index];
            }
            assert(collection->m_LevelIndices[child->m_Depth+1].Size() < collection->m_Instances.Size());
        }
        else
        {
            assert(collection->m_LevelIndices[0].Size() < collection->m_Instances.Size());
        }

        if (collection->m_ParentIndices[child->m_Index] != INVALID_INSTANCE_INDEX)
        {
            Unlink(collection, child);
        }

        // Root instances may carry a stale sibling link from a deleted parent.
        child->m_SiblingIndex = INVALID_INSTANCE_INDEX;

        EraseSwapLevelIndex(collection, child);

        // Add child to parent
        if (parent != 0)
        {
            if (parent->m_FirstChildIndex == INVALID_INSTANCE_INDEX)
            {
                parent->m_FirstChildIndex = child->m_Index;
            }
            else
            {
                Instance* first_child = collection->m_Instances[parent->m_FirstChildIndex];
                assert(parent->m_Depth == first_child->m_Depth - 1);

                child->m_SiblingIndex = first_child->m_Index;
                parent->m_FirstChildIndex = child->m_Index;
            }
        }

        int original_child_depth = child->m_Depth;
        if (parent != 0)
        {
            collection->m_ParentIndices[child->m_Index] = parent->m_Index;
            child->m_Depth = parent->m_Depth + 1;
        }
        else
        {
            collection->m_ParentIndices[child->m_Index] = INVALID_INSTANCE_INDEX;
            child->m_Depth = 0;
        }
        InsertInstanceInLevelIndex(collection, child);

        int32_t n_steps =  (int32_t) original_child_depth - (int32_t) child->m_Depth;
        if (n_steps < 0)
        {
            for (int i = 0; i < -n_steps; ++i)
            {
                MoveAllDown(collection, child);
            }
        }
        else
        {
            for (int i = 0; i < n_steps; ++i)
            {
                MoveAllUp(collection, child);
            }
        }

        collection->m_DirtyTransforms = 1;
        return RESULT_OK;
    }

    Instance* GetParent(Collection* collection, Instance* instance)
    {
        if (collection->m_ParentIndices[instance->m_Index] == INVALID_INSTANCE_INDEX)
        {
            return 0;
        }
        else
        {
            return collection->m_Instances[collection->m_ParentIndices[instance->m_Index]];
        }
    }

    uint32_t GetDepth(Instance* instance)
    {
        return instance->m_Depth;
    }

    uint32_t GetChildCount(Collection* collection, Instance* instance)
    {
        uint32_t count = 0;
        uint32_t index = instance->m_FirstChildIndex;
        while (index != INVALID_INSTANCE_INDEX)
        {
            ++count;
            index = collection->m_Instances[index]->m_SiblingIndex;
        }

        return count;
    }

    bool IsChildOf(Collection* collection, Instance* child, Instance* parent)
    {
        uint32_t index = parent->m_FirstChildIndex;
        while (index != INVALID_INSTANCE_INDEX)
        {
            Instance*i = collection->m_Instances[index];
            if (i == child)
                return true;
            index = collection->m_Instances[index]->m_SiblingIndex;
        }

        return false;
    }

    void SetPosition(HGameObject hinstance, Point3 position)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        if (instance)
            SetPosition(collection, instance, position);
    }

    Point3 GetPosition(HGameObject hinstance)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? GetPosition(collection, instance) : Point3(0.0f, 0.0f, 0.0f);
    }

    void SetRotation(HGameObject hinstance, Quat rotation)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        if (instance)
            SetRotation(collection, instance, rotation);
    }

    Quat GetRotation(HGameObject hinstance)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? GetRotation(collection, instance) : Quat::identity();
    }

    void SetScale(HGameObject hinstance, float scale)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        if (instance)
            SetScale(collection, instance, scale);
    }

    void SetScale(HGameObject hinstance, Vector3 scale)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        if (instance)
            SetScale(collection, instance, scale);
    }

    void SetScaleXY(HGameObject hinstance, float scale_x, float scale_y)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        if (instance)
            SetScaleXY(collection, instance, scale_x, scale_y);
    }

    float GetUniformScale(HGameObject hinstance)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? GetUniformScale(collection, instance) : 1.0f;
    }

    Vector3 GetScale(HGameObject hinstance)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? GetScale(collection, instance) : Vector3(1.0f, 1.0f, 1.0f);
    }

    Point3 GetWorldPosition(HGameObject hinstance)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? GetWorldPosition(collection, instance) : Point3(0.0f, 0.0f, 0.0f);
    }

    Quat GetWorldRotation(HGameObject hinstance)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? GetWorldRotation(collection, instance) : Quat::identity();
    }

    float GetWorldUniformScale(HGameObject hinstance)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? GetWorldUniformScale(collection, instance) : 1.0f;
    }

    Vector3 GetWorldScale(HGameObject hinstance)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? GetWorldScale(collection, instance) : Vector3(1.0f, 1.0f, 1.0f);
    }

    dmTransform::Transform GetWorldTransform(HGameObject hinstance)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        dmTransform::Transform transform;
        transform.SetIdentity();
        return instance ? GetWorldTransform(collection, instance) : transform;
    }

    const Matrix4& GetWorldMatrix(HGameObject hinstance)
    {
        static const Matrix4 identity = Matrix4::identity();
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? GetWorldMatrix(collection, instance) : identity;
    }

    Result SetParent(HGameObject hchild, HGameObject hparent)
    {
        Collection* collection = 0;
        Instance* child = GetInstanceFromHandle(hchild, &collection);
        Instance* parent = hparent == 0 ? 0 : GetInstanceFromHandle(collection, hparent);
        if (!child || (hparent != 0 && !parent))
            return RESULT_INVALID_INSTANCE;
        return SetParent(collection, child, parent);
    }

    HGameObject GetParent(HGameObject hinstance)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return GetInstanceHandle(collection, instance ? GetParent(collection, instance) : 0);
    }

    uint32_t GetDepth(HInstance hinstance)
    {
        Instance* instance = GetInstanceFromHandle(hinstance);
        return instance ? GetDepth(instance) : 0;
    }

    uint32_t GetChildCount(HInstance hinstance)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? GetChildCount(collection, instance) : 0;
    }

    bool IsChildOf(HInstance hchild, HInstance hparent)
    {
        Collection* collection = 0;
        Instance* child = GetInstanceFromHandle(hchild, &collection);
        Instance* parent = GetInstanceFromHandle(collection, hparent);
        return child && parent && IsChildOf(collection, child, parent);
    }

    PropertyResult GetProperty(Collection* collection, Instance* instance, dmhash_t component_id, dmhash_t property_id, PropertyOptions options, PropertyDesc& out_value)
    {
        if (instance == 0)
            return PROPERTY_RESULT_INVALID_INSTANCE;

        out_value.m_ValueType = dmGameObject::PROP_VALUE_ARRAY;
        out_value.m_ArrayLength = 0;

        if (component_id == 0)
        {
            dmTransform::Transform* transform = &collection->m_LocalTransforms[instance->m_Index];
            out_value.m_ValuePtr = 0x0;

            // Scale used to be a uniform scalar, but is now a non-uniform 3-component scale
            if (property_id == PROP_SCALE)
            {
                float* scale = transform->GetScalePtr();
                out_value.m_ValuePtr = scale;
                out_value.m_ElementIds[0] = PROP_SCALE_X;
                out_value.m_ElementIds[1] = PROP_SCALE_Y;
                out_value.m_ElementIds[2] = PROP_SCALE_Z;
                out_value.m_Variant = PropertyVar(transform->GetScale());
            }
            else if (property_id == PROP_SCALE_XY)
            {
                float* scale = transform->GetScalePtr();
                out_value.m_ValuePtr = scale;
                out_value.m_ElementIds[0] = PROP_SCALE_X;
                out_value.m_ElementIds[1] = PROP_SCALE_Y;
                out_value.m_ElementIds[2] = 0;
                Vector3 vec = transform->GetScale();
                vec.setZ(1.0f);
                out_value.m_Variant = PropertyVar(vec);
            }
            else if (property_id == PROP_SCALE_X)
            {
                float* scale = transform->GetScalePtr();
                out_value.m_ValuePtr = scale;
                out_value.m_Variant = PropertyVar(*out_value.m_ValuePtr);
            }
            else if (property_id == PROP_SCALE_Y)
            {
                float* scale = transform->GetScalePtr();
                out_value.m_ValuePtr = scale + 1;
                out_value.m_Variant = PropertyVar(*out_value.m_ValuePtr);
            }
            else if (property_id == PROP_SCALE_Z)
            {
                float* scale = transform->GetScalePtr();
                out_value.m_ValuePtr = scale + 2;
                out_value.m_Variant = PropertyVar(*out_value.m_ValuePtr);
            }
            else if (property_id == PROP_POSITION)
            {
                float* position = transform->GetPositionPtr();
                out_value.m_ValuePtr = position;
                out_value.m_ElementIds[0] = PROP_POSITION_X;
                out_value.m_ElementIds[1] = PROP_POSITION_Y;
                out_value.m_ElementIds[2] = PROP_POSITION_Z;
                out_value.m_Variant = PropertyVar(transform->GetTranslation());
            }
            else if (property_id == PROP_POSITION_X)
            {
                float* position = transform->GetPositionPtr();
                out_value.m_ValuePtr = position;
                out_value.m_Variant = PropertyVar(*out_value.m_ValuePtr);
            }
            else if (property_id == PROP_POSITION_Y)
            {
                float* position = transform->GetPositionPtr();
                out_value.m_ValuePtr = position + 1;
                out_value.m_Variant = PropertyVar(*out_value.m_ValuePtr);
            }
            else if (property_id == PROP_POSITION_Z)
            {
                float* position = transform->GetPositionPtr();
                out_value.m_ValuePtr = position + 2;
                out_value.m_Variant = PropertyVar(*out_value.m_ValuePtr);
            }
            else if (property_id == PROP_ROTATION)
            {
                CommitPendingEulerRotation(collection, instance);
                float* rotation = transform->GetRotationPtr();
                out_value.m_ValuePtr = rotation;
                out_value.m_ElementIds[0] = PROP_ROTATION_X;
                out_value.m_ElementIds[1] = PROP_ROTATION_Y;
                out_value.m_ElementIds[2] = PROP_ROTATION_Z;
                out_value.m_ElementIds[3] = PROP_ROTATION_W;
                out_value.m_Variant = PropertyVar(transform->GetRotation());
            }
            else if (property_id == PROP_ROTATION_X)
            {
                CommitPendingEulerRotation(collection, instance);
                float* rotation = transform->GetRotationPtr();
                out_value.m_ValuePtr = rotation;
                out_value.m_Variant = PropertyVar(*out_value.m_ValuePtr);
            }
            else if (property_id == PROP_ROTATION_Y)
            {
                CommitPendingEulerRotation(collection, instance);
                float* rotation = transform->GetRotationPtr();
                out_value.m_ValuePtr = rotation + 1;
                out_value.m_Variant = PropertyVar(*out_value.m_ValuePtr);
            }
            else if (property_id == PROP_ROTATION_Z)
            {
                CommitPendingEulerRotation(collection, instance);
                float* rotation = transform->GetRotationPtr();
                out_value.m_ValuePtr = rotation + 2;
                out_value.m_Variant = PropertyVar(*out_value.m_ValuePtr);
            }
            else if (property_id == PROP_ROTATION_W)
            {
                CommitPendingEulerRotation(collection, instance);
                float* rotation = transform->GetRotationPtr();
                out_value.m_ValuePtr = rotation + 3;
                out_value.m_Variant = PropertyVar(*out_value.m_ValuePtr);
            }
            else if (property_id == PROP_EULER)
            {
                out_value.m_ElementIds[0] = PROP_EULER_X;
                out_value.m_ElementIds[1] = PROP_EULER_Y;
                out_value.m_ElementIds[2] = PROP_EULER_Z;
                out_value.m_Variant = PropertyVar(GetEulerProperty(collection, instance));
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_EULER_X)
            {
                out_value.m_Variant = PropertyVar(GetEulerProperty(collection, instance).getX());
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_EULER_Y)
            {
                out_value.m_Variant = PropertyVar(GetEulerProperty(collection, instance).getY());
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_EULER_Z)
            {
                out_value.m_Variant = PropertyVar(GetEulerProperty(collection, instance).getZ());
                return PROPERTY_RESULT_OK;
            }
            if (out_value.m_ValuePtr != 0x0)
            {
                return PROPERTY_RESULT_OK;
            }
            else
            {
                return PROPERTY_RESULT_NOT_FOUND;
            }
        }
        else
        {
            uint16_t component_index;
            if (RESULT_OK == GetComponentIndex(collection, instance, component_id, &component_index))
            {
                Prototype::Component* components = GetPrototype(collection, instance)->m_Components;
                Prototype::Component& component = components[component_index];
                ComponentType* type = component.m_Type;
                if (type->m_GetPropertyFunction)
                {
                    uintptr_t* user_data = 0;
                    if (type->m_InstanceHasUserData)
                    {
                        uint32_t next_component_instance_data = 0;
                        for (uint32_t i = 0; i < component_index; ++i)
                        {
                            if (components[i].m_Type->m_InstanceHasUserData)
                                ++next_component_instance_data;
                        }
                        user_data = &instance->m_ComponentInstanceUserData[next_component_instance_data];
                    }
                    ComponentGetPropertyParams p;
                    p.m_Context = type->m_Context;
                    p.m_World = collection->m_ComponentWorlds[component.m_TypeIndex];
                    p.m_Instance = GetInstanceHandle(collection, instance);
                    p.m_PropertyId = property_id;
                    p.m_Options = &options;
                    p.m_UserData = user_data;
                    PropertyDesc prop_desc;
                    DM_MEMORY_SCOPE_DYN(type->m_MemoryScope);
                    PropertyResult result = type->m_GetPropertyFunction(p, prop_desc);
                    if (result == PROPERTY_RESULT_OK)
                    {
                        out_value = prop_desc;
                    }
                    return result;
                }
                else
                {
                    return PROPERTY_RESULT_NOT_FOUND;
                }
            }
            else
            {
                return PROPERTY_RESULT_COMP_NOT_FOUND;
            }
        }
    }

    PropertyResult GetPropertyAsHash(HGameObject instance, dmhash_t component_id, dmhash_t property_id, dmhash_t* out_value)
    {
        PropertyOptions options;
        PropertyDesc out_prop;
        PropertyResult result = GetProperty(instance, component_id, property_id, options, out_prop);
        if (result == PROPERTY_RESULT_OK)
        {
            if (PROPERTY_TYPE_HASH == out_prop.m_Variant.m_Type)
            {
                *out_value = out_prop.m_Variant.m_Hash;
            }
            else
            {
                result = PROPERTY_RESULT_TYPE_MISMATCH;
            }
        }
        return result;
    }

    PropertyResult GetPropertyAsFloat(HGameObject instance, dmhash_t component_id, dmhash_t property_id, float* out_value)
    {
        PropertyOptions options;
        PropertyDesc out_prop;
        PropertyResult result = GetProperty(instance, component_id, property_id, options, out_prop);
        if (result == PROPERTY_RESULT_OK)
        {
            if (PROPERTY_TYPE_NUMBER == out_prop.m_Variant.m_Type)
            {
                *out_value = out_prop.m_Variant.m_Number;
            }
            else
            {
                result = PROPERTY_RESULT_TYPE_MISMATCH;
            }
        }
        return result;
    }

    PropertyResult GetPropertyAsVector3(HGameObject instance, dmhash_t component_id, dmhash_t property_id, dmVMath::Vector3* out_value)
    {
        PropertyOptions options;
        PropertyDesc out_prop;
        PropertyResult result = GetProperty(instance, component_id, property_id, options, out_prop);
        if (result == PROPERTY_RESULT_OK)
        {
            if (PROPERTY_TYPE_VECTOR3 == out_prop.m_Variant.m_Type)
            {
                out_value->setX(out_prop.m_Variant.m_V4[0]);
                out_value->setY(out_prop.m_Variant.m_V4[1]);
                out_value->setZ(out_prop.m_Variant.m_V4[2]);
            }
            else
            {
                result = PROPERTY_RESULT_TYPE_MISMATCH;
            }
        }
        return result;
    }

    PropertyResult GetPropertyAsVector4(HGameObject instance, dmhash_t component_id, dmhash_t property_id, dmVMath::Vector4* out_value)
    {
        PropertyOptions options;
        PropertyDesc out_prop;
        PropertyResult result = GetProperty(instance, component_id, property_id, options, out_prop);
        if (result == PROPERTY_RESULT_OK)
        {
            if (PROPERTY_TYPE_VECTOR4 == out_prop.m_Variant.m_Type)
            {
                out_value->setX(out_prop.m_Variant.m_V4[0]);
                out_value->setY(out_prop.m_Variant.m_V4[1]);
                out_value->setZ(out_prop.m_Variant.m_V4[2]);
                out_value->setW(out_prop.m_Variant.m_V4[3]);
            }
            else
            {
                result = PROPERTY_RESULT_TYPE_MISMATCH;
            }
        }
        return result;
    }

    PropertyResult GetPropertyAsQuat(HGameObject instance, dmhash_t component_id, dmhash_t property_id, dmVMath::Quat* out_value)
    {
        PropertyOptions options;
        PropertyDesc out_prop;
        PropertyResult result = GetProperty(instance, component_id, property_id, options, out_prop);
        if (result == PROPERTY_RESULT_OK)
        {
            if (PROPERTY_TYPE_QUAT == out_prop.m_Variant.m_Type)
            {
                out_value->setX(out_prop.m_Variant.m_V4[0]);
                out_value->setY(out_prop.m_Variant.m_V4[1]);
                out_value->setZ(out_prop.m_Variant.m_V4[2]);
                out_value->setW(out_prop.m_Variant.m_V4[3]);
            }
            else
            {
                result = PROPERTY_RESULT_TYPE_MISMATCH;
            }
        }
        return result;
    }

    PropertyResult GetPropertyAsBool(HGameObject instance, dmhash_t component_id, dmhash_t property_id, bool* out_value)
    {
        PropertyOptions options;
        PropertyDesc out_prop;
        PropertyResult result = GetProperty(instance, component_id, property_id, options, out_prop);
        if (result == PROPERTY_RESULT_OK)
        {
            if (PROPERTY_TYPE_BOOLEAN == out_prop.m_Variant.m_Type)
            {
                *out_value = out_prop.m_Variant.m_Bool;
            }
            else
            {
                result = PROPERTY_RESULT_TYPE_MISMATCH;
            }
        }
        return result;
    }

    PropertyResult GetPropertyAsURL(HGameObject instance, dmhash_t component_id, dmhash_t property_id, dmMessage::URL* out_value)
    {
        PropertyOptions options;
        PropertyDesc out_prop;
        PropertyResult result = GetProperty(instance, component_id, property_id, options, out_prop);
        if (result == PROPERTY_RESULT_OK)
        {
            if (PROPERTY_TYPE_URL == out_prop.m_Variant.m_Type)
            {
                dmMessage::URL* url = (dmMessage::URL*) out_prop.m_Variant.m_URL;
                out_value->m_Socket = url->m_Socket;
                out_value->_reserved = url->_reserved;
                out_value->m_Path = url->m_Path;
                out_value->m_Fragment = url->m_Fragment;
            }
            else
            {
                result = PROPERTY_RESULT_TYPE_MISMATCH;
            }
        }
        return result;
    }

    PropertyResult GetPropertyAsText(HGameObject instance, dmhash_t component_id, dmhash_t property_id, const char** out_value)
    {
        PropertyOptions options;
        PropertyDesc out_prop;
        PropertyResult result = GetProperty(instance, component_id, property_id, options, out_prop);
        if (result == PROPERTY_RESULT_OK)
        {
            if (PROPERTY_TYPE_TEXT == out_prop.m_Variant.m_Type)
            {
                *out_value = out_prop.m_Variant.m_Text;
            }
            else
            {
                result = PROPERTY_RESULT_TYPE_MISMATCH;
            }
        }
        return result;
    }

    PropertyResult GetPropertyAsMatrix4(HGameObject instance, dmhash_t component_id, dmhash_t property_id, dmVMath::Matrix4* out_value)
    {
        PropertyOptions options;
        PropertyDesc out_prop;
        PropertyResult result = GetProperty(instance, component_id, property_id, options, out_prop);
        if (result == PROPERTY_RESULT_OK)
        {
            if (PROPERTY_TYPE_MATRIX4 == out_prop.m_Variant.m_Type)
            {
                out_value->setCol0(dmVMath::Vector4(out_prop.m_Variant.m_M4[0],  out_prop.m_Variant.m_M4[1],  out_prop.m_Variant.m_M4[2],  out_prop.m_Variant.m_M4[3]));
                out_value->setCol1(dmVMath::Vector4(out_prop.m_Variant.m_M4[4],  out_prop.m_Variant.m_M4[5],  out_prop.m_Variant.m_M4[6],  out_prop.m_Variant.m_M4[7]));
                out_value->setCol2(dmVMath::Vector4(out_prop.m_Variant.m_M4[8],  out_prop.m_Variant.m_M4[9],  out_prop.m_Variant.m_M4[10], out_prop.m_Variant.m_M4[11]));
                out_value->setCol3(dmVMath::Vector4(out_prop.m_Variant.m_M4[12], out_prop.m_Variant.m_M4[13], out_prop.m_Variant.m_M4[14], out_prop.m_Variant.m_M4[15]));
            }
            else
            {
                result = PROPERTY_RESULT_TYPE_MISMATCH;
            }
        }
        return result;
    }

    PropertyResult SetProperty(Collection* collection, Instance* instance, dmhash_t component_id, dmhash_t property_id, PropertyOptions options, const PropertyVar& value)
    {
        if (instance == 0)
            return PROPERTY_RESULT_INVALID_INSTANCE;
        if (component_id == 0)
        {
            dmTransform::Transform* transform = &collection->m_LocalTransforms[instance->m_Index];
            float* position = transform->GetPositionPtr();
            float* rotation = transform->GetRotationPtr();
            float* scale = transform->GetScalePtr();
            if (property_id == PROP_POSITION)
            {
                if (value.m_Type != PROPERTY_TYPE_VECTOR3)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                position[0] = value.m_V4[0];
                position[1] = value.m_V4[1];
                position[2] = value.m_V4[2];
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_POSITION_X)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                position[0] = (float)value.m_Number;
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_POSITION_Y)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                position[1] = (float)value.m_Number;
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_POSITION_Z)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                position[2] = (float)value.m_Number;
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_SCALE)
            {
                if (value.m_Type == PROPERTY_TYPE_NUMBER)
                {
                    scale[0] = (float)value.m_Number;
                    scale[1] = scale[0];
                    scale[2] = scale[0];
                    collection->m_DirtyTransforms = 1;
                    return PROPERTY_RESULT_OK;
                }
                else if (value.m_Type == PROPERTY_TYPE_VECTOR3)
                {
                    scale[0] = value.m_V4[0];
                    scale[1] = value.m_V4[1];
                    scale[2] = value.m_V4[2];
                    collection->m_DirtyTransforms = 1;
                    return PROPERTY_RESULT_OK;
                }
                return PROPERTY_RESULT_TYPE_MISMATCH;
            }
            else if (property_id == PROP_SCALE_XY)
            {
                if (value.m_Type == PROPERTY_TYPE_NUMBER)
                {
                    scale[0] = (float)value.m_Number;
                    scale[1] = scale[0];
                    collection->m_DirtyTransforms = 1;
                    return PROPERTY_RESULT_OK;
                }
                else if (value.m_Type == PROPERTY_TYPE_VECTOR3)
                {
                    scale[0] = value.m_V4[0];
                    scale[1] = value.m_V4[1];
                    collection->m_DirtyTransforms = 1;
                    return PROPERTY_RESULT_OK;
                }
                return PROPERTY_RESULT_TYPE_MISMATCH;
            }
            else if (property_id == PROP_SCALE_X)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                scale[0] = (float)value.m_Number;
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_SCALE_Y)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                scale[1] = (float)value.m_Number;
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_SCALE_Z)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                scale[2] = (float)value.m_Number;
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_ROTATION)
            {
                if (value.m_Type != PROPERTY_TYPE_QUAT)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                rotation[0] = value.m_V4[0];
                rotation[1] = value.m_V4[1];
                rotation[2] = value.m_V4[2];
                rotation[3] = value.m_V4[3];
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_ROTATION_X)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                rotation[0] = (float)value.m_Number;
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_ROTATION_Y)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                rotation[1] = (float)value.m_Number;
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_ROTATION_Z)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                rotation[2] = (float)value.m_Number;
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_ROTATION_W)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                rotation[3] = (float)value.m_Number;
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_EULER)
            {
                if (value.m_Type != PROPERTY_TYPE_VECTOR3)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                EulerRotation* euler = GetEulerRotation(collection, instance, true);
                euler->m_Value = Vector3(value.m_V4[0], value.m_V4[1], value.m_V4[2]);
                UpdateEulerToRotation(collection, euler);
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_EULER_X)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                EulerRotation* euler = GetEulerRotation(collection, instance, true);
                euler->m_Value.setX((float)value.m_Number);
                UpdateEulerToRotation(collection, euler);
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_EULER_Y)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                EulerRotation* euler = GetEulerRotation(collection, instance, true);
                euler->m_Value.setY((float)value.m_Number);
                UpdateEulerToRotation(collection, euler);
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else if (property_id == PROP_EULER_Z)
            {
                if (value.m_Type != PROPERTY_TYPE_NUMBER)
                    return PROPERTY_RESULT_TYPE_MISMATCH;
                EulerRotation* euler = GetEulerRotation(collection, instance, true);
                euler->m_Value.setZ((float)value.m_Number);
                UpdateEulerToRotation(collection, euler);
                collection->m_DirtyTransforms = 1;
                return PROPERTY_RESULT_OK;
            }
            else
            {
                return PROPERTY_RESULT_NOT_FOUND;
            }
        }
        else
        {
            uint16_t component_index;
            if (RESULT_OK == GetComponentIndex(collection, instance, component_id, &component_index))
            {
                Prototype::Component* components = GetPrototype(collection, instance)->m_Components;
                Prototype::Component& component = components[component_index];
                ComponentType* type = component.m_Type;
                if (type->m_SetPropertyFunction)
                {
                    uintptr_t* user_data = 0;
                    if (type->m_InstanceHasUserData)
                    {
                        uint32_t next_component_instance_data = 0;
                        for (uint32_t i = 0; i < component_index; ++i)
                        {
                            if (components[i].m_Type->m_InstanceHasUserData)
                                ++next_component_instance_data;
                        }
                        user_data = &instance->m_ComponentInstanceUserData[next_component_instance_data];
                    }
                    ComponentSetPropertyParams p;
                    p.m_Context = type->m_Context;
                    p.m_World = collection->m_ComponentWorlds[component.m_TypeIndex];
                    p.m_Instance = GetInstanceHandle(collection, instance);
                    p.m_PropertyId = property_id;
                    p.m_UserData = user_data;
                    p.m_Value = value;
                    p.m_Options = &options;
                    DM_MEMORY_SCOPE_DYN(type->m_MemoryScope);
                    return type->m_SetPropertyFunction(p);
                }
                else
                {
                    return PROPERTY_RESULT_NOT_FOUND;
                }
            }
            else
            {
                return PROPERTY_RESULT_COMP_NOT_FOUND;
            }
        }
        return PROPERTY_RESULT_OK;
    }

    static inline PropertyOption* NextPropertyOption(PropertyOptions* options)
    {
        if (options->m_OptionsCount >= MAX_PROPERTY_OPTIONS_COUNT)
            return 0;
        return &options->m_Options[options->m_OptionsCount++];
    }

    bool AddPropertyOptionsKey(PropertyOptions* options, dmhash_t key)
    {
        PropertyOption* option = NextPropertyOption(options);
        if (!option)
            return false;
        option->m_Key = key;
        option->m_HasKey = 1;
        return true;
    }

    bool AddPropertyOptionsIndex(PropertyOptions* options, int32_t index)
    {
        PropertyOption* option = NextPropertyOption(options);
        if (!option)
            return false;
        option->m_Index = index;
        option->m_HasKey = 0;
        return true;
    }

    bool AddPropertyOption(PropertyOptions* options, PropertyOption option)
    {
        PropertyOption* opt = NextPropertyOption(options);
        if (!opt)
            return false;
        *opt = option;
        return true;
    }

    bool SetPropertyOptionsByIndex(PropertyOptions* options, uint32_t index, int32_t value)
    {
        if (index >= options->m_OptionsCount)
            return false;
        PropertyOption* option = &options->m_Options[index];
        option->m_Index = value;
        option->m_HasKey = 0;
        return true;
    }

    uint32_t GetPropertyOptionsCount(HPropertyOptions options)
    {
        if (!options)
            return 0;
        return options->m_OptionsCount;
    }

    PropertyResult GetPropertyOptionsIndex(HPropertyOptions options, uint32_t index, int32_t* result)
    {
        if (!options || index >= options->m_OptionsCount)
            return PROPERTY_RESULT_INVALID_INDEX;
        if (options->m_Options[index].m_HasKey)
            return PROPERTY_RESULT_TYPE_MISMATCH;
        *result = options->m_Options[index].m_Index;
        return PROPERTY_RESULT_OK;
    }

    PropertyResult GetPropertyOptionsKey(HPropertyOptions options, uint32_t index, dmhash_t* result)
    {
        if (!options || index >= options->m_OptionsCount)
            return PROPERTY_RESULT_INVALID_INDEX;
        if (!options->m_Options[index].m_HasKey)
            return PROPERTY_RESULT_TYPE_MISMATCH;
        *result = options->m_Options[index].m_Key;
        return PROPERTY_RESULT_OK;
    }

    PropertyResult SetPropertyFromHash(HGameObject instance, dmhash_t component_id, dmhash_t property_id, dmhash_t value)
    {
        PropertyOptions options;
        PropertyVar prop_value(value);
        PropertyResult r = SetProperty(instance, component_id, property_id, options, prop_value);
        return r;
    }

    PropertyResult SetPropertyFromFloat(HGameObject instance, dmhash_t component_id, dmhash_t property_id, float value)
    {
        PropertyOptions options;
        PropertyVar prop_value(value);
        PropertyResult r = SetProperty(instance, component_id, property_id, options, prop_value);
        return r;
    }

    PropertyResult SetPropertyFromVector3(HGameObject instance, dmhash_t component_id, dmhash_t property_id, dmVMath::Vector3 value)
    {
        PropertyOptions options;
        PropertyVar prop_value(value);
        PropertyResult r = SetProperty(instance, component_id, property_id, options, prop_value);
        return r;
    }

    PropertyResult SetPropertyFromVector4(HGameObject instance, dmhash_t component_id, dmhash_t property_id, dmVMath::Vector4 value)
    {
        PropertyOptions options;
        PropertyVar prop_value(value);
        PropertyResult r = SetProperty(instance, component_id, property_id, options, prop_value);
        return r;
    }

    PropertyResult SetPropertyFromQuat(HGameObject instance, dmhash_t component_id, dmhash_t property_id, dmVMath::Quat value)
    {
        PropertyOptions options;
        PropertyVar prop_value(value);
        PropertyResult r = SetProperty(instance, component_id, property_id, options, prop_value);
        return r;
    }

    PropertyResult SetPropertyFromBool(HGameObject instance, dmhash_t component_id, dmhash_t property_id, bool value)
    {
        PropertyOptions options;
        PropertyVar prop_value(value);
        PropertyResult r = SetProperty(instance, component_id, property_id, options, prop_value);
        return r;
    }

    PropertyResult SetPropertyFromURL(HGameObject instance, dmhash_t component_id, dmhash_t property_id, dmMessage::URL value)
    {
        PropertyOptions options;
        PropertyVar prop_value(value);
        PropertyResult r = SetProperty(instance, component_id, property_id, options, prop_value);
        return r;
    }

    PropertyResult SetPropertyFromText(HGameObject instance, dmhash_t component_id, dmhash_t property_id, const char* value)
    {
        PropertyOptions options;
        PropertyVar prop_value(value);
        PropertyResult r = SetProperty(instance, component_id, property_id, options, prop_value);
        return r;
    }

    PropertyResult SetPropertyFromMatrix4(HGameObject instance, dmhash_t component_id, dmhash_t property_id, const dmVMath::Matrix4& value)
    {
        PropertyOptions options;
        PropertyVar prop_value(value);
        PropertyResult r = SetProperty(instance, component_id, property_id, options, prop_value);
        return r;
    }

    PropertyResult GetProperty(HInstance hinstance, dmhash_t component_id, dmhash_t property_id, PropertyOptions options, PropertyDesc& out_value)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? GetProperty(collection, instance, component_id, property_id, options, out_value) : PROPERTY_RESULT_INVALID_INSTANCE;
    }

    PropertyResult SetProperty(HInstance hinstance, dmhash_t component_id, dmhash_t property_id, PropertyOptions options, const PropertyVar& value)
    {
        Collection* collection = 0;
        Instance* instance = GetInstanceFromHandle(hinstance, &collection);
        return instance ? SetProperty(collection, instance, component_id, property_id, options, value) : PROPERTY_RESULT_INVALID_INSTANCE;
    }

    // Recreate the instance at the given index with a new prototype.
    // Specifically:
    //  - recreate components and call init/final functions
    //  - copy the rest of the fields
    // The old instance is destroyed.
    static void RecreateInstance(Collection* collection, uint32_t index, Prototype* old_proto, Prototype* new_proto, const char* new_proto_name) {
        Instance* instance = collection->m_Instances[index];
        // We don't support recreating instances that are 'transitioning'
        assert(instance->m_ToBeAdded == 0);
        assert(instance->m_ToBeDeleted == 0);
        // Both instances use the same stable transform slot. Preserve separate
        // old/new values while callbacks resolve each instance through its handle.
        dmTransform::Transform old_transform = collection->m_LocalTransforms[instance->m_Index];
        Vector3 old_euler(0.0f);
        uint32_t old_euler_state = 0;
        EulerRotation* euler = GetEulerRotation(collection, instance, false);
        if (euler)
        {
            old_euler = euler->m_Value;
            old_euler_state = euler->m_State;
        }
        else
        {
            old_euler = GetEulerProperty(collection, instance);
        }
        uint32_t old_parent = collection->m_ParentIndices[instance->m_Index];
        Instance* new_instance = AllocInstance(index, new_proto, new_proto_name);
        if (!new_instance) {
            return;
        }
        // hierarchy-related
        new_instance->m_LevelIndex = instance->m_LevelIndex;
        new_instance->m_Depth = instance->m_Depth;
        new_instance->m_Bone = instance->m_Bone;
        new_instance->m_FirstChildIndex = instance->m_FirstChildIndex;
        new_instance->m_SiblingIndex = instance->m_SiblingIndex;
        // id-related
        new_instance->m_Identifier = instance->m_Identifier;
        new_instance->m_IdentifierIndex = instance->m_IdentifierIndex;
        new_instance->m_Generation = instance->m_Generation;
        dmHashClone64(&new_instance->m_CollectionPathHashState, &instance->m_CollectionPathHashState, true);
        new_instance->m_Generated = instance->m_Generated;

        // Component callbacks receive a numeric handle and may resolve it back
        // through the collection. Point the slot at the instance whose callback
        // is currently running, while keeping the stable handle unchanged.
        collection->m_Instances[index] = new_instance;
        CreateResult res = CreateComponents(collection, new_instance);
        if (res != CREATE_RESULT_OK) {
            collection->m_LocalTransforms[instance->m_Index] = old_transform;
            RestoreEulerRotation(collection, instance, old_euler, old_euler_state);
            collection->m_ParentIndices[instance->m_Index] = old_parent;
            collection->m_Instances[index] = instance;
            dmHashRelease64(&new_instance->m_CollectionPathHashState);
            DeallocInstance(new_instance);
            return;
        }
        if (instance->m_Initialized) {
            InitComponents(collection, new_instance);
            new_instance->m_Initialized = 1;
        }
        dmTransform::Transform new_transform = collection->m_LocalTransforms[new_instance->m_Index];
        Vector3 new_euler(0.0f);
        uint32_t new_euler_state = 0;
        euler = GetEulerRotation(collection, new_instance, false);
        if (euler)
        {
            new_euler = euler->m_Value;
            new_euler_state = euler->m_State;
        }
        else
        {
            new_euler = GetEulerProperty(collection, new_instance);
        }
        uint32_t new_parent = collection->m_ParentIndices[new_instance->m_Index];
        collection->m_LocalTransforms[instance->m_Index] = old_transform;
        RestoreEulerRotation(collection, instance, old_euler, old_euler_state);
        collection->m_ParentIndices[instance->m_Index] = old_parent;
        // Because of how hot-reloading reloads resources in-place, the old instance would already point to the 'new' resource, so re-point it to the old
        instance->m_PrototypeIndex = old_proto->m_Index;
        collection->m_Instances[index] = instance;
        if (instance->m_Initialized) {
            FinalComponents(collection, instance);
        }
        DestroyComponents(collection, instance);
        dmHashRelease64(&instance->m_CollectionPathHashState);
        collection->m_Instances[index] = new_instance;
        DeallocInstance(instance);
        collection->m_LocalTransforms[new_instance->m_Index] = new_transform;
        RestoreEulerRotation(collection, new_instance, new_euler, new_euler_state);
        collection->m_ParentIndices[new_instance->m_Index] = new_parent;
        DoAddToUpdate(collection, new_instance);
    }

    static void ResourceReloadedCallback(const ResourceReloadedParams* params)
    {
        Collection* collection = (Collection*) params->m_UserData;
        for (uint32_t level_i = 0; level_i < MAX_HIERARCHICAL_DEPTH; ++level_i)
        {
            dmArray<uint32_t>& level = collection->m_LevelIndices[level_i];
            uint32_t instance_count = level.Size();
            for (uint32_t i = 0; i < instance_count; ++i)
            {
                uint32_t index = level[i];
                Instance* instance = collection->m_Instances[index];
                Prototype* prototype = (Prototype*)ResourceDescriptorGetResource(params->m_Resource);
                Prototype* instance_prototype = GetPrototype(collection, instance);
                if (instance_prototype == prototype) {
                    Prototype* prev_prototype = (Prototype*)ResourceDescriptorGetPrevResource(params->m_Resource);
                    RecreateInstance(collection, index, prev_prototype, prototype, params->m_Filename);
                } else {
                    uint32_t next_component_instance_data = 0;
                    for (uint32_t j = 0; j < instance_prototype->m_ComponentCount; ++j)
                    {
                        Prototype::Component& component = instance_prototype->m_Components[j];
                        ComponentType* type = component.m_Type;
                        if (component.m_ResourceId == ResourceDescriptorGetNameHash(params->m_Resource))
                        {
                            if (type->m_OnReloadFunction)
                            {
                                uintptr_t* user_data = 0;
                                if (type->m_InstanceHasUserData)
                                {
                                    user_data = &instance->m_ComponentInstanceUserData[next_component_instance_data];
                                }
                                ComponentOnReloadParams on_reload_params;
                                on_reload_params.m_Instance = GetInstanceHandle(collection, instance);
                                on_reload_params.m_Resource = prototype;
                                on_reload_params.m_World = collection->m_ComponentWorlds[component.m_TypeIndex];
                                on_reload_params.m_Context = type->m_Context;
                                on_reload_params.m_UserData = user_data;
                                DM_MEMORY_SCOPE_DYN(type->m_MemoryScope);
                                type->m_OnReloadFunction(on_reload_params);
                            }
                        }
                        if (type->m_InstanceHasUserData)
                        {
                            next_component_instance_data++;
                        }
                    }
                }
            }
        }
    }

    // Unit test functions
    uint32_t GetAddToUpdateCount(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return 0;
        uint32_t count = 0;
        uint32_t index = collection->m_InstancesToAddHead;
        while (index != INVALID_INSTANCE_INDEX) {
            index = collection->m_Instances[index]->m_NextToAdd;
            ++count;
        }
        return count;
    }

    uint32_t GetRemoveFromUpdateCount(HCollection hcollection)
    {
        Collection* collection = GetCollectionFromHandle(hcollection);
        if (!collection)
            return 0;
        uint32_t count = 0;
        uint32_t index = collection->m_InstancesToDeleteHead;
        while (index != INVALID_INSTANCE_INDEX) {
            index = collection->m_Instances[index]->m_NextToDelete;
            ++count;
        }
        return count;
    }
}
