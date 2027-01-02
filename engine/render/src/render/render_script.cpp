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

#include "render_script.h"

#include <string.h>

#include <dlib/dstrings.h>
#include <dlib/memprofile.h>
#include <dlib/log.h>
#include <dlib/hash.h>
#include <dlib/message.h>
#include <dlib/profile.h>

#include <script/script.h>
#include <script/lua_source_ddf.h>

#include "font/font_renderer.h"
#include "render/render_ddf.h"

namespace dmRender
{
    /*# Rendering API documentation
     *
     * Rendering functions, messages and constants. The "render" namespace is
     * accessible only from render scripts.
     *
     * The rendering API was originally built on top of OpenGL ES 2.0, and it uses a subset of the
     * OpenGL computer graphics rendering API for rendering 2D and 3D computer
     * graphics. Our current target is OpenGLES 3.0 with fallbacks to 2.0 on some platforms.
     *
     * [icon:attention] It is possible to create materials and write shaders that
     * require features not in OpenGL ES 2.0, but those will not work cross platform.
     *
     * @document
     * @name Render
     * @namespace render
     * @language Lua
     */

    /*# Render context events
     * @enum
     * @name render.CONTEXT_EVENT
     * @member render.CONTEXT_EVENT_CONTEXT_LOST rendering context was lost; rendering pauses and graphics resources become invalid
     * @member render.CONTEXT_EVENT_CONTEXT_RESTORED rendering context was restored; rendering remains paused while resources can be reloaded
     */

    /*# Frustum plane selections
     * @enum
     * @name render.FRUSTUM_PLANES
     * @member render.FRUSTUM_PLANES_ALL All six frustum planes.
     * @member render.FRUSTUM_PLANES_SIDES Left, right, top, and bottom frustum planes.
     */

    /*# Render sort orders
     * @enum
     * @name render.SORT
     * @member render.SORT_BACK_TO_FRONT Depth sort far-to-near (default; good for transparent passes).
     * @member render.SORT_FRONT_TO_BACK Depth sort near-to-far (good for opaque passes to reduce overdraw).
     * @member render.SORT_NONE No per-call sorting; draw entries in insertion order.
     */

    /*# Render-target creation flags
     * @enum
     * @name render.RENDER_TARGET_FLAG
     * @member render.TEXTURE_BIT [type:render.RENDER_TARGET_FLAG] Create a texture-backed depth or stencil attachment.
     */

    /*# Render-target attachment parameters
     * @struct
     * @name render.render_target_buffer_params
     * @member format [type:graphics.TEXTURE_FORMAT] Attachment texture format.
     * @member width [type:integer] Attachment width.
     * @member height [type:integer] Attachment height.
     * @member min_filter? [type:graphics.TEXTURE_FILTER] Minification filter.
     * @member mag_filter? [type:graphics.TEXTURE_FILTER] Magnification filter.
     * @member u_wrap? [type:graphics.TEXTURE_WRAP] Horizontal wrap mode.
     * @member v_wrap? [type:graphics.TEXTURE_WRAP] Vertical wrap mode.
     * @member w_wrap? [type:graphics.TEXTURE_WRAP] Depth wrap mode.
     * @member flags? [type:render.RENDER_TARGET_FLAG] Attachment creation flags, applicable only to depth and stencil buffers.
     */

    /*# Render-target parameters
     *
     * `type` defaults to `graphics.TEXTURE_TYPE_2D`. Supported values are
     * `graphics.TEXTURE_TYPE_2D` and `graphics.TEXTURE_TYPE_CUBE_MAP`.
     *
     * `sample_count` defaults to 1 and is normalized by the graphics adapter to
     * a supported power-of-two value.
     *
     * @typedef
     * @name render.render_target_params
     * @param value [type:{ type?:graphics.TEXTURE_TYPE, sample_count?:integer, [graphics.BUFFER_TYPE]:render.render_target_buffer_params }] Attachments keyed by buffer type, with optional texture type and multisample count.
     */

    /*# Render-target activation options
     * @struct
     * @name render.set_render_target_options
     * @member transient? [type:graphics.BUFFER_TYPE[]] Buffers whose contents become undefined after the target is deactivated. Missing buffers are ignored; combined depth-stencil buffers remain non-transient unless both are selected.
     * @member face? [type:graphics.CUBEMAP_FACE] Cubemap face selected for rendering. Valid only for cubemap render targets.
     */

    /*# Render draw options
     * @struct
     * @name render.draw_options
     * @member frustum? [type:matrix4] Frustum matrix used for culling renderable items.
     * @member frustum_planes? [type:render.FRUSTUM_PLANES] Frustum planes used for culling. The default is [ref:render.FRUSTUM_PLANES_SIDES].
     * @member constants? [type:constant_buffer] Constants used while rendering. The values are copied when `render.draw()` is called.
     * @member sort_order? [type:render.SORT] World-entry sort order. The default is the renderer's preferred back-to-front order.
     */

    /*# Debug-draw options
     * @struct
     * @name render.debug_draw_options
     * @member frustum? [type:matrix4] Frustum matrix used for culling renderable items.
     * @member frustum_planes? [type:render.FRUSTUM_PLANES] Frustum planes used for culling. The default is [ref:render.FRUSTUM_PLANES_SIDES].
     */

    /*# Render-camera options
     * @struct
     * @name render.camera_options
     * @member use_frustum? [type:boolean] Use the camera view-projection matrix for frustum culling. The default is false.
     */

    /*# Compute-dispatch options
     * @struct
     * @name render.dispatch_options
     * @member constants? [type:constant_buffer] Constants used by the compute program. The values are copied when `render.dispatch_compute()` is called.
     */

    #define RENDER_SCRIPT "RenderScript"

    #define RENDER_SCRIPT_CONSTANTBUFFER "RenderScriptConstantBuffer"
    #define RENDER_SCRIPT_CONSTANTBUFFER_ARRAY "RenderScriptConstantBufferArray"

    #define RENDER_SCRIPT_PREDICATE "RenderScriptPredicate"

    #define RENDER_SCRIPT_LIB_NAME "render"
    #define RENDER_SCRIPT_FORMAT_NAME "format"
    #define RENDER_SCRIPT_WIDTH_NAME "width"
    #define RENDER_SCRIPT_HEIGHT_NAME "height"
    #define RENDER_SCRIPT_MIN_FILTER_NAME "min_filter"
    #define RENDER_SCRIPT_MAG_FILTER_NAME "mag_filter"
    #define RENDER_SCRIPT_U_WRAP_NAME "u_wrap"
    #define RENDER_SCRIPT_V_WRAP_NAME "v_wrap"
    #define RENDER_SCRIPT_W_WRAP_NAME "w_wrap"
    #define RENDER_SCRIPT_FLAGS_NAME "flags"
    #define RENDER_SCRIPT_SAMPLE_COUNT_NAME "sample_count"
    #define RENDER_SCRIPT_TEXTURE_TYPE_NAME "type"

    static uint32_t RENDER_SCRIPT_TYPE_HASH = 0;
    static uint32_t RENDER_SCRIPT_CONSTANTBUFFER_TYPE_HASH = 0;
    static uint32_t RENDER_SCRIPT_PREDICATE_TYPE_HASH = 0;
    static uint32_t RENDER_SCRIPT_CONSTANTBUFFER_ARRAY_TYPE_HASH = 0;

    static uint32_t RENDER_SCRIPT_FLAG_TEXTURE_BIT = 1;

    const char* RENDER_SCRIPT_FUNCTION_NAMES[MAX_RENDER_SCRIPT_FUNCTION_COUNT] =
    {
        "init",
        "update",
        "on_message",
        "on_reload"
    };

    static HNamedConstantBuffer* RenderScriptConstantBuffer_Check(lua_State *L, int index)
    {
        return (HNamedConstantBuffer*)dmScript::CheckUserType(L, index, RENDER_SCRIPT_CONSTANTBUFFER_TYPE_HASH, "Expected a constant buffer (acquired from a render.* function)");
    }

    struct ConstantBufferTableEntry
    {
        HNamedConstantBuffer m_ConstantBuffer;
        dmhash_t             m_ConstantName;
        int32_t              m_LuaRef;
    };

    struct NamedConstantBufferTable
    {
        HNamedConstantBuffer                    m_ConstantBuffer;
        dmHashTable64<ConstantBufferTableEntry> m_ConstantArrayEntries;
    };

    static int RenderScriptConstantBuffer_gc (lua_State *L)
    {
        NamedConstantBufferTable* cb = (NamedConstantBufferTable*) lua_touserdata(L, 1);
        DeleteNamedConstantBuffer(cb->m_ConstantBuffer);
        cb->m_ConstantArrayEntries.~dmHashTable64<dmRender::ConstantBufferTableEntry>();
        cb->m_ConstantBuffer = 0;
        return 0;
    }

    static int RenderScriptConstantBuffer_tostring (lua_State *L)
    {
        lua_pushfstring(L, "ConstantBuffer: %p", lua_touserdata(L, 1));
        return 1;
    }

    static bool RenderScriptPushValueFromConstantType(lua_State *L, dmVMath::Vector4* value_ptr, uint32_t value_count, uint32_t table_index, dmRenderDDF::MaterialDesc::ConstantType type)
    {
        uint32_t value_index = table_index;

        if (type == dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_MATRIX4)
        {
            value_index *= 4;
        }

        if (value_index >= value_count)
        {
            return false;
        }

        switch(type)
        {
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER:
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_COLOR:
                dmScript::PushVector4(L, value_ptr[value_index]);
                break;
            case dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_MATRIX4:
                dmScript::PushMatrix4(L, ((dmVMath::Matrix4*) &value_ptr[value_index])[0]);
                break;
            default: return false;

        }

        return true;
    }

    static int RenderScriptConstantBuffer_index(lua_State *L)
    {
        NamedConstantBufferTable* cb_table = (NamedConstantBufferTable*)lua_touserdata(L, 1);
        HNamedConstantBuffer cb            = cb_table->m_ConstantBuffer;
        assert(cb);

        const char* name         = luaL_checkstring(L, 2);
        dmhash_t name_hash       = dmHashString64(name);
        dmVMath::Vector4* values = 0;
        uint32_t num_values      = 0;

        dmRenderDDF::MaterialDesc::ConstantType constant_type;
        ConstantBufferTableEntry* table_entry = cb_table->m_ConstantArrayEntries.Get(name_hash);
        if (table_entry != 0)
        {
            lua_rawgeti(L, LUA_REGISTRYINDEX, table_entry->m_LuaRef);
            return 1;
        }
        else if (GetNamedConstant(cb, name_hash, &values, &num_values, &constant_type))
        {
            return RenderScriptPushValueFromConstantType(L, values, num_values, 0, constant_type);
        }
        else
        {
            return luaL_error(L, "Constant %s not set.", dmHashReverseSafe64(name_hash));
        }
        return 0;
    }

    static dmRender::Result RenderScriptSetNamedValueFromLua(lua_State *L, int stack_index, HNamedConstantBuffer buffer, dmhash_t name_hash, int table_index)
    {
        uint32_t value_count                                  = 1;
        uint32_t value_index                                  = table_index;
        dmVMath::Vector4* value_ptr                           = 0;
        dmRenderDDF::MaterialDesc::ConstantType constant_type = dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER;

        if (dmScript::IsMatrix4(L, stack_index))
        {
            value_ptr     = (dmVMath::Vector4*) dmScript::CheckMatrix4(L, stack_index);
            value_count  *= 4;
            value_index  *= 4;
            constant_type = dmRenderDDF::MaterialDesc::CONSTANT_TYPE_USER_MATRIX4;
        }
        else
        {
            value_ptr = dmScript::CheckVector4(L, stack_index);
        }
        return SetNamedConstantAtIndex(buffer, name_hash, value_ptr, value_count, value_index, constant_type);
    }

    static int RenderScriptConstantBuffer_newindex(lua_State *L)
    {
        int top = lua_gettop(L);
        NamedConstantBufferTable* cb_table = (NamedConstantBufferTable*) lua_touserdata(L, 1);
        HNamedConstantBuffer cb = cb_table->m_ConstantBuffer;
        assert(cb);

        const char* name = luaL_checkstring(L, 2);
        dmhash_t name_hash = dmHashString64(name);

        if (lua_istable(L, 3))
        {
            ConstantBufferTableEntry* table_entry = cb_table->m_ConstantArrayEntries.Get(name_hash);
            // If we are re-assigning an existing entry that was previously ref'd by this function
            // we have to unref the old value, otherwise we will leak memory
            if (table_entry)
            {
                dmScript::Unref(L, LUA_REGISTRYINDEX, table_entry->m_LuaRef);
            }

            table_entry = (ConstantBufferTableEntry*) lua_newuserdata(L, sizeof(ConstantBufferTableEntry));
            luaL_getmetatable(L, RENDER_SCRIPT_CONSTANTBUFFER_ARRAY);
            lua_setmetatable(L, -2);

            lua_pushvalue(L, -1);
            int p_ref = dmScript::Ref(L, LUA_REGISTRYINDEX);
            lua_pop(L, 1);

            table_entry->m_ConstantBuffer = cb;
            table_entry->m_ConstantName   = name_hash;
            table_entry->m_LuaRef         = p_ref;

            if (cb_table->m_ConstantArrayEntries.Full())
            {
                cb_table->m_ConstantArrayEntries.SetCapacity(4, cb_table->m_ConstantArrayEntries.Size() + 1);
            }

            cb_table->m_ConstantArrayEntries.Put(name_hash, *table_entry);

            // If the table contains elements, we add them directly
            lua_pushvalue(L, 3);
            lua_pushnil(L);
            while (lua_next(L, -2) != 0)
            {
                if (!lua_isnumber(L, -2))
                {
                    return luaL_error(L, "Constant %s not set. Indices must be numbers", dmHashReverseSafe64(name_hash));
                }

                int32_t table_index_lua = lua_tointeger(L, -2);

                if (table_index_lua < 1)
                {
                    return luaL_error(L, "Constant %s[%d] not set. Indices must start from 1", dmHashReverseSafe64(name_hash), table_index_lua);
                }

                if (RenderScriptSetNamedValueFromLua(L, -1, cb, name_hash, table_index_lua - 1) != RESULT_OK)
                {
                    return luaL_error(L, "Constant %s[%d] not set. Mixing types in array not allowed", dmHashReverseSafe64(name_hash), table_index_lua);
                }
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
        }
        // TODO: If you set an entry to nil from a render script, we never clear up any memory or un-set the constant in the constant buffer.
        //       The memory will be cleared later when a CB is GC'd and setting something to nil will currently cause an exception.
        //       I (JG) think we should fix it and remove everything the constant values and table entries when this happens.
        else
        {
            RenderScriptSetNamedValueFromLua(L, 3, cb, name_hash, 0);
        }
        assert(top == lua_gettop(L));
        return 0;
    }

    static int RenderScriptConstantBufferArray_index(lua_State *L)
    {
        ConstantBufferTableEntry* table_entry = (ConstantBufferTableEntry*) lua_touserdata(L, 1);
        HNamedConstantBuffer  cb              = table_entry->m_ConstantBuffer;
        dmhash_t name_hash                    = table_entry->m_ConstantName;
        uint32_t table_index_lua              = (uint32_t) luaL_checkinteger(L, 2);
        uint32_t table_index                  = table_index_lua - 1;
        dmVMath::Vector4* values              = 0;
        uint32_t num_values                   = 0;
        dmRenderDDF::MaterialDesc::ConstantType constant_type;

        if (GetNamedConstant(cb, name_hash, &values, &num_values, &constant_type))
        {
            if (!RenderScriptPushValueFromConstantType(L, values, num_values, table_index, constant_type))
            {
                return luaL_error(L, "Constant %s[%d] not set.", dmHashReverseSafe64(name_hash), table_index_lua);
            }
            return 1;
        }
        return luaL_error(L, "Constant %s not set.", dmHashReverseSafe64(name_hash));
    }

    static int RenderScriptConstantBufferArray_newindex(lua_State *L)
    {
        int top                               = lua_gettop(L);
        ConstantBufferTableEntry* table_entry = (ConstantBufferTableEntry*) lua_touserdata(L, 1);
        HNamedConstantBuffer cb               = table_entry->m_ConstantBuffer;
        dmhash_t name_hash                    = table_entry->m_ConstantName;

        if (!lua_isnumber(L, 2))
        {
            return luaL_error(L, "Constant %s not set. Indices must be numbers", dmHashReverseSafe64(name_hash));
        }

        int32_t table_index_lua = lua_tointeger(L, 2);

        if (table_index_lua < 1)
        {
            return luaL_error(L, "Constant %s[%d] not set. Indices must start from 1", dmHashReverseSafe64(name_hash), table_index_lua);
        }

        if (RenderScriptSetNamedValueFromLua(L, 3, cb, name_hash, table_index_lua - 1) != RESULT_OK)
        {
            return luaL_error(L, "Constant %s[%d] not set. Mixing types in array not allowed", dmHashReverseSafe64(name_hash), table_index_lua);
        }
        assert(top == lua_gettop(L));

        return 0;
    }

    static const luaL_reg RenderScriptConstantBuffer_methods[] =
    {
        {0,0}
    };

    static const luaL_reg RenderScriptConstantBuffer_meta[] =
    {
        {"__gc",        RenderScriptConstantBuffer_gc},
        {"__tostring",  RenderScriptConstantBuffer_tostring},
        {"__index",     RenderScriptConstantBuffer_index},
        {"__newindex",  RenderScriptConstantBuffer_newindex},
        {0, 0}
    };

    static const luaL_reg RenderScriptConstantBufferArray_meta[] =
    {
        {"__index",     RenderScriptConstantBufferArray_index},
        {"__newindex",  RenderScriptConstantBufferArray_newindex},
        {0, 0}
    };

    static HPredicate* RenderScriptPredicate_Check(lua_State *L, int index)
    {
        return (HPredicate*)dmScript::CheckUserType(L, index, RENDER_SCRIPT_PREDICATE_TYPE_HASH, "Expected a render predicate (acquired from the render.predicate function)");
    }

    static int RenderScriptPredicate_gc (lua_State *L)
    {
        HPredicate* p = (HPredicate*)lua_touserdata(L, 1);
        DeletePredicate(*p);
        *p = 0;
        return 0;
    }

    static int RenderScriptPredicate_tostring (lua_State *L)
    {
        lua_pushfstring(L, "Predicate: %p", lua_touserdata(L, 1));
        return 1;
    }

    static const luaL_reg RenderScriptPredicate_methods[] =
    {
        {0,0}
    };

    static const luaL_reg RenderScriptPredicate_meta[] =
    {
        {"__gc",        RenderScriptPredicate_gc},
        {"__tostring",  RenderScriptPredicate_tostring},
        {0, 0}
    };

    /*# Constant buffer
     *
     * A mutable collection of shader constants created with
     * [ref:render.constant_buffer]. Assign constants by name using [type:vector4]
     * or [type:matrix4] values, or arrays of those values, then pass the buffer in
     * the `constants` option to [ref:render.draw]. Constant buffers are Lua
     * userdata and cannot be iterated with `pairs()` or `ipairs()`.
     *
     * @typedef
     * @name constant_buffer
     * @param value [type:userdata] shader constant buffer
     * @examples
     *
     * ```lua
     * local constants = render.constant_buffer()
     * constants.tint = vmath.vector4(1, 0.5, 0.5, 1)
     * render.draw(self.model_predicate, { constants = constants })
     * ```
     */

    /*# Render target
     *
     * An opaque graphics handle identifying an off-screen render target. Create
     * one with [ref:render.render_target], draw into it with
     * [ref:render.set_render_target], and release dynamically created targets with
     * [ref:render.delete_render_target]. A render-target resource handle can also
     * be obtained from [ref:resource.get_render_target_info].
     *
     * @typedef
     * @name render_target
     * @param value [type:number] opaque render-target handle
     * @examples
     *
     * ```lua
     * function init(self)
     *     local color_params = {
     *         format = graphics.TEXTURE_FORMAT_RGBA,
     *         width = 320,
     *         height = 180,
     *     }
     *     self.target = render.render_target({
     *         [graphics.BUFFER_TYPE_COLOR0_BIT] = color_params,
     *     })
     * end
     *
     * function update(self)
     *     if not self.target then
     *         return
     *     end
     *     render.set_render_target(self.target)
     *     -- Draw off-screen content here.
     *     render.set_render_target(render.RENDER_TARGET_DEFAULT)
     * end
     *
     * function on_message(self, message_id)
     *     if message_id == hash("release_render_target") and self.target then
     *         render.delete_render_target(self.target)
     *         self.target = nil
     *     end
     * end
     * ```
     */

    /*# Texture handle
     *
     * An opaque graphics handle identifying a texture. Texture handles are
     * returned by APIs such as [ref:resource.get_texture_info],
     * [ref:material.get_textures], and [ref:compute.get_textures]. Pass a handle
     * to [ref:render.enable_texture] to bind the texture in a render script. The
     * resource or render target that owns the texture controls its lifetime.
     *
     * @typedef
     * @name texture
     * @param value [type:number] opaque texture handle
     * @examples
     *
     * ```lua
     * local texture_info = resource.get_texture_info("/assets/logo.texturec")
     * local texture_handle = texture_info.handle
     * render.enable_texture("texture_sampler", texture_handle)
     * ```
     */

    /*# Material-tag render filter
     *
     * An opaque filter that selects renderable objects by material tag. Create a
     * predicate with [ref:render.predicate] and pass it to [ref:render.draw]. When
     * multiple tags are supplied, an object's material must contain all of them.
     * Predicates are intended for use in render scripts.
     *
     * @typedef
     * @name render_predicate
     * @param value [type:userdata] material-tag render filter
     * @examples
     *
     * ```lua
     * local opaque = render.predicate({ "opaque" })
     * render.draw(opaque)
     * ```
     */

    /*# create a new constant buffer.
     *
     * Constant buffers are used to set shader program variables and are optionally passed to the `render.draw()` function.
     * The buffer's constant elements can be indexed like an ordinary Lua table, but you can't iterate over them with pairs() or ipairs().
     *
     * @name render.constant_buffer
     * @return buffer [type:constant_buffer] new constant buffer
     * @examples
     *
     * Set a "tint" constant in a constant buffer in the render script:
     *
     * ```lua
     * local constants = render.constant_buffer()
     * constants.tint = vmath.vector4(1, 1, 1, 1)
     * ```
     *
     * Then use the constant buffer when drawing a predicate:
     *
     * ```lua
     * render.draw(self.my_pred, {constants = constants})
     * ```
     *
     * The constant buffer also supports array values by specifying constants in a table:
     *
     * ```lua
     * local constants = render.constant_buffer()
     * constants.light_colors    = {}
     * constants.light_colors[1] = vmath.vector4(1, 0, 0, 1)
     * constants.light_colors[2] = vmath.vector4(0, 1, 0, 1)
     * constants.light_colors[3] = vmath.vector4(0, 0, 1, 1)
     * ```
     *
     * You can also create the table by passing the vectors directly when creating the table:
     *
     * ```lua
     * local constants = render.constant_buffer()
     * constants.light_colors    = {
     *      vmath.vector4(1, 0, 0, 1)
     *      vmath.vector4(0, 1, 0, 1)
     *      vmath.vector4(0, 0, 1, 1)
     * }
     *
     * -- Add more constant to the array
     * constants.light_colors[4] = vmath.vector4(1, 1, 1, 1)
     * ```
     */
    int RenderScript_ConstantBuffer(lua_State* L)
    {
        int top = lua_gettop(L);
        (void) top;

        HNamedConstantBuffer cb            = NewNamedConstantBuffer();
        NamedConstantBufferTable* p_buffer = (NamedConstantBufferTable*) lua_newuserdata(L, sizeof(NamedConstantBufferTable));
        memset(p_buffer, 0, sizeof(NamedConstantBufferTable));

        p_buffer->m_ConstantBuffer         = cb;
        p_buffer->m_ConstantArrayEntries.Clear();

        luaL_getmetatable(L, RENDER_SCRIPT_CONSTANTBUFFER);
        lua_setmetatable(L, -2);

        assert(top + 1 == lua_gettop(L));
        return 1;
    }

    static int RenderScriptGetURL(lua_State* L)
    {
        RenderScript* script = (RenderScript*)lua_touserdata(L, 1);
        dmMessage::URL url;
        dmMessage::ResetURL(&url);
        url.m_Socket = script->m_RenderContext->m_Socket;
        dmScript::PushURL(L, url);
        return 1;
    }

    static int RenderScriptResolvePath(lua_State* L)
    {
        dmScript::PushHash(L, dmHashString64(luaL_checkstring(L, 2)));
        return 1;
    }

    static int RenderScriptIsValid(lua_State* L)
    {
        RenderScript* script = (RenderScript*)lua_touserdata(L, 1);
        lua_pushboolean(L, script != 0x0);
        return 1;
    }

    static const luaL_reg RenderScript_methods[] =
    {
        {0,0}
    };

    static const luaL_reg RenderScript_meta[] =
    {
        {dmScript::META_TABLE_GET_URL, RenderScriptGetURL},
        {dmScript::META_TABLE_RESOLVE_PATH, RenderScriptResolvePath},
        {dmScript::META_TABLE_IS_VALID, RenderScriptIsValid},
        {0, 0}
    };

    static RenderScriptInstance* AsRenderScriptInstance(void* userdata)
    {
        RenderScriptInstance* instance = (RenderScriptInstance*)userdata;
        assert(instance && instance->m_ScriptInstance.m_Type == dmScript::SCRIPT_INSTANCE_TYPE_RENDER);
        return instance;
    }

    static RenderScriptInstance* RenderScriptInstance_Check(lua_State* L, int index)
    {
        void* userdata = dmScript::CheckUserType(L, index, dmScript::SCRIPT_INSTANCE_TYPE_RENDER, "You can only access render.* functions and values from a render script instance (.render_script file)");
        return AsRenderScriptInstance(userdata);
    }

    static RenderScriptInstance* RenderScriptInstance_Check(lua_State *L)
    {
        int top = lua_gettop(L);
        (void) top;

        dmScript::GetInstance(L);
        RenderScriptInstance* i = RenderScriptInstance_Check(L, -1);
        lua_pop(L, 1);

        assert(top == lua_gettop(L));
        return i;
    }

    static int RenderScriptInstance_tostring (lua_State *L)
    {
        lua_pushfstring(L, "RenderScript: %p", lua_touserdata(L, 1));
        return 1;
    }

    static int RenderScriptInstance_index(lua_State *L)
    {
        int top = lua_gettop(L);
        (void) top;

        RenderScriptInstance* i = RenderScriptInstance_Check(L, 1);
        assert(i);

        // Try to find value in instance data
        lua_rawgeti(L, LUA_REGISTRYINDEX, i->m_RenderScriptDataReference);
        lua_pushvalue(L, 2);
        lua_gettable(L, -2);
        lua_remove(L, 3);

        assert(top + 1 == lua_gettop(L));
        return 1;
    }

    static int RenderScriptInstance_newindex(lua_State *L)
    {
        int top = lua_gettop(L);
        (void) top;

        RenderScriptInstance* i = RenderScriptInstance_Check(L, 1);
        assert(i);

        lua_rawgeti(L, LUA_REGISTRYINDEX, i->m_RenderScriptDataReference);
        lua_pushvalue(L, 2);
        lua_pushvalue(L, 3);
        lua_settable(L, -3);
        lua_pop(L, 1);

        assert(top == lua_gettop(L));

        return 0;
    }

    static int RenderScriptInstanceResolvePath(lua_State* L)
    {
        dmScript::PushHash(L, dmHashString64(luaL_checkstring(L, 2)));
        return 1;
    }

    static int RenderScriptInstanceIsValid(lua_State* L)
    {
        RenderScriptInstance* i = AsRenderScriptInstance(lua_touserdata(L, 1));
        lua_pushboolean(L, i != 0x0 && i->m_RenderContext != 0x0);
        return 1;
    }

    static int RenderScriptGetInstanceContextTableRef(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);

        const int self_index = 1;

        RenderScriptInstance* i = AsRenderScriptInstance(lua_touserdata(L, self_index));
        lua_pushnumber(L, i ? i->m_ContextTableReference : LUA_NOREF);

        return 1;
    }

    static int RenderScriptGetInstanceDataTableRef(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);

        RenderScriptInstance* i = AsRenderScriptInstance(lua_touserdata(L, 1));
        lua_pushnumber(L, i ? i->m_RenderScriptDataReference : LUA_NOREF);

        return 1;
    }

    static int RenderScriptGetUniqueScriptId(lua_State* L)
    {
        RenderScriptInstance* inst = AsRenderScriptInstance(lua_touserdata(L, 1));
        lua_pushinteger(L, (lua_Integer)inst->m_UniqueScriptId);
        return 1;
    }

    static const luaL_reg RenderScriptInstance_methods[] =
    {
        {0,0}
    };

    static const luaL_reg RenderScriptInstance_meta[] =
    {
        {"__tostring",                                  RenderScriptInstance_tostring},
        {"__index",                                     RenderScriptInstance_index},
        {"__newindex",                                  RenderScriptInstance_newindex},
        {dmScript::META_TABLE_RESOLVE_PATH,             RenderScriptInstanceResolvePath},
        {dmScript::META_TABLE_IS_VALID,                 RenderScriptInstanceIsValid},
        {dmScript::META_GET_INSTANCE_CONTEXT_TABLE_REF, RenderScriptGetInstanceContextTableRef},
        {dmScript::META_GET_INSTANCE_DATA_TABLE_REF,    RenderScriptGetInstanceDataTableRef},
        {dmScript::META_GET_UNIQUE_SCRIPT_ID,           RenderScriptGetUniqueScriptId},
        {0, 0}
    };

    static inline dmGraphics::BufferType CheckBufferType(lua_State* L, int index)
    {
        dmGraphics::BufferType buffer_type = (dmGraphics::BufferType) luaL_checkinteger(L, index);

        if (!(buffer_type == dmGraphics::BUFFER_TYPE_COLOR0_BIT ||
              buffer_type == dmGraphics::BUFFER_TYPE_COLOR1_BIT ||
              buffer_type == dmGraphics::BUFFER_TYPE_COLOR2_BIT ||
              buffer_type == dmGraphics::BUFFER_TYPE_COLOR3_BIT ||
              buffer_type == dmGraphics::BUFFER_TYPE_DEPTH_BIT  ||
              buffer_type == dmGraphics::BUFFER_TYPE_STENCIL_BIT))
        {
            return (dmGraphics::BufferType) luaL_error(L, "Unknown buffer type supplied (%d).", (int) buffer_type);
        }

        return buffer_type;
    }

    static void CheckRenderTargetSize(lua_State* L, RenderScriptInstance* i, lua_Integer width, lua_Integer height)
    {
        int32_t width_i = (int32_t) width;
        int32_t height_i = (int32_t) height;

        if (width <= 0 || height <= 0)
        {
            luaL_error(L, "Invalid render target size: width %d and height %d. Width and height must be greater than 0.",
                width_i, height_i);
        }

        uint32_t max_tex_size = dmGraphics::GetMaxTextureSize(i->m_RenderContext->m_GraphicsContext);
        if ((uint32_t) width > max_tex_size || (uint32_t) height > max_tex_size)
        {
            luaL_error(L, "Render target size %d x %d exceeds max supported texture size %u for this platform.",
                       width_i, height_i, max_tex_size);
        }
    }

    static void ClearRenderScriptCommands(RenderScriptInstance* instance)
    {
        dmArray<Command> empty;
        instance->m_CommandBuffer.Swap(empty);
        instance->m_RecordingFrame = 0;
        instance->m_RecordingResult = RENDER_FRAME_OK;
    }

    static HRenderFrameStorage GetRenderScriptScratchFrame(RenderScriptInstance* instance)
    {
        if (!instance->m_ScratchFrame)
        {
            const RenderFrameLimits component_limits = {};
            RenderFrameLimits limits;
            instance->m_RecordingResult = CalculateRenderFrameLimits(instance->m_RenderContext, component_limits, &limits);
            if (instance->m_RecordingResult != RENDER_FRAME_OK)
            {
                return 0;
            }
            instance->m_ScratchFrame = NewRenderFrame(limits, false);
            if (!instance->m_ScratchFrame)
            {
                instance->m_RecordingResult = RENDER_FRAME_OUT_OF_MEMORY;
            }
        }
        return instance->m_ScratchFrame;
    }

    bool InsertCommand(RenderScriptInstance* i, const Command& command)
    {
        if (i->m_RecordingResult != RENDER_FRAME_OK)
        {
            return false;
        }
        if (!i->m_RecordingFrame)
        {
            // init/on_message/on_reload have no submitted frame. Record their commands
            // with identical ownership, but discard them at the next update boundary.
            ClearRenderScriptCommands(i);
            HRenderFrameStorage frame = GetRenderScriptScratchFrame(i);
            if (!frame)
            {
                return false;
            }
            ResetRenderFrame(frame);
            BeginRenderFrame(frame, 1);
            i->m_RecordingFrame = frame;
        }
        if (i->m_CommandBuffer.Size() == i->m_CommandCapacity)
        {
            i->m_RecordingResult = FailRenderFrame(i->m_RecordingFrame, RENDER_FRAME_CAPACITY_EXCEEDED);
            return false;
        }
        if (!i->m_CommandBuffer.Begin())
        {
            // Reserve once and write commands directly into their final frame storage.
            // Finalization trims the visible table to the initialized prefix.
            void* commands;
            i->m_RecordingResult = AllocateRenderFrameTable(i->m_RecordingFrame, RENDER_COMMAND_TABLE_TYPE,
                                                            i->m_CommandCapacity, sizeof(Command), alignof(Command), &i->m_CommandTable, &commands);
            if (i->m_RecordingResult != RENDER_FRAME_OK)
            {
                return false;
            }
            i->m_CommandBuffer.Set((Command*)commands, 0, i->m_CommandCapacity, true);
        }

        const uint32_t count = i->m_CommandBuffer.Size();
        // Selection persists between updates, while Lua can edit camera values between
        // draws. Capture at each draw, before Lua can mutate or collect its operands.
        const bool capture_camera = command.m_Type == COMMAND_TYPE_DRAW || command.m_Type == COMMAND_TYPE_DRAW_DEBUG3D;
        i->m_RecordingResult = RecordRenderCommand(i->m_RenderContext, i->m_RecordingFrame, command,
                                                   i->m_CommandBuffer.Begin() + count, i->m_SelectedRenderCamera, i->m_SelectedCameraUseFrustum, capture_camera);
        if (i->m_RecordingResult != RENDER_FRAME_OK)
        {
            return false;
        }
        i->m_CommandBuffer.SetSize(count + 1);
        if (command.m_Type == COMMAND_TYPE_SET_RENDER_CAMERA)
        {
            i->m_SelectedRenderCamera = (HRenderCamera)command.m_Operands[0];
            i->m_SelectedCameraUseFrustum = command.m_Operands[1] != 0;
        }
        return true;
    }

    static bool InsertDrawCommand(RenderScriptInstance* i, HPredicate predicate, HNamedConstantBuffer constant_buffer, FrustumOptions* frustum_options, SortOrder sort_order)
    {
        return InsertCommand(i, Command(COMMAND_TYPE_DRAW, (uint64_t)predicate, (uint64_t)constant_buffer, (uint64_t)frustum_options, (uint64_t)sort_order));
    }

    static bool InsertDispatchComputeCommand(RenderScriptInstance* i, uint32_t group_count_x, uint32_t group_count_y, uint32_t group_count_z, HNamedConstantBuffer constant_buffer)
    {
        return InsertCommand(i, Command(COMMAND_TYPE_DISPATCH_COMPUTE, group_count_x, group_count_y, group_count_z, (uint64_t)constant_buffer));
    }

    /*# enables a render state
     *
     * Enables a particular render state. The state will be enabled until disabled.
     *
     * @name render.enable_state
     * @param state [type:graphics.STATE] state to enable
     *
     * - `graphics.STATE_DEPTH_TEST`
     * - `graphics.STATE_STENCIL_TEST`
     * - `graphics.STATE_BLEND`
     * - `graphics.STATE_ALPHA_TEST` ([icon:iOS][icon:android] not available on iOS and Android)
     * - `graphics.STATE_CULL_FACE`
     * - `graphics.STATE_POLYGON_OFFSET_FILL`
     *
     * @examples
     *
     * Enable stencil test when drawing the gui predicate, then disable it:
     *
     * ```lua
     * render.enable_state(graphics.STATE_STENCIL_TEST)
     * render.draw(self.gui_pred)
     * render.disable_state(graphics.STATE_STENCIL_TEST)
     * ```
     */
    int RenderScript_EnableState(lua_State* L)
    {
        int top = lua_gettop(L);
        (void) top;

        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        uint32_t state = luaL_checkinteger(L, 1);

        if (state != dmGraphics::STATE_DEPTH_TEST &&
            state != dmGraphics::STATE_STENCIL_TEST &&
            state != dmGraphics::STATE_ALPHA_TEST &&
            state != dmGraphics::STATE_BLEND &&
            state != dmGraphics::STATE_CULL_FACE &&
            state != dmGraphics::STATE_POLYGON_OFFSET_FILL)
        {
            return luaL_error(L, "Invalid state: %s.enable_state(%d).", RENDER_SCRIPT_LIB_NAME, state);
        }
        if (InsertCommand(i, Command(COMMAND_TYPE_ENABLE_STATE, state)))
        {
            assert(top == lua_gettop(L));
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# disables a render state
     *
     * Disables a render state.
     *
     * @name render.disable_state
     * @param state [type:graphics.STATE] state to disable
     *
     * - `graphics.STATE_DEPTH_TEST`
     * - `graphics.STATE_STENCIL_TEST`
     * - `graphics.STATE_BLEND`
     * - `graphics.STATE_ALPHA_TEST` ([icon:iOS][icon:android] not available on iOS and Android)
     * - `graphics.STATE_CULL_FACE`
     * - `graphics.STATE_POLYGON_OFFSET_FILL`
     *
     * @examples
     * Disable face culling when drawing the tile predicate:
     *
     * ```lua
     * render.disable_state(graphics.STATE_CULL_FACE)
     * render.draw(self.tile_pred)
     * ```
     */
    int RenderScript_DisableState(lua_State* L)
    {
        int top = lua_gettop(L);
        (void) top;

        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        uint32_t state = luaL_checkinteger(L, 1);
        if (state != dmGraphics::STATE_DEPTH_TEST &&
            state != dmGraphics::STATE_STENCIL_TEST &&
            state != dmGraphics::STATE_ALPHA_TEST &&
            state != dmGraphics::STATE_BLEND &&
            state != dmGraphics::STATE_CULL_FACE &&
            state != dmGraphics::STATE_POLYGON_OFFSET_FILL)
        {
            return luaL_error(L, "Invalid state: %s.disable_state(%d).", RENDER_SCRIPT_LIB_NAME, state);
        }
        if (InsertCommand(i, Command(COMMAND_TYPE_DISABLE_STATE, state)))
        {
            assert(top == lua_gettop(L));
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# sets the render viewport
     *
     * Set the render viewport to the specified rectangle.
     *
     * @name render.set_viewport
     * @param x [type:integer] left corner
     * @param y [type:integer] bottom corner
     * @param width [type:integer] viewport width
     * @param height [type:integer] viewport height
     * @examples
     *
     * ```lua
     * -- Set the viewport to the window dimensions.
     * render.set_viewport(0, 0, render.get_window_width(), render.get_window_height())
     * ```
     */
    int RenderScript_SetViewport(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        int32_t x = luaL_checkinteger(L, 1);
        int32_t y = luaL_checkinteger(L, 2);
        int32_t width = luaL_checkinteger(L, 3);
        int32_t height = luaL_checkinteger(L, 4);
        if (InsertCommand(i, Command(COMMAND_TYPE_SET_VIEWPORT, x, y, width, height)))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# creates a new render target
     * Creates a new render target according to the supplied
     * specification table.
     *
     * The render target can be created to support multiple color attachments. Each attachment can have different format settings and texture filters,
     * but attachments must be added in sequence, meaning you cannot create a render target at slot 0 and 3.
     * Instead it has to be created with all four buffer types ranging from [0..3] (as denoted by graphics.BUFFER_TYPE_COLORX_BIT where 'X' is the attachment you want to create).
     * It is not guaranteed that the device running the script can support creating render targets with multiple color attachments. To check if the device can support multiple attachments,
     * you can check if the `render` table contains any of the `BUFFER_TYPE_COLOR1_BIT`, `BUFFER_TYPE_COLOR2_BIT` or `BUFFER_TYPE_COLOR3_BIT` constants:
     *
     * ```lua
     * function init(self)
     *     if graphics.BUFFER_TYPE_COLOR1_BIT == nil then
     *         -- this devices does not support multiple color attachments
     *     end
     * end
     * ```
     *
     * @name render.render_target
     * @param parameters [type:render.render_target_params] render-target parameters
     * @return render_target [type:render_target] new render target
     * @examples
     *
     * How to create a new render target and draw to it:
     *
     * ```lua
     * function init(self)
     *     -- render target buffer parameters
     *     local color_params = { format = graphics.TEXTURE_FORMAT_RGBA,
     *                            width = render.get_window_width(),
     *                            height = render.get_window_height(),
     *                            min_filter = graphics.TEXTURE_FILTER_LINEAR,
     *                            mag_filter = graphics.TEXTURE_FILTER_LINEAR,
     *                            u_wrap = graphics.TEXTURE_WRAP_CLAMP_TO_EDGE,
     *                            v_wrap = graphics.TEXTURE_WRAP_CLAMP_TO_EDGE }
     *     local depth_params = { format = graphics.TEXTURE_FORMAT_DEPTH,
     *                            width = render.get_window_width(),
     *                            height = render.get_window_height(),
     *                            u_wrap = graphics.TEXTURE_WRAP_CLAMP_TO_EDGE,
     *                            v_wrap = graphics.TEXTURE_WRAP_CLAMP_TO_EDGE }
     *     self.my_render_target = render.render_target({sample_count = 4, [graphics.BUFFER_TYPE_COLOR0_BIT] = color_params, [graphics.BUFFER_TYPE_DEPTH_BIT] = depth_params })
     * end
     *
     * function update(self, dt)
     *     -- enable target so all drawing is done to it
     *     render.set_render_target(self.my_render_target)
     *
     *     -- draw a predicate to the render target
     *     render.draw(self.my_pred)
     * end
     * ```
     *
     * How to create a render target with multiple outputs:
     *
     * ```lua
     * function init(self)
     *     -- render target buffer parameters
     *     local color_params_rgba = { format = graphics.TEXTURE_FORMAT_RGBA,
     *                                 width = render.get_window_width(),
     *                                 height = render.get_window_height(),
     *                                 min_filter = graphics.TEXTURE_FILTER_LINEAR,
     *                                 mag_filter = graphics.TEXTURE_FILTER_LINEAR,
     *                                 u_wrap = graphics.TEXTURE_WRAP_CLAMP_TO_EDGE,
     *                                 v_wrap = graphics.TEXTURE_WRAP_CLAMP_TO_EDGE }
     *     local color_params_float = { format = graphics.TEXTURE_FORMAT_RG32F,
     *                            width = render.get_window_width(),
     *                            height = render.get_window_height(),
     *                            min_filter = graphics.TEXTURE_FILTER_LINEAR,
     *                            mag_filter = graphics.TEXTURE_FILTER_LINEAR,
     *                            u_wrap = graphics.TEXTURE_WRAP_CLAMP_TO_EDGE,
     *                            v_wrap = graphics.TEXTURE_WRAP_CLAMP_TO_EDGE }
     *
     *
     *     -- Create a render target with three color attachments
     *     -- Note: No depth buffer is attached here
     *     self.my_render_target = render.render_target({
     *            [graphics.BUFFER_TYPE_COLOR0_BIT] = color_params_rgba,
     *            [graphics.BUFFER_TYPE_COLOR1_BIT] = color_params_rgba,
     *            [graphics.BUFFER_TYPE_COLOR2_BIT] = color_params_float, })
     * end
     *
     * function update(self, dt)
     *     -- set target so all drawing is done to it
     *     render.set_render_target(self.my_render_target)
     *
     *     -- draw a predicate to the render target
     *     render.draw(self.my_pred)
     * end
     * ```
     *
     */
    int RenderScript_RenderTarget(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 1);

        RenderScriptInstance* i = RenderScriptInstance_Check(L);

        // Legacy support
        int table_index = 2;
        if (lua_istable(L, 1))
        {
            table_index = 1;
        }

        const char* required_keys[] = { "format", "width", "height" };
        const int required_keys_count = sizeof(required_keys) / sizeof(required_keys[0]);
        uint32_t buffer_type_flags = 0;
        luaL_checktype(L, table_index, LUA_TTABLE);

        dmGraphics::RenderTargetCreationParams params = {};
        params.m_SampleCount = 1;

        lua_pushnil(L);                     // [-0,+1 = 1] first key
        while (lua_next(L, table_index))    // [-1,+2 = 2] pop key, push key-value (buffer_type and table)
        {
            if (lua_type(L, -2) == LUA_TSTRING && strcmp(lua_tostring(L, -2), RENDER_SCRIPT_SAMPLE_COUNT_NAME) == 0)
            {
                lua_Integer sample_count = luaL_checkinteger(L, -1);
                if (sample_count < 1)
                {
                    lua_pop(L, 2);
                    return DM_LUA_ERROR("Invalid render target sample count: %d. Sample count must be greater than 0.", (int) sample_count);
                }
                params.m_SampleCount = (uint32_t) sample_count;
                lua_pop(L, 1);
                continue;
            }
            if (lua_type(L, -2) == LUA_TSTRING && strcmp(lua_tostring(L, -2), RENDER_SCRIPT_TEXTURE_TYPE_NAME) == 0)
            {
                dmGraphics::TextureType texture_type = (dmGraphics::TextureType) luaL_checkinteger(L, -1);
                if (texture_type != dmGraphics::TEXTURE_TYPE_2D && texture_type != dmGraphics::TEXTURE_TYPE_CUBE_MAP)
                {
                    lua_pop(L, 2);
                    return DM_LUA_ERROR("Invalid render target texture type: %d. Expected graphics.TEXTURE_TYPE_2D or graphics.TEXTURE_TYPE_CUBE_MAP.", (int) texture_type);
                }
                params.m_TextureType = texture_type;
                lua_pop(L, 1);
                continue;
            }

            dmGraphics::BufferType buffer_type    = CheckBufferType(L, -2);
            buffer_type_flags                    |= (uint32_t) buffer_type;
            dmGraphics::TextureParams* p          = 0;
            dmGraphics::TextureCreationParams* cp = 0;
            lua_Integer width                     = 0;
            lua_Integer height                    = 0;

            if (dmGraphics::IsColorBufferType(buffer_type))
            {
                uint32_t color_index = dmGraphics::GetBufferTypeIndex(buffer_type);
                p  = &params.m_ColorBufferParams[color_index];
                cp = &params.m_ColorBufferCreationParams[color_index];

                // Preserve color contents across target switches and frames, as OpenGL does.
                params.m_ColorBufferLoadOps[color_index]  = dmGraphics::ATTACHMENT_OP_LOAD;
                params.m_ColorBufferStoreOps[color_index] = dmGraphics::ATTACHMENT_OP_STORE;
            }
            else if (buffer_type == dmGraphics::BUFFER_TYPE_DEPTH_BIT)
            {
                p  = &params.m_DepthBufferParams;
                cp = &params.m_DepthBufferCreationParams;
            }
            else if (buffer_type == dmGraphics::BUFFER_TYPE_STENCIL_BIT)
            {
                p  = &params.m_StencilBufferParams;
                cp = &params.m_StencilBufferCreationParams;
            }
            else
            {
                lua_pop(L, 2); // [-2,+0 = 0] pop key-value pair
                return DM_LUA_ERROR("Invalid buffer type supplied to %s.render_target: (%d)", RENDER_SCRIPT_LIB_NAME, (uint32_t) buffer_type);
            }

            luaL_checktype(L, -1, LUA_TTABLE);

            // Verify that required keys are supplied
            for (uint32_t i = 0; i < required_keys_count; ++i)
            {
                const char* key = required_keys[i];
                lua_pushstring(L, key); // [-0,+1 = 3] push key
                lua_gettable(L, -2);    // [-1,+1 = 3] pop key, push value
                if (lua_isnil(L, -1))
                {
                    lua_pop(L, 3);      // [-3,+0 = 0] pop value and key-value pair
                    return DM_LUA_ERROR("Required parameter key not found: '%s'", key);
                }
                lua_pop(L, 1);          // [-1,+0 = 2] pop value
            }

            lua_pushnil(L);             // [-0,+1 = 3] first key
            while (lua_next(L, -2))     // [-1,+2 = 4] pop key, push key-value pair
            {
                const char* key = luaL_checkstring(L, -2);
                if (lua_isnil(L, -1) != 0)
                {
                    lua_pop(L, 4);          // [-4,+0 = 0] pop key-value pair and key-value pair
                    return DM_LUA_ERROR("nil value supplied to %s.render_target: %s.", RENDER_SCRIPT_LIB_NAME, key);
                }

                if (strncmp(key, RENDER_SCRIPT_FORMAT_NAME, strlen(RENDER_SCRIPT_FORMAT_NAME)) == 0)
                {
                    p->m_Format = (dmGraphics::TextureFormat)(int) luaL_checkinteger(L, -1);
                    if(buffer_type == dmGraphics::BUFFER_TYPE_DEPTH_BIT)
                    {
                        if(p->m_Format != dmGraphics::TEXTURE_FORMAT_DEPTH)
                        {
                            lua_pop(L, 4);  // [-4,+0 = 0] pop key-value pair and key-value pair
                            return DM_LUA_ERROR("The only valid format for depth buffers is FORMAT_DEPTH.");
                        }
                    }
                    if(buffer_type == dmGraphics::BUFFER_TYPE_STENCIL_BIT)
                    {
                        if(p->m_Format != dmGraphics::TEXTURE_FORMAT_STENCIL)
                        {
                            lua_pop(L, 4);  // [-4,+0 = 0] pop key-value pair and key-value pair
                            return DM_LUA_ERROR("The only valid format for stencil buffers is FORMAT_STENCIL.");
                        }
                    }
                }
                else if (strncmp(key, RENDER_SCRIPT_WIDTH_NAME, strlen(RENDER_SCRIPT_WIDTH_NAME)) == 0)
                {
                    width = luaL_checkinteger(L, -1);
                }
                else if (strncmp(key, RENDER_SCRIPT_HEIGHT_NAME, strlen(RENDER_SCRIPT_HEIGHT_NAME)) == 0)
                {
                    height = luaL_checkinteger(L, -1);
                }
                else if (strncmp(key, RENDER_SCRIPT_MIN_FILTER_NAME, strlen(RENDER_SCRIPT_MIN_FILTER_NAME)) == 0)
                {
                    p->m_MinFilter = (dmGraphics::TextureFilter)(int)luaL_checkinteger(L, -1);
                }
                else if (strncmp(key, RENDER_SCRIPT_MAG_FILTER_NAME, strlen(RENDER_SCRIPT_MAG_FILTER_NAME)) == 0)
                {
                    p->m_MagFilter = (dmGraphics::TextureFilter)(int)luaL_checkinteger(L, -1);
                }
                else if (strncmp(key, RENDER_SCRIPT_U_WRAP_NAME, strlen(RENDER_SCRIPT_U_WRAP_NAME)) == 0)
                {
                    p->m_UWrap = (dmGraphics::TextureWrap)(int)luaL_checkinteger(L, -1);
                }
                else if (strncmp(key, RENDER_SCRIPT_V_WRAP_NAME, strlen(RENDER_SCRIPT_V_WRAP_NAME)) == 0)
                {
                    p->m_VWrap = (dmGraphics::TextureWrap)(int)luaL_checkinteger(L, -1);
                }
                else if (strncmp(key, RENDER_SCRIPT_W_WRAP_NAME, strlen(RENDER_SCRIPT_W_WRAP_NAME)) == 0)
                {
                    p->m_WWrap = (dmGraphics::TextureWrap)(int)luaL_checkinteger(L, -1);
                }
                else if (strncmp(key, RENDER_SCRIPT_FLAGS_NAME, strlen(RENDER_SCRIPT_FLAGS_NAME)) == 0)
                {
                    int flags = luaL_checkinteger(L, -1);
                    if (buffer_type == dmGraphics::BUFFER_TYPE_DEPTH_BIT)
                    {
                        params.m_DepthTexture = flags & RENDER_SCRIPT_FLAG_TEXTURE_BIT;
                    }
                    else if (buffer_type == dmGraphics::BUFFER_TYPE_STENCIL_BIT && flags & RENDER_SCRIPT_FLAG_TEXTURE_BIT)
                    {
                        dmLogWarning("Creating a render target with a stencil texture attachment is currently not supported, defaulting to render buffer.");
                    }
                }
                else
                {
                    lua_pop(L, 4);  // [-4,+0 = 0] pop key-value pair and key-value pair
                    return DM_LUA_ERROR("Unknown key supplied to %s.rendertarget: %s. Available keys are: %s, %s, %s, %s, %s, %s, %s, %s, %s.",
                        RENDER_SCRIPT_LIB_NAME, key,
                        RENDER_SCRIPT_FORMAT_NAME,
                        RENDER_SCRIPT_WIDTH_NAME,
                        RENDER_SCRIPT_HEIGHT_NAME,
                        RENDER_SCRIPT_MIN_FILTER_NAME,
                        RENDER_SCRIPT_MAG_FILTER_NAME,
                        RENDER_SCRIPT_U_WRAP_NAME,
                        RENDER_SCRIPT_V_WRAP_NAME,
                        RENDER_SCRIPT_W_WRAP_NAME,
                        RENDER_SCRIPT_FLAGS_NAME);
                }
                lua_pop(L, 1);  // [-1,+0 = 3] pop value, keep key for next iteration
            }
            lua_pop(L, 1);      // [-1,+0 = 1] pop value, keep key for next iteration

            CheckRenderTargetSize(L, i, width, height);

            p->m_Width = (uint32_t) width;
            p->m_Height = (uint32_t) height;
            cp->m_Width = p->m_Width;
            cp->m_Height = p->m_Height;
        }

        dmGraphics::HRenderTarget render_target;
        {
            DM_MEMORY_SCOPE("Render/ScriptTargets");
            render_target = dmGraphics::NewRenderTarget(i->m_RenderContext->m_GraphicsContext, buffer_type_flags, params);
        }
        if (render_target == 0)
        {
            return DM_LUA_ERROR("Unable to create render target.");
        }
        assert(dmGraphics::GetAssetType(render_target) == dmGraphics::ASSET_TYPE_RENDER_TARGET);

        lua_pushnumber(L, render_target);

        return 1;
    }

    static inline const char* AssetHandleToString(dmGraphics::HAssetHandle asset_handle, char* buf, uint32_t buf_size)
    {
        dmSnPrintf(buf, buf_size, "(asset %d type=%s)",
            dmGraphics::GetOpaqueHandle(asset_handle),
            dmGraphics::GetAssetTypeLiteral(dmGraphics::GetAssetType(asset_handle)));
        return buf;
    }

    static dmGraphics::HAssetHandle CheckAssetHandle(lua_State* L, int index, dmGraphics::HContext graphics_context, dmGraphics::AssetType expected_type)
    {
        assert(lua_isnumber(L, index));

        dmGraphics::HAssetHandle asset_handle = (dmGraphics::HAssetHandle) lua_tonumber(L, 1);
        if (!dmGraphics::IsAssetHandleValid(graphics_context, asset_handle))
        {
            char buf[128];
            luaL_error(L, "Asset handle '%s' is not valid.", AssetHandleToString(asset_handle, buf, sizeof(buf)));
            return (dmGraphics::HAssetHandle) -1;
        }
        else if (dmGraphics::GetAssetType(asset_handle) != expected_type)
        {
            char buf[128];
            luaL_error(L, "Asset handle '%s' does not have the correct type.", AssetHandleToString(asset_handle, buf, sizeof(buf)));
            return (dmGraphics::HAssetHandle) -1;
        }
        return asset_handle;
    }

    static dmGraphics::HRenderTarget CheckRenderTarget(lua_State* L, int index, RenderScriptInstance* i)
    {
        if(lua_isnumber(L, index))
        {
            return (dmGraphics::HRenderTarget) CheckAssetHandle(L, index, i->m_RenderContext->m_GraphicsContext, dmGraphics::ASSET_TYPE_RENDER_TARGET);
        }
        else if (dmScript::IsHash(L, index) || lua_isstring(L, index))
        {
            dmhash_t rt_id                  = dmScript::CheckHashOrString(L, index);
            RenderResource* render_resource = i->m_RenderResources.Get(rt_id);

            if (render_resource == 0x0)
            {
                return luaL_error(L, "Could not find render target '%s'", dmHashReverseSafe64(rt_id));
            }

            if (render_resource->m_Type != RENDER_RESOURCE_TYPE_RENDER_TARGET)
            {
                return luaL_error(L, "Render resource is not a render target");
            }

            return render_resource->GetHandle();
        }
        return luaL_error(L, "Invalid render target.");
    }

    /*# deletes a render target
     *
     * Deletes a render target created by a render script.
     * You cannot delete a render target resource.
     *
     * @name render.delete_render_target
     * @param render_target [type:render_target] render target to delete
     * @examples
     *
     * How to delete a render target:
     *
     * ```lua
     *  render.delete_render_target(self.my_render_target)
     * ```
     */
    int RenderScript_DeleteRenderTarget(lua_State* L)
    {
        if (!lua_isnumber(L, 1))
        {
            return luaL_error(L, "Invalid render target (nil) supplied to %s.delete_render_target.", RENDER_SCRIPT_LIB_NAME);
        }

        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        dmGraphics::HRenderTarget render_target = (dmGraphics::HRenderTarget) CheckAssetHandle(L, 1, i->m_RenderContext->m_GraphicsContext, dmGraphics::ASSET_TYPE_RENDER_TARGET);
        dmGraphics::DeleteRenderTarget(i->m_RenderContext->m_GraphicsContext, render_target);
        return 0;
    }

    /*#
     * @name render.RENDER_TARGET_DEFAULT
     * @constant [type:render_target]
     */

    /*# sets a render target
     *
     * Sets a render target. Subsequent draw operations will be to the
     * render target until it is replaced by a subsequent call to set_render_target.
     * This function supports render targets created by a render script, or a render target resource.
     *
     * @name render.set_render_target
     * @param [render_target] [type:render_target|string|hash|nil] render target to set. Omit it, pass `nil`, or use render.RENDER_TARGET_DEFAULT to set the default render target
     * @param [options] [type:render.set_render_target_options] optional render-target activation options
     *
     * `face`
     * : [type:number] Cubemap face selected for rendering. This option is valid only for cubemap render targets and defaults to `graphics.CUBEMAP_FACE_POSITIVE_X`.
     *
     * - `graphics.CUBEMAP_FACE_POSITIVE_X`
     * - `graphics.CUBEMAP_FACE_NEGATIVE_X`
     * - `graphics.CUBEMAP_FACE_POSITIVE_Y`
     * - `graphics.CUBEMAP_FACE_NEGATIVE_Y`
     * - `graphics.CUBEMAP_FACE_POSITIVE_Z`
     * - `graphics.CUBEMAP_FACE_NEGATIVE_Z`
     *
     * @examples
     *
     * How to set a render target and draw to it and then switch back to the default render target
     * The render target defines the depth/stencil buffers as transient, when set_render_target is called the next time the buffers may be invalidated and allow for optimisations depending on driver support
     *
     * ```lua
     * function update(self, dt)
     *     -- set render target so all drawing is done to it
     *     render.set_render_target(self.my_render_target, { transient = { graphics.BUFFER_TYPE_DEPTH_BIT, graphics.BUFFER_TYPE_STENCIL_BIT } } )
     *
     *     -- draw a predicate to the render target
     *     render.draw(self.my_pred)
     *
     *     -- set default render target. This also invalidates the depth and stencil buffers of the current target (self.my_render_target)
     *     --  which can be an optimisation on some hardware
     *     render.set_render_target(render.RENDER_TARGET_DEFAULT)
     *
     * end
     * ```
     *
     * ```lua
     * function update(self, dt)
     *     -- set render target by a render target resource identifier
     *     render.set_render_target('my_rt_resource')
     *
     *     -- draw a predicate to the render target
     *     render.draw(self.my_pred)
     *
     *     -- reset the render target to the default backbuffer
     *     render.set_render_target(render.RENDER_TARGET_DEFAULT)
     *
     * end
     * ```
    */
    int RenderScript_SetRenderTarget(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        dmGraphics::HRenderTarget render_target = 0;

        if (lua_gettop(L) > 0)
        {
            if (!lua_isnil(L, 1))
                render_target = CheckRenderTarget(L, 1, i);
        }

        uint32_t transient_buffer_types = 0;
        dmGraphics::CubeMapFace cube_map_face = dmGraphics::CUBEMAP_FACE_POSITIVE_X;
        bool has_explicit_face = false;
        if (lua_gettop(L) > 1)
        {
            luaL_checktype(L, 2, LUA_TTABLE);
            lua_pushvalue(L, 2);
            lua_getfield(L, -1, "transient");
            if(!lua_isnil(L, -1))
            {
                lua_pushnil(L);
                while (lua_next(L, -2))
                {
                    transient_buffer_types |= luaL_checkint(L, -1);
                    lua_pop(L, 1);
                }
            }
            lua_pop(L, 1);

            lua_getfield(L, -1, "face");
            if (!lua_isnil(L, -1))
            {
                int face = luaL_checkint(L, -1);
                if (face < dmGraphics::CUBEMAP_FACE_POSITIVE_X || face >= dmGraphics::CUBEMAP_FACE_COUNT)
                {
                    lua_pop(L, 2);
                    return DM_LUA_ERROR("Invalid cubemap face: %d.", face);
                }
                cube_map_face = (dmGraphics::CubeMapFace) face;
                has_explicit_face = true;
            }
            lua_pop(L, 2);
        }

        if (has_explicit_face && (render_target == 0 || dmGraphics::GetRenderTargetTextureType(i->m_RenderContext->m_GraphicsContext, render_target) != dmGraphics::TEXTURE_TYPE_CUBE_MAP))
        {
            return DM_LUA_ERROR("The 'face' option can only be used with a cubemap render target.");
        }

        if (InsertCommand(i, Command(COMMAND_TYPE_SET_RENDER_TARGET, render_target, transient_buffer_types, cube_map_face)))
        {
            return 0;
        }
        else
        {
            return DM_LUA_ERROR("Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# sets the render target size
     *
     * Sets the render target size for a render target created from
     * either a render script, or from a render target resource.
     * Cubemap render targets require equal width and height.
     *
     * @name render.set_render_target_size
     * @param render_target [type:render_target|string|hash] render target to set size for
     * @param width [type:integer] new render target width
     * @param height [type:integer] new render target height
     * @examples
     *
     * Resize render targets to the current window size:
     *
     * ```lua
     * render.set_render_target_size(self.my_render_target, render.get_window_width(), render.get_window_height())
     * render.set_render_target_size('my_rt_resource', render.get_window_width(), render.get_window_height())
     * ```
     */
    int RenderScript_SetRenderTargetSize(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        dmGraphics::HRenderTarget render_target = CheckRenderTarget(L, 1, i);
        lua_Integer width = luaL_checkinteger(L, 2);
        lua_Integer height = luaL_checkinteger(L, 3);

        CheckRenderTargetSize(L, i, width, height);
        if (dmGraphics::GetRenderTargetTextureType(i->m_RenderContext->m_GraphicsContext, render_target) == dmGraphics::TEXTURE_TYPE_CUBE_MAP && width != height)
        {
            return DM_LUA_ERROR("Cubemap render target dimensions must be square.");
        }
        dmGraphics::SetRenderTargetSize(i->m_RenderContext->m_GraphicsContext, render_target, (uint32_t) width, (uint32_t) height);
        return 0;
    }

    /*# sets a texture to the render state
     *
     * Sets the specified texture handle for a render target attachment or a regular texture
     * that should be used for rendering. The texture can be bound to either a texture unit
     * or to a sampler name by a hash or a string.
     * A texture can be bound to multiple units and sampler names at the same time,
     * the actual binding will be applied to the shaders when a shader program is bound.
     *
     * When mixing binding using both units and sampler names, you might end up in situations
     * where two different textures will be applied to the same bind location in the shader.
     * In this case, the texture set to the named sampler will take precedence over the unit.
     *
     * Note that you can bind multiple sampler names to the same texture, in case you want to reuse
     * the same texture for differnt use-cases. It is however recommended that you use the same name
     * everywhere for the textures that should be shared across different materials.
     *
     * @name render.enable_texture
     * @param binding [type:number|string|hash] texture binding, either by texture unit, string or hash for the sampler name that the texture should be bound to
     * @param handle_or_name [type:texture|string|hash] render target or texture handle that should be bound, or a named resource in the "Render Resource" table in the currently assigned .render file
     * @param [buffer_type] [type:graphics.BUFFER_TYPE] optional render-target attachment. Defaults to `graphics.BUFFER_TYPE_COLOR0_BIT`. Depth and stencil attachments must have been created as textures; color attachments beyond the first require a render target with multiple color attachments (up to four are supported).
     *
     * @examples
     *
     * ```lua
     * function update(self, dt)
     *     -- enable target so all drawing is done to it
     *     render.set_render_target(self.my_render_target)
     *
     *     -- draw a predicate to the render target
     *     render.draw(self.my_pred)
     *
     *     -- disable target
     *     render.set_render_target(render.RENDER_TARGET_DEFAULT)
     *
     *     render.enable_texture(0, self.my_render_target, graphics.BUFFER_TYPE_COLOR0_BIT)
     *     -- draw a predicate with the render target available as texture 0 in the predicate
     *     -- material shader.
     *     render.draw(self.my_pred)
     * end
     * ```
     *
     * ```lua
     * function update(self, dt)
     *     -- enable render target by resource id
     *     render.set_render_target('my_rt_resource')
     *     render.draw(self.my_pred)
     *     render.set_render_target(render.RENDER_TARGET_DEFAULT)
     *
     *     render.enable_texture(0, 'my_rt_resource', graphics.BUFFER_TYPE_COLOR0_BIT)
     *     -- draw a predicate with the render target available as texture 0 in the predicate
     *     -- material shader.
     *     render.draw(self.my_pred)
     * end
     * ```
     *
     * ```lua
     * function update(self, dt)
     *     -- bind a texture to the texture unit 0
     *     render.enable_texture(0, self.my_texture_handle)
     *     -- bind the same texture to a named sampler
     *     render.enable_texture("my_texture_sampler", self.my_texture_handle)
     * end
     * ```
     */
    int RenderScript_EnableTexture(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);

        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        dmhash_t sampler_hash   = 0;
        uint32_t unit           = 0;

        if (lua_isnumber(L, 1))
        {
            unit = lua_tointeger(L, 1);
        }
        else
        {
            sampler_hash = dmScript::CheckHashOrString(L, 1);
        }

        dmGraphics::HAssetHandle asset_handle;
        dmGraphics::AssetType asset_type;

        if (lua_isnumber(L, 2))
        {
            asset_handle = (dmGraphics::HAssetHandle) lua_tonumber(L, 2);
            asset_type   = dmGraphics::GetAssetType(asset_handle);
        }
        else if (dmScript::IsHash(L, 2) || lua_isstring(L, 2))
        {
            dmhash_t rt_id                  = dmScript::CheckHashOrString(L, 2);
            RenderResource* render_resource = i->m_RenderResources.Get(rt_id);

            if (render_resource->m_Type != RENDER_RESOURCE_TYPE_RENDER_TARGET)
            {
                return DM_LUA_ERROR("Render resource is not a render target");
            }

            asset_handle = render_resource->GetHandle();
            asset_type   = dmGraphics::ASSET_TYPE_RENDER_TARGET;
        }
        else
        {
            return DM_LUA_ERROR("%s.enable_texture(unit, handle, buffer_type) for unit %d called with illegal parameters.", RENDER_SCRIPT_LIB_NAME, unit);
        }

        if (!dmGraphics::IsAssetHandleValid(i->m_RenderContext->m_GraphicsContext, asset_handle))
        {
            char buf[128];
            return DM_LUA_ERROR("Texture handle '%s' is not valid.", AssetHandleToString(asset_handle, buf, sizeof(buf)));
        }

        dmGraphics::HTexture texture = 0;

        if (asset_type == dmGraphics::ASSET_TYPE_RENDER_TARGET)
        {
            dmGraphics::BufferType buffer_type = dmGraphics::BUFFER_TYPE_COLOR0_BIT;
            if (lua_isnumber(L, 3))
            {
                buffer_type = CheckBufferType(L, 3);
            }

            texture = dmGraphics::GetRenderTargetTexture(i->m_RenderContext->m_GraphicsContext, asset_handle, buffer_type);

            if (texture == 0)
            {
                char buf[128];
                return DM_LUA_ERROR("Render target '%s' does not have a texture for the specified buffer type (type=%s).",
                    AssetHandleToString(asset_handle, buf, sizeof(buf)), dmGraphics::GetBufferTypeLiteral(buffer_type));
            }
        }
        else if (asset_type == dmGraphics::ASSET_TYPE_TEXTURE)
        {
            texture = (dmGraphics::HTexture) asset_handle;
        }

        // Texture can potentially still be zero if it's an attachment texture
        if(texture != 0)
        {
            if (InsertCommand(i, Command(COMMAND_TYPE_ENABLE_TEXTURE, sampler_hash, unit, texture)))
            {
                return 0;
            }
            else
            {
                return DM_LUA_ERROR("Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
            }
        }

        char buf[128];
        return DM_LUA_ERROR("Texture handle '%s' is not valid.", AssetHandleToString(asset_handle, buf, sizeof(buf)));
    }

    /*# disables a texture on the render state
     *
     * Disables a texture that has previourly been enabled.
     *
     * @name render.disable_texture
     * @param binding [type:texture|string|hash] texture binding, either by texture unit, string or hash that should be disabled
     * @examples
     *
     * ```lua
     * function update(self, dt)
     *     render.enable_texture(0, self.my_render_target, graphics.BUFFER_TYPE_COLOR0_BIT)
     *     -- draw a predicate with the render target available as texture 0 in the predicate
     *     -- material shader.
     *     render.draw(self.my_pred)
     *     -- done, disable the texture
     *     render.disable_texture(0)
     * end
     * ```
     */
    int RenderScript_DisableTexture(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        dmhash_t sampler_hash   = 0;
        uint32_t unit           = 0;

        if (lua_isnumber(L, 1))
        {
            unit = lua_tointeger(L, 1);
        }
        else
        {
            sampler_hash = dmScript::CheckHashOrString(L, 1);
        }

        if (InsertCommand(i, Command(COMMAND_TYPE_DISABLE_TEXTURE, sampler_hash, unit)))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# retrieve the buffer width from a render target
     *
     * Returns the specified buffer width from a render target.
     *
     * @name render.get_render_target_width
     * @param render_target [type:render_target|string|hash] render target from which to retrieve the buffer width
     * @param buffer_type [type:graphics.BUFFER_TYPE] which type of buffer to retrieve the width from
     *
     * - `graphics.BUFFER_TYPE_COLOR0_BIT`
     * - `graphics.BUFFER_TYPE_COLOR[x]_BIT` (x: [0..3], if supported!)
     * - `graphics.BUFFER_TYPE_DEPTH_BIT`
     * - `graphics.BUFFER_TYPE_STENCIL_BIT`
     *
     * @return width [type:integer] the width of the render target buffer texture
     * @examples
     *
     * ```lua
     * -- get the width of the render target color buffer
     * local w = render.get_render_target_width(self.target_right, graphics.BUFFER_TYPE_COLOR0_BIT)
     * -- get the width of a render target resource
     * local w = render.get_render_target_width('my_rt_resource', graphics.BUFFER_TYPE_COLOR0_BIT)
     * ```
     */
    int RenderScript_GetRenderTargetWidth(lua_State* L)
    {
        int top = lua_gettop(L);
        (void) top;

        RenderScriptInstance* i = RenderScriptInstance_Check(L);

        dmGraphics::HRenderTarget render_target = CheckRenderTarget(L, 1, i);
        dmGraphics::BufferType buffer_type = CheckBufferType(L, 2);

        uint32_t width, height;
        dmGraphics::GetRenderTargetSize(i->m_RenderContext->m_GraphicsContext, render_target, buffer_type, width, height);
        lua_pushnumber(L, width);
        assert(top + 1 == lua_gettop(L));
        return 1;
    }

    /*# retrieve a buffer height from a render target
     *
     * Returns the specified buffer height from a render target.
     *
     * @name render.get_render_target_height
     * @param render_target [type:render_target|string|hash] render target from which to retrieve the buffer height
     * @param buffer_type [type:graphics.BUFFER_TYPE] which type of buffer to retrieve the height from
     *
     * - `graphics.BUFFER_TYPE_COLOR0_BIT`
     * - `graphics.BUFFER_TYPE_DEPTH_BIT`
     * - `graphics.BUFFER_TYPE_STENCIL_BIT`
     *
     * @return height [type:integer] the height of the render target buffer texture
     * @examples
     *
     * ```lua
     * -- get the height of the render target color buffer
     * local h = render.get_render_target_height(self.target_right, graphics.BUFFER_TYPE_COLOR0_BIT)
     * -- get the height of a render target resource
     * local w = render.get_render_target_height('my_rt_resource', graphics.BUFFER_TYPE_COLOR0_BIT)
     * ```
     */
    int RenderScript_GetRenderTargetHeight(lua_State* L)
    {
        int top = lua_gettop(L);
        (void) top;

        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        dmGraphics::HRenderTarget render_target = CheckRenderTarget(L, 1, i);
        dmGraphics::BufferType buffer_type = CheckBufferType(L, 2);
        uint32_t width, height;
        dmGraphics::GetRenderTargetSize(i->m_RenderContext->m_GraphicsContext, render_target, buffer_type, width, height);
        lua_pushnumber(L, height);
        assert(top + 1 == lua_gettop(L));
        return 1;
    }

    /*# clears the active render target
     * Clear the specified buffers in the current render target. The color supplied for
     * `graphics.BUFFER_TYPE_COLOR0_BIT` applies to all color attachments.
     *
     * @name render.clear
     * @param buffers [type:table<graphics.BUFFER_TYPE, number|vector4>] table with keys specifying which buffers to clear and values set to clear values. Available keys are:
     *
     * - `graphics.BUFFER_TYPE_COLOR0_BIT`
     * - `graphics.BUFFER_TYPE_DEPTH_BIT`
     * - `graphics.BUFFER_TYPE_STENCIL_BIT`
     *
     * @examples
     *
     * Clear the color buffer and the depth buffer.
     *
     * ```lua
     * render.clear({[graphics.BUFFER_TYPE_COLOR0_BIT] = vmath.vector4(0, 0, 0, 0), [graphics.BUFFER_TYPE_DEPTH_BIT] = 1})
     * ```
     */
    int RenderScript_Clear(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        luaL_checktype(L, 1, LUA_TTABLE);

        int top = lua_gettop(L);
        (void)top;

        uint32_t flags = 0;

        dmVMath::Vector4 color(0.0f, 0.0f, 0.0f, 0.0f);
        float depth = 0.0f;
        uint32_t stencil = 0;

        lua_pushnil(L);
        while (lua_next(L, 1))
        {
            uint32_t buffer_type = luaL_checkinteger(L, -2);
            flags |= buffer_type;

            if (buffer_type == dmGraphics::BUFFER_TYPE_COLOR0_BIT)
            {
                // Lua supplies one clear color for all attachments. Native clears use one bit per attachment.
                flags |= dmGraphics::BUFFER_TYPE_COLOR1_BIT | dmGraphics::BUFFER_TYPE_COLOR2_BIT | dmGraphics::BUFFER_TYPE_COLOR3_BIT;
                color = *dmScript::CheckVector4(L, -1);
            }
            else if (buffer_type == dmGraphics::BUFFER_TYPE_DEPTH_BIT)
            {
                depth = (float) luaL_checkinteger(L, -1);
            }
            else if (buffer_type == dmGraphics::BUFFER_TYPE_STENCIL_BIT)
            {
                stencil = (uint32_t) luaL_checkinteger(L, -1);
            }
            else
            {
                lua_pop(L, 2);
                assert(top == lua_gettop(L));
                return luaL_error(L, "Unknown buffer type supplied to %s.clear.", RENDER_SCRIPT_LIB_NAME);
            }
            lua_pop(L, 1);
        }
        assert(top == lua_gettop(L));

        uint32_t clear_color = 0;
        clear_color |= ((uint8_t)(color.getX() * 255.0f)) << 0;
        clear_color |= ((uint8_t)(color.getY() * 255.0f)) << 8;
        clear_color |= ((uint8_t)(color.getZ() * 255.0f)) << 16;
        clear_color |= ((uint8_t)(color.getW() * 255.0f)) << 24;

        union float_to_uint32_t {float f; uint32_t i;};
        float_to_uint32_t ftoi;
        ftoi.f = depth;
        if (InsertCommand(i, Command(COMMAND_TYPE_CLEAR, flags, clear_color, ftoi.i, stencil)))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# draws all objects matching a predicate
     * Draws all objects that match a specified predicate. An optional constant buffer can be
     * provided to override the default constants. If no constants buffer is provided, a default
     * system constants buffer is used containing constants as defined in materials and set through
     * [ref:go.set] (or [ref:particlefx.set_constant]) on visual components.
     *
     * @name render.draw
     * @param predicate [type:render_predicate] predicate to draw for
     * @param [options] [type:render.draw_options] optional draw options
     *
     * @examples
     *
     * ```lua
     * function init(self)
     *     -- define a predicate matching anything with material tag "my_tag"
     *     self.my_pred = render.predicate({hash("my_tag")})
     * end
     *
     * function update(self, dt)
     *     -- draw everything in the my_pred predicate
     *     render.draw(self.my_pred)
     * end
     * ```
     *
     * Draw predicate with constants:
     *
     * ```lua
     * local constants = render.constant_buffer()
     * constants.tint = vmath.vector4(1, 1, 1, 1)
     * render.draw(self.my_pred, {constants = constants})
     * ```
     *
     * Draw with predicate and frustum culling (without near+far planes):
     *
     * ```lua
     * local frustum = self.proj * self.view
     * render.draw(self.my_pred, {frustum = frustum})
     * ```
     *
     * Draw with predicate and frustum culling (with near+far planes):
     *
     * ```lua
     * local frustum = self.proj * self.view
     * render.draw(self.my_pred, {frustum = frustum, frustum_planes = render.FRUSTUM_PLANES_ALL})
     * ```
     */
    int RenderScript_Draw(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        HPredicate predicate = 0x0;
        if (lua_isuserdata(L, 1))
        {
            HPredicate* tmp = RenderScriptPredicate_Check(L, 1);
            predicate = *tmp;
        }
        else
        {
            return luaL_error(L, "No render predicate specified.");
        }

        dmVMath::Matrix4* frustum_matrix = 0;
        dmRender::FrustumPlanes frustum_num_planes = dmRender::FRUSTUM_PLANES_SIDES;
        HNamedConstantBuffer constant_buffer = 0;
        dmRender::SortOrder sort_order = dmRender::SORT_UNSPECIFIED;

        bool has_options_table = lua_istable(L, 2);
        if (lua_gettop(L) >=2 && !has_options_table)
        {
            return luaL_error(L, "Invalid argument #2 type. Should be table or nil");
        }
        if (has_options_table)
        {
            luaL_checktype(L, 2, LUA_TTABLE);
            lua_pushvalue(L, 2);
            int options_index = lua_gettop(L);

            lua_getfield(L, options_index, "frustum");
            frustum_matrix = lua_isnil(L, -1) ? 0 : dmScript::CheckMatrix4(L, -1);
            lua_pop(L, 1);

            lua_getfield(L, options_index, "frustum_planes");
            frustum_num_planes = lua_isnil(L, -1) ? frustum_num_planes : (dmRender::FrustumPlanes)luaL_checkinteger(L, -1);
            lua_pop(L, 1);

            lua_getfield(L, options_index, "constants");
            if (!lua_isnil(L, -1))
            {
                constant_buffer = *RenderScriptConstantBuffer_Check(L, -1);
            }

            lua_getfield(L, options_index, "sort_order");
            if (!lua_isnil(L, -1))
            {
                sort_order = (dmRender::SortOrder) luaL_checkinteger(L, -1);
            }
            lua_pop(L, 1);
        }

        // InsertCommand copies borrowed operands directly into the frame.
        FrustumOptions frustum;
        FrustumOptions* frustum_options = 0;
        if (frustum_matrix)
        {
            frustum_options = &frustum;
            frustum_options->m_Matrix = *frustum_matrix;
            frustum_options->m_NumPlanes = frustum_num_planes;
        }

        if (InsertDrawCommand(i, predicate, constant_buffer, frustum_options, sort_order))
        {
            if (has_options_table)
            {
                lua_pop(L, 2);
            }
            return 0;
        }

        if (has_options_table)
        {
            lua_pop(L, 2);
        }
        return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
    }

    /*# draws all 3d debug graphics
     * Draws all 3d debug graphics such as lines drawn with "draw_line" messages and physics visualization.
     * @name render.draw_debug3d
     * @param [options] [type:render.debug_draw_options] optional debug-draw options
     *
     * @examples
     *
     * ```lua
     * function update(self, dt)
     *     -- draw debug visualization
     *     render.draw_debug3d()
     * end
     * ```
     */
    int RenderScript_DrawDebug3d(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        dmVMath::Matrix4* frustum_matrix = 0;
        dmRender::FrustumPlanes frustum_num_planes = dmRender::FRUSTUM_PLANES_SIDES;

        if (lua_istable(L, 1))
        {
            luaL_checktype(L, 1, LUA_TTABLE);
            lua_pushvalue(L, 1);

            lua_getfield(L, -1, "frustum");
            frustum_matrix = lua_isnil(L, -1) ? 0 : dmScript::CheckMatrix4(L, -1);
            lua_pop(L, 1);

            lua_getfield(L, -1, "frustum_planes");
            frustum_num_planes = lua_isnil(L, -1) ? frustum_num_planes : (dmRender::FrustumPlanes)luaL_checkinteger(L, -1);
            lua_pop(L, 1);

            lua_pop(L, 1);
        }

        // InsertCommand copies borrowed operands directly into the frame.
        FrustumOptions frustum;
        FrustumOptions* frustum_options = 0;
        if (frustum_matrix)
        {
            frustum_options = &frustum;
            frustum_options->m_Matrix = *frustum_matrix;
            frustum_options->m_NumPlanes = frustum_num_planes;
        }

        if (InsertCommand(i, Command(COMMAND_TYPE_DRAW_DEBUG3D, (uint64_t)frustum_options)))
        {
            return 0;
        }
        return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
    }

    /*# sets the view matrix
     *
     * Sets the view matrix to use when rendering.
     *
     * @name render.set_view
     * @param matrix [type:matrix4] view matrix to set
     * @examples
     *
     * How to set the view and projection matrices according to
     * the values supplied by a camera.
     *
     * ```lua
     * function init(self)
     *   self.view = vmath.matrix4()
     *   self.projection = vmath.matrix4()
     * end
     *
     * function update(self, dt)
     *   -- set the view to the stored view value
     *   render.set_view(self.view)
     *   -- now we can draw with this view
     * end
     *
     * function on_message(self, message_id, message)
     *   if message_id == hash("set_view_projection") then
     *      -- camera view and projection arrives here.
     *      self.view = message.view
     *      self.projection = message.projection
     *   end
     * end
     * ```
     */
    int RenderScript_SetView(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        const dmVMath::Matrix4* matrix = dmScript::CheckMatrix4(L, 1);
        if (InsertCommand(i, Command(COMMAND_TYPE_SET_VIEW, (uint64_t)matrix)))
        {
            return 0;
        }
        return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
    }

    /*# sets the projection matrix
     * Sets the projection matrix to use when rendering.
     *
     * @name render.set_projection
     * @param matrix [type:matrix4] projection matrix
     * @examples
     *
     * How to set the projection to orthographic with world origo at lower left,
     * width and height as set in project settings and depth (z) between -1 and 1:
     *
     * ```lua
     * render.set_projection(vmath.matrix4_orthographic(0, render.get_width(), 0, render.get_height(), -1, 1))
     * ```
     */
    int RenderScript_SetProjection(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        const dmVMath::Matrix4* matrix = dmScript::CheckMatrix4(L, 1);
        if (InsertCommand(i, Command(COMMAND_TYPE_SET_PROJECTION, (uint64_t)matrix)))
        {
            return 0;
        }
        return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
    }


    /*# sets the blending function
    *
    * Specifies the arithmetic used when computing pixel values that are written to the frame
    * buffer. In RGBA mode, pixels can be drawn using a function that blends the source RGBA
    * pixel values with the destination pixel values already in the frame buffer.
    * Blending is initially disabled.
    *
    * `source_factor` specifies which method is used to scale the source color components.
    * `destination_factor` specifies which method is used to scale the destination color
    * components.
    *
    * Source color components are referred to as (R<sub>s</sub>,G<sub>s</sub>,B<sub>s</sub>,A<sub>s</sub>).
    * Destination color components are referred to as (R<sub>d</sub>,G<sub>d</sub>,B<sub>d</sub>,A<sub>d</sub>).
    * The color specified by setting the blendcolor is referred to as (R<sub>c</sub>,G<sub>c</sub>,B<sub>c</sub>,A<sub>c</sub>).
    *
    * The source scale factor is referred to as (s<sub>R</sub>,s<sub>G</sub>,s<sub>B</sub>,s<sub>A</sub>).
    * The destination scale factor is referred to as (d<sub>R</sub>,d<sub>G</sub>,d<sub>B</sub>,d<sub>A</sub>).
    *
    * The color values have integer values between 0 and (k<sub>R</sub>,k<sub>G</sub>,k<sub>B</sub>,k<sub>A</sub>), where k<sub>c</sub> = 2<sup>m<sub>c</sub></sup> - 1 and m<sub>c</sub> is the number of bitplanes for that color. I.e for 8 bit color depth, color values are between `0` and `255`.




     /*# sets the blending function
     *
     * Specifies the arithmetic used when computing pixel values that are written to the frame
     * buffer. In RGBA mode, pixels can be drawn using a function that blends the source RGBA
     * pixel values with the destination pixel values already in the frame buffer.
     * Blending is initially disabled.
     *
     * `source_factor` specifies which method is used to scale the source color components.
     * `destination_factor` specifies which method is used to scale the destination color
     * components.
     *
     * Source color components are referred to as (R<sub>s</sub>,G<sub>s</sub>,B<sub>s</sub>,A<sub>s</sub>).
     * Destination color components are referred to as (R<sub>d</sub>,G<sub>d</sub>,B<sub>d</sub>,A<sub>d</sub>).
     * The color specified by setting the blendcolor is referred to as (R<sub>c</sub>,G<sub>c</sub>,B<sub>c</sub>,A<sub>c</sub>).
     *
     * The source scale factor is referred to as (s<sub>R</sub>,s<sub>G</sub>,s<sub>B</sub>,s<sub>A</sub>).
     * The destination scale factor is referred to as (d<sub>R</sub>,d<sub>G</sub>,d<sub>B</sub>,d<sub>A</sub>).
     *
     * The color values have integer values between 0 and (k<sub>R</sub>,k<sub>G</sub>,k<sub>B</sub>,k<sub>A</sub>), where k<sub>c</sub> = 2<sup>m<sub>c</sub></sup> - 1 and m<sub>c</sub> is the number of bitplanes for that color. I.e for 8 bit color depth, color values are between `0` and `255`.

     * The blended RGBA values of a pixel comes from the following equations:
     *
     * - R<sub>d</sub> = min(k<sub>R</sub>, R<sub>s</sub> * s<sub>R</sub> + R<sub>d</sub> * d<sub>R</sub>)
     * - G<sub>d</sub> = min(k<sub>G</sub>, G<sub>s</sub> * s<sub>G</sub> + G<sub>d</sub> * d<sub>G</sub>)
     * - B<sub>d</sub> = min(k<sub>B</sub>, B<sub>s</sub> * s<sub>B</sub> + B<sub>d</sub> * d<sub>B</sub>)
     * - A<sub>d</sub> = min(k<sub>A</sub>, A<sub>s</sub> * s<sub>A</sub> + A<sub>d</sub> * d<sub>A</sub>)
     *
     * Blend function `(graphics.BLEND_FACTOR_SRC_ALPHA, graphics.BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)` is useful for
     * drawing with transparency when the drawn objects are sorted from farthest to nearest.
     * It is also useful for drawing antialiased points and lines in arbitrary order.
     *
     * @name render.set_blend_func
     * @param source_factor [type:graphics.BLEND_FACTOR] source factor
     * @param destination_factor [type:graphics.BLEND_FACTOR] destination factor
     * @examples
     *
     * Set the blend func to the most common one:
     *
     * ```lua
     * render.set_blend_func(graphics.BLEND_FACTOR_SRC_ALPHA, graphics.BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)
     * ```
     */
    int RenderScript_SetBlendFunc(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        uint32_t factors[2];
        for (uint32_t i = 0; i < 2; ++i)
        {
            factors[i] = luaL_checknumber(L, 1+i);
        }
        for (uint32_t i = 0; i < 2; ++i)
        {
            if (factors[i] != dmGraphics::BLEND_FACTOR_ZERO &&
                factors[i] != dmGraphics::BLEND_FACTOR_ONE &&
                factors[i] != dmGraphics::BLEND_FACTOR_SRC_COLOR &&
                factors[i] != dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_COLOR &&
                factors[i] != dmGraphics::BLEND_FACTOR_DST_COLOR &&
                factors[i] != dmGraphics::BLEND_FACTOR_ONE_MINUS_DST_COLOR &&
                factors[i] != dmGraphics::BLEND_FACTOR_SRC_ALPHA &&
                factors[i] != dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA &&
                factors[i] != dmGraphics::BLEND_FACTOR_DST_ALPHA &&
                factors[i] != dmGraphics::BLEND_FACTOR_ONE_MINUS_DST_ALPHA &&
                factors[i] != dmGraphics::BLEND_FACTOR_SRC_ALPHA_SATURATE &&
                factors[i] != dmGraphics::BLEND_FACTOR_CONSTANT_COLOR &&
                factors[i] != dmGraphics::BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR &&
                factors[i] != dmGraphics::BLEND_FACTOR_CONSTANT_ALPHA &&
                factors[i] != dmGraphics::BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA)
            {
                return luaL_error(L, "Invalid blend types: %s.set_blend_func(self, %d, %d)", RENDER_SCRIPT_LIB_NAME, factors[0], factors[1]);
            }
        }
        if (InsertCommand(i, Command(COMMAND_TYPE_SET_BLEND_FUNC, factors[0], factors[1])))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    static bool CheckBlendFactor(uint32_t factor)
    {
        return factor == dmGraphics::BLEND_FACTOR_ZERO ||
               factor == dmGraphics::BLEND_FACTOR_ONE ||
               factor == dmGraphics::BLEND_FACTOR_SRC_COLOR ||
               factor == dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_COLOR ||
               factor == dmGraphics::BLEND_FACTOR_DST_COLOR ||
               factor == dmGraphics::BLEND_FACTOR_ONE_MINUS_DST_COLOR ||
               factor == dmGraphics::BLEND_FACTOR_SRC_ALPHA ||
               factor == dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA ||
               factor == dmGraphics::BLEND_FACTOR_DST_ALPHA ||
               factor == dmGraphics::BLEND_FACTOR_ONE_MINUS_DST_ALPHA ||
               factor == dmGraphics::BLEND_FACTOR_SRC_ALPHA_SATURATE ||
               factor == dmGraphics::BLEND_FACTOR_CONSTANT_COLOR ||
               factor == dmGraphics::BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR ||
               factor == dmGraphics::BLEND_FACTOR_CONSTANT_ALPHA ||
               factor == dmGraphics::BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    }

    static bool CheckBlendEquation(uint32_t equation)
    {
        return equation == dmGraphics::BLEND_EQUATION_ADD ||
               equation == dmGraphics::BLEND_EQUATION_SUBTRACT ||
               equation == dmGraphics::BLEND_EQUATION_REVERSE_SUBTRACT ||
               equation == dmGraphics::BLEND_EQUATION_MIN ||
               equation == dmGraphics::BLEND_EQUATION_MAX;
    }

    /*# sets the blend function with separate factors for color and alpha
     *
     * Sets the blend function with separate blend factors for the color and alpha channels.
     *
     * @name render.set_blend_func_separate
     * @param source_factor_color [type:number] source color blend factor
     * @param destination_factor_color [type:number] destination color blend factor
     * @param source_factor_alpha [type:number] source alpha blend factor
     * @param destination_factor_alpha [type:number] destination alpha blend factor
     * @examples
     *
     * Set standard alpha blending with separate alpha:
     *
     * ```lua
     * render.set_blend_func_separate(graphics.BLEND_FACTOR_SRC_ALPHA,
     *                                graphics.BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
     *                                graphics.BLEND_FACTOR_ONE,
     *                                graphics.BLEND_FACTOR_ONE_MINUS_SRC_ALPHA)
     * ```
     */
    int RenderScript_SetBlendFuncSeparate(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        uint32_t factors[4];
        for (uint32_t f = 0; f < 4; ++f)
        {
            factors[f] = luaL_checknumber(L, 1 + f);
        }
        for (uint32_t f = 0; f < 4; ++f)
        {
            if (!CheckBlendFactor(factors[f]))
            {
                return luaL_error(L, "Invalid blend factor in %s.set_blend_func_separate", RENDER_SCRIPT_LIB_NAME);
            }
        }
        if (InsertCommand(i, Command(COMMAND_TYPE_SET_BLEND_FUNC_SEPARATE, factors[0], factors[1], factors[2], factors[3])))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# sets the blend equation with separate equations for color and alpha
     *
     * Sets the blend equation with separate equations for the color and alpha channels.
     *
     * @name render.set_blend_equation_separate
     * @param equation_color [type:graphics.BLEND_EQUATION] color blend equation
     * @param equation_alpha [type:graphics.BLEND_EQUATION] alpha blend equation
     * @examples
     *
     * Set add for color and reverse subtract for alpha:
     *
     * ```lua
     * render.set_blend_equation_separate(graphics.BLEND_EQUATION_ADD,
     *                                    graphics.BLEND_EQUATION_REVERSE_SUBTRACT)
     * ```
     */
    int RenderScript_SetBlendEquationSeparate(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        uint32_t equations[2];
        for (uint32_t e = 0; e < 2; ++e)
        {
            equations[e] = luaL_checknumber(L, 1 + e);
        }
        for (uint32_t e = 0; e < 2; ++e)
        {
            if (!CheckBlendEquation(equations[e]))
            {
                return luaL_error(L, "Invalid blend equation in %s.set_blend_equation_separate", RENDER_SCRIPT_LIB_NAME);
            }
        }
        for (uint32_t e = 0; e < 2; ++e)
        {
            if ((equations[e] == dmGraphics::BLEND_EQUATION_MIN || equations[e] == dmGraphics::BLEND_EQUATION_MAX) &&
                !dmGraphics::IsContextFeatureSupported(i->m_RenderContext->m_GraphicsContext, dmGraphics::CONTEXT_FEATURE_BLEND_EQUATION_MIN_MAX))
            {
                return luaL_error(L, "Blend equation MIN/MAX is not supported on this device in %s.set_blend_equation_separate", RENDER_SCRIPT_LIB_NAME);
            }
        }
        if (InsertCommand(i, Command(COMMAND_TYPE_SET_BLEND_EQUATION_SEPARATE, equations[0], equations[1])))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# sets the color mask
     *
     * Specifies whether the individual color components in the frame buffer is enabled for writing (`true`) or disabled (`false`). For example, if `blue` is `false`, nothing is written to the blue component of any pixel in any of the color buffers, regardless of the drawing operation attempted. Note that writing are either enabled or disabled for entire color components, not the individual bits of a component.
     *
     * The component masks are all initially `true`.
     *
     * @name render.set_color_mask
     * @param red [type:boolean] red mask
     * @param green [type:boolean] green mask
     * @param blue [type:boolean] blue mask
     * @param alpha [type:boolean] alpha mask
     * @examples
     *
     * ```lua
     * -- alpha cannot be written to frame buffer
     * render.set_color_mask(true, true, true, false)
     * ```
     */
    int RenderScript_SetColorMask(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);

        if (lua_isboolean(L, 1) && lua_isboolean(L, 2) && lua_isboolean(L, 3) && lua_isboolean(L, 4))
        {
            bool red = lua_toboolean(L, 1) != 0;
            bool green = lua_toboolean(L, 2) != 0;
            bool blue = lua_toboolean(L, 3) != 0;
            bool alpha = lua_toboolean(L, 4) != 0;
            if (!InsertCommand(i, Command(COMMAND_TYPE_SET_COLOR_MASK, (uint64_t)red, (uint64_t)green, (uint64_t)blue, (uint64_t)alpha)))
            {
                return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
            }
        }
        else
        {
            return luaL_error(L, "Expected booleans but got %s, %s, %s, %s.", lua_typename(L, lua_type(L, 2)), lua_typename(L, lua_type(L, 3)), lua_typename(L, lua_type(L, 4)), lua_typename(L, lua_type(L, 5)));
        }
        return 0;
    }

    /*# sets the depth mask
     *
     * Specifies whether the depth buffer is enabled for writing. The supplied mask governs
     * if depth buffer writing is enabled (`true`) or disabled (`false`).
     *
     * The mask is initially `true`.
     *
     * @name render.set_depth_mask
     * @param depth [type:boolean] depth mask
     * @examples
     *
     * How to turn off writing to the depth buffer:
     *
     * ```lua
     * render.set_depth_mask(false)
     * ```
     */
    int RenderScript_SetDepthMask(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);

        if (lua_isboolean(L, 1))
        {
            bool mask = lua_toboolean(L, 1) != 0;
            if (!InsertCommand(i, Command(COMMAND_TYPE_SET_DEPTH_MASK, (uint64_t)mask)))
            {
                return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
            }
        }
        else
        {
            return luaL_error(L, "Expected boolean but got %s.", lua_typename(L, lua_type(L, 2)));
        }
        return 0;
    }

    /*# sets the stencil mask
     *
     * The stencil mask controls the writing of individual bits in the stencil buffer.
     * The least significant `n` bits of the parameter `mask`, where `n` is the number of
     * bits in the stencil buffer, specify the mask.
     *
     * Where a `1` bit appears in the mask, the corresponding
     * bit in the stencil buffer can be written. Where a `0` bit appears in the mask,
     * the corresponding bit in the stencil buffer is never written.
     *
     * The mask is initially all `1`'s.
     *
     * @name render.set_stencil_mask
     * @param mask [type:number] stencil mask
     *
     * @examples
     *
     * ```lua
     * -- set the stencil mask to all 1:s
     * render.set_stencil_mask(0xff)
     * ```
     */
    int RenderScript_SetStencilMask(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);

        uint32_t mask = (uint32_t)luaL_checknumber(L, 1);
        if (InsertCommand(i, Command(COMMAND_TYPE_SET_STENCIL_MASK, mask)))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# sets the depth test function
    *
    * Specifies the function that should be used to compare each incoming pixel
    * depth value with the value present in the depth buffer.
    * The comparison is performed only if depth testing is enabled and specifies
    * the conditions under which a pixel will be drawn.
    *
    * The depth function is initially set to `graphics.COMPARE_FUNC_LESS`.
    *
    * @name render.set_depth_func
    * @param func [type:graphics.COMPARE_FUNC] depth test function, see the description for available values
    * @examples
    *
    * Enable depth test and set the depth test function to "not equal".
    *
    * ```lua
    * render.enable_state(graphics.STATE_DEPTH_TEST)
    * render.set_depth_func(graphics.COMPARE_FUNC_NOTEQUAL)
    * ```
    */
    int RenderScript_SetDepthFunc(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        uint32_t func = luaL_checknumber(L, 1);
        if (func != dmGraphics::COMPARE_FUNC_NEVER &&
            func != dmGraphics::COMPARE_FUNC_LESS &&
            func != dmGraphics::COMPARE_FUNC_LEQUAL &&
            func != dmGraphics::COMPARE_FUNC_GREATER &&
            func != dmGraphics::COMPARE_FUNC_GEQUAL &&
            func != dmGraphics::COMPARE_FUNC_EQUAL &&
            func != dmGraphics::COMPARE_FUNC_NOTEQUAL &&
            func != dmGraphics::COMPARE_FUNC_ALWAYS)
        {
            return luaL_error(L, "Invalid depth func: %s.set_depth_func(self, %d)", RENDER_SCRIPT_LIB_NAME, func);
        }

        if (InsertCommand(i, Command(COMMAND_TYPE_SET_DEPTH_FUNC, func)))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }


    /*# sets the stencil test function
    *
    * Stenciling is similar to depth-buffering as it enables and disables drawing on a
    * per-pixel basis. First, GL drawing primitives are drawn into the stencil planes.
    * Second, geometry and images are rendered but using the stencil planes to mask out
    * where to draw.
    *
    * The stencil test discards a pixel based on the outcome of a comparison between the
    * reference value `ref` and the corresponding value in the stencil buffer.
    *
    * `func` specifies the comparison function.
    * The initial value is `graphics.COMPARE_FUNC_ALWAYS`.
    *
    * `ref` specifies the reference value for the stencil test. The value is clamped to
    * the range [0, 2<sup>n</sup>-1], where n is the number of bitplanes in the stencil buffer.
    * The initial value is `0`.
    *
    * `mask` is ANDed with both the reference value and the stored stencil value when the test
    * is done. The initial value is all `1`'s.
    *
    * @name render.set_stencil_func
    * @param func [type:graphics.COMPARE_FUNC] stencil test function, see the description for available values
    * @param ref [type:number] reference value for the stencil test
    * @param mask [type:number] mask that is ANDed with both the reference value and the stored stencil value when the test is done
    * @examples
    *
    * ```lua
    * -- let only 0's pass the stencil test
    * render.set_stencil_func(graphics.COMPARE_FUNC_EQUAL, 0, 1)
    * ```
    *
    */
    int RenderScript_SetStencilFunc(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        uint32_t func = luaL_checknumber(L, 1);
        if (func != dmGraphics::COMPARE_FUNC_NEVER &&
            func != dmGraphics::COMPARE_FUNC_LESS &&
            func != dmGraphics::COMPARE_FUNC_LEQUAL &&
            func != dmGraphics::COMPARE_FUNC_GREATER &&
            func != dmGraphics::COMPARE_FUNC_GEQUAL &&
            func != dmGraphics::COMPARE_FUNC_EQUAL &&
            func != dmGraphics::COMPARE_FUNC_NOTEQUAL &&
            func != dmGraphics::COMPARE_FUNC_ALWAYS)
        {
            return luaL_error(L, "Invalid stencil func: %s.set_stencil_func(self, %d)", RENDER_SCRIPT_LIB_NAME, func);
        }
        uint32_t ref = luaL_checknumber(L, 2);
        uint32_t mask = luaL_checknumber(L, 3);

        if (InsertCommand(i, Command(COMMAND_TYPE_SET_STENCIL_FUNC, func, ref, mask)))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# sets the stencil operator
    *
    * The stencil test discards a pixel based on the outcome of a comparison between the
    * reference value `ref` and the corresponding value in the stencil buffer.
    * To control the test, call [ref:render.set_stencil_func].
    *
    * This function takes three arguments that control what happens to the stored stencil
    * value while stenciling is enabled. If the stencil test fails, no change is made to the
    * pixel's color or depth buffers, and `sfail` specifies what happens to the stencil buffer
    * contents.
    *
    * `dppass` and `dpfail` specify the stencil buffer actions depending on whether subsequent
    * depth buffer tests succeed (dppass) or fail (dpfail).
    *
    * The initial value for all operators is `graphics.STENCIL_OP_KEEP`.
    *
    * @name render.set_stencil_op
    * @param sfail [type:graphics.STENCIL_OP] action to take when the stencil test fails
    * @param dpfail [type:graphics.STENCIL_OP] the stencil action when the stencil test passes
    * @param dppass  [type:graphics.STENCIL_OP] the stencil action when both the stencil test and the depth test pass, or when the stencil test passes and either there is no depth buffer or depth testing is not enabled
    * @examples
    *
    * Set the stencil function to never pass and operator to always draw 1's
    * on test fail.
    *
    * ```lua
    * render.set_stencil_func(graphics.COMPARE_FUNC_NEVER, 1, 0xFF)
    * -- always draw 1's on test fail
    * render.set_stencil_op(graphics.STENCIL_OP_REPLACE, graphics.STENCIL_OP_KEEP, graphics.STENCIL_OP_KEEP)
    * ```
    */
    int RenderScript_SetStencilOp(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        uint32_t ops[3];
        for (uint32_t i = 0; i < 3; ++i)
        {
            ops[i] = luaL_checknumber(L, 1+i);
        }
        for (uint32_t i = 0; i < 3; ++i)
        {
            if (ops[i] != dmGraphics::STENCIL_OP_KEEP &&
                ops[i] != dmGraphics::STENCIL_OP_ZERO &&
                ops[i] != dmGraphics::STENCIL_OP_REPLACE &&
                ops[i] != dmGraphics::STENCIL_OP_INCR &&
                ops[i] != dmGraphics::STENCIL_OP_INCR_WRAP &&
                ops[i] != dmGraphics::STENCIL_OP_DECR &&
                ops[i] != dmGraphics::STENCIL_OP_DECR_WRAP &&
                ops[i] != dmGraphics::STENCIL_OP_INVERT)
            {
                return luaL_error(L, "Invalid stencil ops: %s.set_stencil_op(self, %d, %d, %d)", RENDER_SCRIPT_LIB_NAME, ops[0], ops[1], ops[2]);
            }
        }

        if (InsertCommand(i, Command(COMMAND_TYPE_SET_STENCIL_OP, ops[0], ops[1], ops[2])))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# sets the cull face
     *
     * Specifies whether front- or back-facing polygons can be culled
     * when polygon culling is enabled. Polygon culling is initially disabled.
     *
     * If mode is `graphics.FACE_TYPE_FRONT_AND_BACK`, no polygons are drawn, but other
     * primitives such as points and lines are drawn. The initial value for
     * `face_type` is `graphics.FACE_TYPE_BACK`.
     *
     * @name render.set_cull_face
     * @param face_type [type:graphics.FACE_TYPE] face type
     * @examples
     *
     * How to enable polygon culling and set front face culling:
     *
     * ```lua
     * render.enable_state(graphics.STATE_CULL_FACE)
     * render.set_cull_face(graphics.FACE_TYPE_FRONT)
     * ```
     */
    int RenderScript_SetCullFace(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        uint32_t face_type = luaL_checkinteger(L, 1);
        if (face_type != dmGraphics::FACE_TYPE_FRONT &&
            face_type != dmGraphics::FACE_TYPE_BACK &&
            face_type != dmGraphics::FACE_TYPE_FRONT_AND_BACK)
        {
            return luaL_error(L, "Invalid face types: %s.set_cull_face(self, %d)", RENDER_SCRIPT_LIB_NAME, face_type);
        }
        if (InsertCommand(i, Command(COMMAND_TYPE_SET_CULL_FACE, (uint64_t)face_type)))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# sets the polygon offset
     *
     * Sets the scale and units used to calculate depth values.
     * If `graphics.STATE_POLYGON_OFFSET_FILL` is enabled, each fragment's depth value
     * is offset from its interpolated value (depending on the depth value of the
     * appropriate vertices). Polygon offset can be used when drawing decals, rendering
     * hidden-line images etc.
     *
     * `factor` specifies a scale factor that is used to create a variable depth
     * offset for each polygon. The initial value is `0`.
     *
     * `units` is multiplied by an implementation-specific value to create a
     * constant depth offset. The initial value is `0`.
     *
     * The value of the offset is computed as `factor` &times; `DZ` + `r` &times; `units`
     *
     * `DZ` is a measurement of the depth slope of the polygon which is the change in z (depth)
     * values divided by the change in either x or y coordinates, as you traverse a polygon.
     * The depth values are in window coordinates, clamped to the range [0, 1].
     *
     * `r` is the smallest value that is guaranteed to produce a resolvable difference.
     * It's value is an implementation-specific constant.
     *
     * The offset is added before the depth test is performed and before the
     * value is written into the depth buffer.
     *
     * @name render.set_polygon_offset
     * @param factor [type:number] polygon offset factor
     * @param units [type:number] polygon offset units
     * @examples
     *
     * ```lua
     * render.enable_state(graphics.STATE_POLYGON_OFFSET_FILL)
     * render.set_polygon_offset(1.0, 1.0)
     * ```
     */
    int RenderScript_SetPolygonOffset(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        float factor = luaL_checknumber(L, 1);
        float units = luaL_checknumber(L, 2);
        if (InsertCommand(i, Command(COMMAND_TYPE_SET_POLYGON_OFFSET, (uint64_t)factor, (uint64_t)units)))
        {
            return 0;
        }
        else
        {
            return luaL_error(L, "Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# gets the window width, as specified for the project
     *
     * Returns the logical window width that is set in the "game.project" settings.
     * Note that the actual window pixel size can change, either by device constraints
     * or user input.
     *
     * @name render.get_width
     * @return width [type:integer] specified window width
     * @examples
     *
     * Get the width of the window.
     *
     * ```lua
     * local w = render.get_width()
     * ```
     */
    int RenderScript_GetWidth(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        (void)i;
        lua_pushnumber(L, dmGraphics::GetWidth(i->m_RenderContext->m_GraphicsContext));
        return 1;
    }

    /*# gets the window height, as specified for the project
     *
     * Returns the logical window height that is set in the "game.project" settings.
     * Note that the actual window pixel size can change, either by device constraints
     * or user input.
     *
     * @name render.get_height
     * @return height [type:integer] specified window height
     * @examples
     *
     * Get the height of the window
     *
     * ```lua
     * local h = render.get_height()
     * ```
     */
    int RenderScript_GetHeight(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        (void)i;
        lua_pushnumber(L, dmGraphics::GetHeight(i->m_RenderContext->m_GraphicsContext));
        return 1;
    }

    /*# gets the actual window width
     *
     * Returns the actual physical window width.
     * Note that this value might differ from the logical width that is set in the
     * "game.project" settings.
     *
     * @name render.get_window_width
     * @return width [type:integer] actual window width
     * @examples
     *
     * Get the actual width of the window
     *
     * ```lua
     * local w = render.get_window_width()
     * ```
     */
    int RenderScript_GetWindowWidth(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        (void)i;
        lua_pushnumber(L, dmGraphics::GetWindowWidth(i->m_RenderContext->m_GraphicsContext));
        return 1;
    }

    /*# gets the actual window height
     *
     * Returns the actual physical window height.
     * Note that this value might differ from the logical height that is set in the
     * "game.project" settings.
     *
     * @name render.get_window_height
     * @return height [type:integer] actual window height
     * @examples
     *
     * Get the actual height of the window
     *
     * ```lua
     * local h = render.get_window_height()
     * ```
     */
    static int RenderScript_GetWindowHeight(lua_State* L)
    {
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        (void)i;
        lua_pushnumber(L, dmGraphics::GetWindowHeight(i->m_RenderContext->m_GraphicsContext));
        return 1;
    }

    /*# creates a new render predicate
     *
     * This function returns a new render predicate for objects with materials matching
     * the provided material tags. The provided tags are combined into a bit mask
     * for the predicate. If multiple tags are provided, the predicate matches materials
     * with all tags ANDed together.
     *
     * The current limit to the number of tags that can be defined is `64`.
     *
     * @name render.predicate
     * @param tags [type:(string|hash)[]] table of tags that the predicate should match. The tags can be of either hash or string type
     * @return predicate [type:render_predicate] new predicate
     * @examples
     *
     * Create a new render predicate containing all visual objects that
     * have a material with material tags "opaque" AND "smoke".
     *
     * ```lua
     * local p = render.predicate({hash("opaque"), hash("smoke")})
     * ```
     */
    static int RenderScript_Predicate(lua_State* L)
    {
        int top = lua_gettop(L);
        (void) top;

        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        (void)i;
        luaL_checktype(L, 1, LUA_TTABLE);

        HPredicate* p_predicate = (HPredicate*) lua_newuserdata(L, sizeof(HPredicate*));
        *p_predicate = NewPredicate();

        luaL_getmetatable(L, RENDER_SCRIPT_PREDICATE);
        lua_setmetatable(L, -2);

        lua_pushnil(L);  /* first key */
        while (lua_next(L, 1) != 0)
        {
            dmhash_t tag = dmScript::CheckHashOrString(L, -1);
            if (RESULT_OK != AddPredicateTag(*p_predicate, tag))
            {
                dmLogWarning("Unable to add predicate tag. Max number of tags (%i) reached?", dmRender::Predicate::MAX_TAG_COUNT);
            }
            lua_pop(L, 1);
        }
        assert(top + 1 == lua_gettop(L));
        return 1;
    }

    /*# enables a material
     * If another material was already enabled, it will be automatically disabled
     * and the specified material is used instead.
     *
     * The name of the material must be specified in the ".render" resource set
     * in the "game.project" setting.
     *
     * @name render.enable_material
     * @param material_id [type:string|hash] material id to enable
     * @examples
     *
     * Enable material named "glow", then draw my_pred with it.
     *
     * ```lua
     * render.enable_material("glow")
     * render.draw(self.my_pred)
     * render.disable_material()
     * ```
     */
    static int RenderScript_EnableMaterial(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);

        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        if (!lua_isnil(L, 1))
        {
            dmhash_t material_id = dmScript::CheckHashOrString(L, 1);
            RenderResource* render_resource = i->m_RenderResources.Get(material_id);

            if (render_resource == 0x0)
            {
                return DM_LUA_ERROR("Could not find material '%s'", dmHashReverseSafe64(material_id));
            }
            else if (render_resource->m_Type != RENDER_RESOURCE_TYPE_MATERIAL)
            {
                return DM_LUA_ERROR("Render resource is not a material.");
            }

            HMaterial material = (HMaterial) render_resource->m_Resource;
            if (InsertCommand(i, Command(COMMAND_TYPE_ENABLE_MATERIAL, (uint64_t)material)))
            {
                return 0;
            }
            else
            {
                return DM_LUA_ERROR("Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
            }
        }
        else
        {
            return DM_LUA_ERROR("%s.enable_material was supplied nil as material.", RENDER_SCRIPT_LIB_NAME);
        }
    }

    /*# disables the currently enabled material
     * If a material is currently enabled, disable it.
     *
     * The name of the material must be specified in the ".render" resource set
     * in the "game.project" setting.
     *
     * @name render.disable_material
     * @examples
     *
     * Enable material named "glow", then draw my_pred with it.
     *
     * ```lua
     * render.enable_material("glow")
     * render.draw(self.my_pred)
     * render.disable_material()
     * ```
     */
    static int RenderScript_DisableMaterial(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);
        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        if (InsertCommand(i, Command(COMMAND_TYPE_DISABLE_MATERIAL)))
        {
            return 0;
        }
        else
        {
            return DM_LUA_ERROR("Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
        }
    }

    /*# sets the current render camera to be used for rendering
     * Sets the current render camera to be used for rendering. If a render camera
     * has been set by the render script, the renderer will be using its projection and view matrix
     * during rendering. If a projection and/or view matrix has been set by the render script, 
     * they will not be used until the current render camera has been reset by calling `render.set_camera()`.
     * 
     * If the 'use_frustum' flag in the options table has been set to true, the renderer will automatically use the
     * camera frustum for frustum culling regardless of what frustum is being passed into the render.draw() function.
     * Note that the frustum plane option in render.draw can still be used together with the camera.
     *
     * @name render.set_camera
     * @param camera [type:url|number|nil] camera id to use, or nil to reset
     * @param [options] [type:render.camera_options] optional camera options
     *
     * @examples
     *
     * Set the current camera to be used for rendering
     *
     * ```lua
     * render.set_camera("main:/my_go#camera")
     * render.draw(self.my_pred)
     * render.set_camera(nil)
     * ```
     *
     * Use the camera frustum for frustum culling together with a specific frustum plane option for the draw command
     *
     * ```lua
     * -- The camera frustum will take precedence over the frustum plane option in render.draw
     * render.set_camera("main:/my_go#camera", { use_frustum = true })
     * -- However, we can still customize the frustum planes regardless of the camera option!
     * render.draw(self.my_pred, { frustum_planes = render.FRUSTUM_PLANES_ALL })
     * render.set_camera()
     * ```
     */
    static int RenderScript_SetCamera(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);
        RenderScriptInstance* i = RenderScriptInstance_Check(L);

        HRenderCamera camera = 0;
        bool use_frustum = false;

        if (lua_gettop(L) > 0 && !lua_isnil(L, 1))
        {
            RenderCamera* c = CheckRenderCamera(L, 1, i->m_RenderContext);
            camera = c->m_Handle;

            // Parse options table
            if (lua_istable(L, 2))
            {
                luaL_checktype(L, 2, LUA_TTABLE);
                lua_pushvalue(L, 2);

                lua_getfield(L, -1, "use_frustum");
                use_frustum = lua_toboolean(L, -1);
                lua_pop(L, 1);

                lua_pop(L, 1);
            }
        }

        if (InsertCommand(i, Command(COMMAND_TYPE_SET_RENDER_CAMERA, (uint64_t) camera, use_frustum)))
        {
            return 0;
        }
        return DM_LUA_ERROR("Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
    }

#define CHECK_COMPUTE_SUPPORT(render_script_instance) \
    if (!dmGraphics::IsContextFeatureSupported(i->m_RenderContext->m_GraphicsContext, dmGraphics::CONTEXT_FEATURE_COMPUTE_SHADER)) \
        return DM_LUA_ERROR("Compute shaders are not supported on this device or platform.");

    /*# set the current compute program
     *
     * The name of the compute program must be specified in the ".render" resource set
     * in the "game.project" setting. If nil (or no arguments) are passed to this function,
     * the current compute program will instead be disabled.
     *
     * @name render.set_compute
     * @param compute [type:string|hash|nil] compute id to use, or nil to disable
     * @examples
     *
     * Enable compute program named "fractals", then dispatch it.
     *
     * ```lua
     * render.set_compute("fractals")
     * render.enable_texture(0, self.backing_texture)
     * render.dispatch_compute(128, 128, 1)
     * render.set_compute()
     * ```
     */
    static int RenderScript_SetCompute(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);

        RenderScriptInstance* i = RenderScriptInstance_Check(L);
        void* compute_program = 0x0;

        CHECK_COMPUTE_SUPPORT(i);

        if (lua_gettop(L) > 0 && !lua_isnil(L, 1))
        {
            dmhash_t program_id             = dmScript::CheckHashOrString(L, 1);
            RenderResource* render_resource = i->m_RenderResources.Get(program_id);

            if (render_resource == 0x0)
            {
                return DM_LUA_ERROR("Could not find compute program '%s'", dmHashReverseSafe64(program_id));
            }
            else if (render_resource->m_Type != RENDER_RESOURCE_TYPE_COMPUTE)
            {
                return DM_LUA_ERROR("Render resource is not a compute program.");
            }

            compute_program = (void*) render_resource->m_Resource;
        }

        if (InsertCommand(i, Command(COMMAND_TYPE_SET_COMPUTE, (uint64_t) compute_program)))
        {
            return 0;
        }
        return DM_LUA_ERROR("Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
    }

    /*# dispatches the currently enabled compute program
     * Dispatches the currently enabled compute program. The dispatch call takes three arguments x,y,z which constitutes
     * the 'global working group' of the compute dispatch. Together with the 'local working group' specified in the compute shader
     * as a layout qualifier, these two sets of parameters forms the number of invocations the compute shader will execute.
     * An optional constant buffer can be provided to override the default constants. If no constants buffer is provided, a default
     * system constants buffer is used containing constants as defined in the compute program.
     *
     * @name render.dispatch_compute
     * @param x [type:integer] global work group size X
     * @param y [type:integer] global work group size Y
     * @param z [type:integer] global work group size Z
     * @param [options] [type:render.dispatch_options] optional compute-dispatch options
     *
     * @examples
     *
     * ```lua
     * function init(self)
     *     local color_params = { format = graphics.TEXTURE_FORMAT_RGBA,
     *                            width = render.get_window_width(),
     *                            height = render.get_window_height()}
     *     self.scene_rt = render.render_target({[graphics.BUFFER_TYPE_COLOR0_BIT] = color_params})
     * end
     *
     * function update(self, dt)
     *     render.set_compute("bloom")
     *     render.enable_texture(0, self.backing_texture)
     *     render.enable_texture(1, self.scene_rt)
     *     render.dispatch_compute(128, 128, 1)
     *     render.set_compute()
     * end
     * ```
     *
     * Dispatch a compute program with a constant buffer:
     *
     * ```lua
     * local constants = render.constant_buffer()
     * constants.tint = vmath.vector4(1, 1, 1, 1)
     * render.dispatch_compute(32, 32, 32, {constants = constants})
     * ```
     */
    static int RenderScript_Dispatch(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);
        RenderScriptInstance* i = RenderScriptInstance_Check(L);

        CHECK_COMPUTE_SUPPORT(i);

        int p_x = luaL_checkinteger(L, 1);
        int p_y = luaL_checkinteger(L, 2);
        int p_z = luaL_checkinteger(L, 3);

        HNamedConstantBuffer constant_buffer = 0;
        bool has_options_table = lua_istable(L, 4);
        if (has_options_table)
        {
            luaL_checktype(L, 4, LUA_TTABLE);
            lua_pushvalue(L, 4);
            int options_index = lua_gettop(L);

            lua_getfield(L, options_index, "constants");
            if (!lua_isnil(L, -1))
            {
                constant_buffer = *RenderScriptConstantBuffer_Check(L, -1);
            }
        }

        if (InsertDispatchComputeCommand(i, p_x, p_y, p_z, constant_buffer))
        {
            if (has_options_table)
            {
                lua_pop(L, 2);
            }
            return 0;
        }
        if (has_options_table)
        {
            lua_pop(L, 2);
        }
        return DM_LUA_ERROR("Command buffer is full (%d). Increase the capacity with graphics.max_render_commands", i->m_CommandCapacity);
    }
#undef CHECK_COMPUTE_SUPPORT



   /*# set render's event listener
    * Set or remove the rendering-context event listener.
    *
    * @name render.set_listener
    * @param callback [type:fun(self:script_instance, event_type:render.CONTEXT_EVENT)|nil] A callback that receives all render related events.
    * Pass `nil` if want to remove listener.
    *
    * @examples
    *
    * Set listener and handle render context events.
    *
    * ```lua
    * --- custom.render_script
    * function init(self)
    *    render.set_listener(function(self, event_type)
    *        if event_type == render.CONTEXT_EVENT_CONTEXT_LOST then
    *            --- Some stuff when rendering context is lost
    *        elseif event_type == render.CONTEXT_EVENT_CONTEXT_RESTORED then
    *            --- Start reload resources, reload game, etc.
    *        end
    *    end)
    * end
    * ```
    */
    static int RenderScript_SetListener(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);

        RenderScriptInstance* script_instance = RenderScriptInstance_Check(L);
        dmScript::LuaCallbackInfo* cbk = script_instance->m_RenderContext->m_Recording.m_CallbackInfo;

        int type = lua_type(L, 1);
        if (type == LUA_TNONE || type == LUA_TNIL)
        {
            if (cbk != 0x0)
            {
                dmScript::DestroyCallback(cbk);
                script_instance->m_RenderContext->m_Recording.m_CallbackInfo = 0x0;
            }
        }
        else if (type == LUA_TFUNCTION)
        {
            if (cbk != 0x0)
            {
                dmScript::DestroyCallback(cbk);
                script_instance->m_RenderContext->m_Recording.m_CallbackInfo = 0x0;
            }
            cbk = dmScript::CreateCallback(L, 1);
            script_instance->m_RenderContext->m_Recording.m_CallbackInfo = cbk;
        }
        else
        {
            return DM_LUA_ERROR("argument 1 to render.set_listener() must be either nil or function");
        }
        return 0;
    }

   /*# recreate graphics resources after a context restore
    * Recreates, in chunks across several frames, all GPU resources that were created from resource
    * files (textures, shaders, buffers, meshes, render targets). Intended to be called after the
    * graphics context has been restored (see [ref:render.set_listener] and
    * `render.CONTEXT_EVENT_CONTEXT_RESTORED`), for example after a WebGL context restore on HTML5.
    *
    * Rendering stays paused while the resources are being recreated and is automatically resumed once
    * the process has finished. The work is spread across frames so the application stays responsive.
    * While the application window is hidden, the reload waits until it is shown again, unless
    * `engine.run_while_iconified` is set.
    * Calling it while the context is lost is an error. A context loss during the reload cancels it
    * without invoking its callbacks, so call it again after the next restore.
    *
    * With WebGPU, a lost device is reported through the same events. The engine requests a new
    * device on its own and sends `render.CONTEXT_EVENT_CONTEXT_RESTORED` once it is ready.
    *
    * Render targets are restored as well, including ones created at runtime with
    * [ref:render.render_target] — their contents are transient and are re-rendered by the next frame.
    *
    * Resources created at runtime from memory (for example textures made with
    * `resource.create_texture`) have no file to reload from: their handles stay valid, but the
    * application must upload the content again itself (e.g. with `resource.set_texture`) — the
    * finish callback is a good place to trigger that. The same goes for resources loaded from files and
    * changed at runtime (for example with `resource.set_texture`): they get the content of their file back.
    *
    * Resources are read again from the mounts that are present when they are recreated. If the game
    * loaded resources from Live Update archives, it must mount the same archives, in the same versions,
    * before calling this function. A resource that isn't found in any mount is skipped with a warning
    * in the log and can't be used until it is loaded again, for example by unloading and loading its
    * collection proxy. If a mount holds other content under the same paths, the recreated resources
    * may not match the ones that use them.
    *
    * @name render.reload_resources
    * @param finish_callback [type:fun(self:script_instance)] Called once when all resources have been recreated.
    * @param [progress_callback] [type:fun(self:script_instance, done:integer, total:integer)] Called every frame
    * while the resources are being recreated.
    *
    * `self`
    * : [type:script_instance] The render script instance.
    *
    * `done`
    * : [type:integer] The number of resources recreated so far, including the ones that were skipped.
    *
    * `total`
    * : [type:integer] The total number of resources to recreate.
    *
    * @examples
    *
    * ```lua
    * --- custom.render_script
    * function init(self)
    *    render.set_listener(function(self, event_type)
    *        if event_type == render.CONTEXT_EVENT_CONTEXT_RESTORED then
    *            render.reload_resources(function(self)
    *                print("All resources recreated")
    *            end, function(self, done, total)
    *                print("Recreated " .. done .. "/" .. total)
    *            end)
    *        end
    *    end)
    * end
    * ```
    */
    static int RenderScript_ReloadResources(lua_State* L)
    {
        DM_LUA_STACK_CHECK(L, 0);

        RenderScriptInstance* script_instance = RenderScriptInstance_Check(L);

        if (lua_type(L, 1) != LUA_TFUNCTION)
        {
            return DM_LUA_ERROR("argument 1 to render.reload_resources() must be a function (finish_callback)");
        }

        int progress_type = lua_type(L, 2);
        if (progress_type != LUA_TNONE && progress_type != LUA_TNIL && progress_type != LUA_TFUNCTION)
        {
            return DM_LUA_ERROR("argument 2 to render.reload_resources() must be a function or nil (progress_callback)");
        }

        if (dmAtomicLoadAcquire32(&script_instance->m_RenderContext->m_IsContextLost))
        {
            return DM_LUA_ERROR("render.reload_resources() must be called after render.CONTEXT_EVENT_CONTEXT_RESTORED");
        }

        dmScript::LuaCallbackInfo* finish   = dmScript::CreateCallback(L, 1);
        dmScript::LuaCallbackInfo* progress = progress_type == LUA_TFUNCTION ? dmScript::CreateCallback(L, 2) : 0x0;

        if (!dmRender::StartResourceReload(script_instance->m_RenderContext, finish, progress))
        {
            dmScript::DestroyCallback(finish);
            if (progress)
            {
                dmScript::DestroyCallback(progress);
            }
            return DM_LUA_ERROR("render.reload_resources() is already in progress");
        }
        return 0;
    }

    static const luaL_reg Render_methods[] =
    {
        {"enable_state",                    RenderScript_EnableState},
        {"disable_state",                   RenderScript_DisableState},
        {"render_target",                   RenderScript_RenderTarget},
        {"delete_render_target",            RenderScript_DeleteRenderTarget},
        {"set_render_target",               RenderScript_SetRenderTarget},
        {"set_render_target_size",          RenderScript_SetRenderTargetSize},
        {"enable_texture",                  RenderScript_EnableTexture},
        {"disable_texture",                 RenderScript_DisableTexture},
        {"get_render_target_width",         RenderScript_GetRenderTargetWidth},
        {"get_render_target_height",        RenderScript_GetRenderTargetHeight},
        {"clear",                           RenderScript_Clear},
        {"set_viewport",                    RenderScript_SetViewport},
        {"set_view",                        RenderScript_SetView},
        {"set_projection",                  RenderScript_SetProjection},
        {"set_blend_func",                  RenderScript_SetBlendFunc},
        {"set_blend_func_separate",         RenderScript_SetBlendFuncSeparate},
        {"set_blend_equation_separate",     RenderScript_SetBlendEquationSeparate},
        {"set_color_mask",                  RenderScript_SetColorMask},
        {"set_depth_mask",                  RenderScript_SetDepthMask},
        {"set_depth_func",                  RenderScript_SetDepthFunc},
        {"set_stencil_mask",                RenderScript_SetStencilMask},
        {"set_stencil_func",                RenderScript_SetStencilFunc},
        {"set_stencil_op",                  RenderScript_SetStencilOp},
        {"set_cull_face",                   RenderScript_SetCullFace},
        {"set_polygon_offset",              RenderScript_SetPolygonOffset},
        {"draw",                            RenderScript_Draw},
        {"draw_debug3d",                    RenderScript_DrawDebug3d},
        {"get_width",                       RenderScript_GetWidth},
        {"get_height",                      RenderScript_GetHeight},
        {"get_window_width",                RenderScript_GetWindowWidth},
        {"get_window_height",               RenderScript_GetWindowHeight},
        {"predicate",                       RenderScript_Predicate},
        {"constant_buffer",                 RenderScript_ConstantBuffer},
        {"enable_material",                 RenderScript_EnableMaterial},
        {"disable_material",                RenderScript_DisableMaterial},
        {"set_compute",                     RenderScript_SetCompute},
        {"dispatch_compute",                RenderScript_Dispatch},
        {"set_camera",                      RenderScript_SetCamera},
        {"set_listener",                    RenderScript_SetListener},
        {"reload_resources",                RenderScript_ReloadResources},
        {0, 0}
    };

    void InitializeRenderScriptContext(RenderScriptContext& context, dmGraphics::HContext graphics_context, dmScript::HContext script_context, uint32_t command_buffer_size)
    {
        context.m_CommandBufferSize = command_buffer_size;

        lua_State *L = dmScript::GetLuaState(script_context);
        context.m_LuaState = L;

        int top = lua_gettop(L);
        (void)top;

        RENDER_SCRIPT_TYPE_HASH = dmScript::RegisterUserType(L, RENDER_SCRIPT, RenderScript_methods, RenderScript_meta);

        dmScript::RegisterUserType(L, dmScript::SCRIPT_INSTANCE_NAME_RENDER, RenderScriptInstance_methods, RenderScriptInstance_meta);

        RENDER_SCRIPT_CONSTANTBUFFER_TYPE_HASH = dmScript::RegisterUserType(L, RENDER_SCRIPT_CONSTANTBUFFER, RenderScriptConstantBuffer_methods, RenderScriptConstantBuffer_meta);

        RENDER_SCRIPT_PREDICATE_TYPE_HASH = dmScript::RegisterUserType(L, RENDER_SCRIPT_PREDICATE, RenderScriptPredicate_methods, RenderScriptPredicate_meta);

        RENDER_SCRIPT_CONSTANTBUFFER_ARRAY_TYPE_HASH = dmScript::RegisterUserType(L, RENDER_SCRIPT_CONSTANTBUFFER_ARRAY, RenderScriptConstantBuffer_methods, RenderScriptConstantBufferArray_meta);

        luaL_register(L, RENDER_SCRIPT_LIB_NAME, Render_methods);

#define REGISTER_FRUSTUM_PLANES_CONSTANT(name)\
        lua_pushnumber(L, (lua_Number) dmRender::FRUSTUM_PLANES_##name); \
        lua_setfield(L, -2, "FRUSTUM_PLANES_"#name);

        REGISTER_FRUSTUM_PLANES_CONSTANT(SIDES);
        REGISTER_FRUSTUM_PLANES_CONSTANT(ALL);

#undef REGISTER_FRUSTUM_PLANES_CONSTANT

#define REGISTER_SORT_ORDER_CONSTANT(name)\
        lua_pushnumber(L, (lua_Number) dmRender::name); \
        lua_setfield(L, -2, #name);

        REGISTER_SORT_ORDER_CONSTANT(SORT_BACK_TO_FRONT);
        REGISTER_SORT_ORDER_CONSTANT(SORT_FRONT_TO_BACK);
        REGISTER_SORT_ORDER_CONSTANT(SORT_NONE);

#undef REGISTER_SORT_ORDER_CONSTANT

        // Render-target creation flags
        lua_pushnumber(L, RENDER_SCRIPT_FLAG_TEXTURE_BIT);
        lua_setfield(L, -2, "TEXTURE_BIT");

        lua_pushnumber(L, dmRender::CONTEXT_LOST);
        lua_setfield(L, -2, "CONTEXT_EVENT_CONTEXT_LOST");

        lua_pushnumber(L, dmRender::CONTEXT_RESTORED);
        lua_setfield(L, -2, "CONTEXT_EVENT_CONTEXT_RESTORED");

        lua_pop(L, 1);

        assert(top == lua_gettop(L));
    }

    void FinalizeRenderScriptContext(RenderScriptContext& context, dmScript::HContext script_context)
    {
        context.m_LuaState = 0;
    }

    static bool LoadRenderScript(lua_State* L, dmLuaDDF::LuaSource *source, RenderScript* script)
    {
        for (uint32_t i = 0; i < MAX_RENDER_SCRIPT_FUNCTION_COUNT; ++i)
            script->m_FunctionReferences[i] = LUA_NOREF;

        bool result = false;
        int top = lua_gettop(L);
        (void) top;

        int ret = dmScript::LuaLoad(L, source);
        if (ret == 0)
        {
            lua_rawgeti(L, LUA_REGISTRYINDEX, script->m_InstanceReference);
            dmScript::SetInstance(L);

            ret = dmScript::PCall(L, 0, 0);
            if (ret == 0)
            {
                for (uint32_t i = 0; i < MAX_RENDER_SCRIPT_FUNCTION_COUNT; ++i)
                {
                    lua_getglobal(L, RENDER_SCRIPT_FUNCTION_NAMES[i]);
                    if (lua_isnil(L, -1) == 0)
                    {
                        if (lua_type(L, -1) == LUA_TFUNCTION)
                        {
                            script->m_FunctionReferences[i] = dmScript::Ref(L, LUA_REGISTRYINDEX);
                        }
                        else
                        {
                            dmLogError("The global name '%s' in '%s' must be a function.", RENDER_SCRIPT_FUNCTION_NAMES[i], source->m_Filename);
                            lua_pop(L, 1);
                            goto bail;
                        }
                    }
                    else
                    {
                        script->m_FunctionReferences[i] = LUA_NOREF;
                        lua_pop(L, 1);
                    }
                }
                result = true;
                script->m_SourceFileName = strdup(source->m_Filename);
            }
            lua_pushnil(L);
            dmScript::SetInstance(L);
        }
        else
        {
            dmLogError("Error running script: %s", lua_tostring(L,-1));
            lua_pop(L, 1);
        }
bail:
        for (uint32_t i = 0; i < MAX_RENDER_SCRIPT_FUNCTION_COUNT; ++i)
        {
            lua_pushnil(L);
            lua_setglobal(L, RENDER_SCRIPT_FUNCTION_NAMES[i]);
        }
        assert(top == lua_gettop(L));
        return result;
    }

    static void ResetRenderScript(HRenderScript render_script) {
        memset(render_script, 0, sizeof(RenderScript));
        render_script->m_InstanceReference = LUA_NOREF;
        for (uint32_t i = 0; i < MAX_RENDER_SCRIPT_FUNCTION_COUNT; ++i) {
            render_script->m_FunctionReferences[i] = LUA_NOREF;
        }
    }

    static void ClearRenderScript(HRenderContext render_context, HRenderScript render_script, bool release_instance_reference)
    {
        lua_State* L = render_script->m_RenderContext->m_Recording.m_RenderScriptContext.m_LuaState;
        for (uint32_t i = 0; i < MAX_RENDER_SCRIPT_FUNCTION_COUNT; ++i)
        {
            if (render_script->m_FunctionReferences[i] != LUA_NOREF)
            {
                dmScript::Unref(L, LUA_REGISTRYINDEX, render_script->m_FunctionReferences[i]);
                render_script->m_FunctionReferences[i] = LUA_NOREF;
            }
        }
        if (release_instance_reference)
        {
            dmScript::Unref(L, LUA_REGISTRYINDEX, render_script->m_InstanceReference);
            render_script->m_InstanceReference = LUA_NOREF;
        }
        free((void*)render_script->m_SourceFileName);
        render_script->m_SourceFileName = 0;
    }

    void DeleteRenderScript(HRenderContext render_context, HRenderScript render_script)
    {
        ClearRenderScript(render_context, render_script, true);
        render_script->~RenderScript();
        ResetRenderScript(render_script);
    }

    HRenderScript NewRenderScript(HRenderContext render_context, dmLuaDDF::LuaSource* source)
    {
        lua_State* L = render_context->m_Recording.m_RenderScriptContext.m_LuaState;
        int top = lua_gettop(L);
        (void)top;

        HRenderScript render_script = (HRenderScript)lua_newuserdata(L, sizeof(RenderScript));
        ResetRenderScript(render_script);

        render_script->m_RenderContext = render_context;
        luaL_getmetatable(L, RENDER_SCRIPT);
        lua_setmetatable(L, -2);
        render_script->m_InstanceReference = dmScript::Ref(L, LUA_REGISTRYINDEX);
        render_script->m_SourceFileName = 0;
        if (LoadRenderScript(L, source, render_script))
        {
            assert(top == lua_gettop(L));
            return render_script;
        }
        else
        {
            DeleteRenderScript(render_context, render_script);
            assert(top == lua_gettop(L));
            return 0;
        }
    }

    bool ReloadRenderScript(HRenderContext render_context, HRenderScript render_script, dmLuaDDF::LuaSource* source)
    {
        ClearRenderScript(render_context, render_script, false);
        return LoadRenderScript(render_context->m_Recording.m_RenderScriptContext.m_LuaState, source, render_script);
    }

    static void ResetRenderScriptInstance(HRenderScriptInstance render_script_instance)
    {
        memset(render_script_instance, 0, sizeof(RenderScriptInstance));
        render_script_instance->m_ScriptInstance.m_Type = dmScript::SCRIPT_INSTANCE_TYPE_RENDER;
        render_script_instance->m_InstanceReference = LUA_NOREF;
        render_script_instance->m_RenderScriptDataReference = LUA_NOREF;
        render_script_instance->m_ContextTableReference = LUA_NOREF;
    }

    HRenderScriptInstance NewRenderScriptInstance(dmRender::HRenderContext render_context, HRenderScript render_script)
    {
        lua_State* L = render_context->m_Recording.m_RenderScriptContext.m_LuaState;

        int top = lua_gettop(L);
        (void) top;

        RenderScriptInstance* i = (RenderScriptInstance*)lua_newuserdata(L, sizeof(RenderScriptInstance));
        ResetRenderScriptInstance(i);
        i->m_PredicateCount = 0;
        i->m_UniqueScriptId = dmScript::GenerateUniqueScriptId();
        i->m_RenderScript = render_script;
        i->m_ScriptWorld = render_context->m_Recording.m_ScriptWorld;
        i->m_RenderContext = render_context;
        dmMessage::URL url;
        url.m_Socket = render_context->m_Socket;
        dmScript::SetURL(&i->m_ScriptInstance, url);
        i->m_CommandCapacity = render_context->m_Recording.m_RenderScriptContext.m_CommandBufferSize;
        i->m_RenderResources.SetCapacity(16, 8);

        lua_pushvalue(L, -1);
        i->m_InstanceReference = dmScript::Ref(L, LUA_REGISTRYINDEX);

        lua_newtable(L);
        i->m_RenderScriptDataReference = dmScript::Ref( L, LUA_REGISTRYINDEX );

        lua_newtable(L);
        i->m_ContextTableReference = dmScript::Ref( L, LUA_REGISTRYINDEX );

        luaL_getmetatable(L, dmScript::SCRIPT_INSTANCE_NAME_RENDER);
        lua_setmetatable(L, -2);

        dmScript::SetInstance(L);
        dmScript::InitializeInstance(i->m_ScriptWorld);
        lua_pushnil(L);
        dmScript::SetInstance(L);

        assert(top == lua_gettop(L));

        return i;
    }

    void DeleteRenderScriptInstance(HRenderScriptInstance render_script_instance)
    {
        lua_State* L = render_script_instance->m_RenderContext->m_Recording.m_RenderScriptContext.m_LuaState;

        int top = lua_gettop(L);
        (void) top;

        lua_rawgeti(L, LUA_REGISTRYINDEX, render_script_instance->m_InstanceReference);
        dmScript::SetInstance(L);
        dmScript::FinalizeInstance(render_script_instance->m_ScriptWorld);
        lua_pushnil(L);
        dmScript::SetInstance(L);

        dmScript::Unref(L, LUA_REGISTRYINDEX, render_script_instance->m_InstanceReference);
        dmScript::Unref(L, LUA_REGISTRYINDEX, render_script_instance->m_RenderScriptDataReference);
        dmScript::Unref(L, LUA_REGISTRYINDEX, render_script_instance->m_ContextTableReference);

        assert(top == lua_gettop(L));

        for (uint32_t i = 0; i < render_script_instance->m_PredicateCount; ++i)
        {
            delete render_script_instance->m_Predicates[i];
        }
        ClearRenderScriptCommands(render_script_instance);
        DeleteRenderFrame(render_script_instance->m_ScratchFrame);
        render_script_instance->~RenderScriptInstance();
        ResetRenderScriptInstance(render_script_instance);
    }

    void SetRenderScriptInstanceRenderScript(HRenderScriptInstance render_script_instance, HRenderScript render_script)
    {
        render_script_instance->m_RenderScript = render_script;
    }

    static void AddRenderScriptBinding(HRenderScriptInstance render_script_instance, const char* name, const RenderResource& binding)
    {
        if (render_script_instance->m_RenderResources.Full())
        {
            uint32_t new_capacity = 2 * render_script_instance->m_RenderResources.Capacity();
            render_script_instance->m_RenderResources.SetCapacity(2 * new_capacity, new_capacity);
        }

        render_script_instance->m_RenderResources.Put(dmHashString64(name), binding);
    }

    void AddRenderScriptInstanceRenderResource(HRenderScriptInstance instance, const char* name, uint64_t resource, RenderResourceType type)
    {
        RenderResource binding = {};
        binding.m_Resource = resource;
        binding.m_Type = type;
        AddRenderScriptBinding(instance, name, binding);
    }

    void AddRenderScriptInstanceRenderTarget(HRenderScriptInstance instance, const char* name, const dmGraphics::HRenderTarget* target)
    {
        RenderResource binding = {};
        binding.m_RenderTarget = target;
        binding.m_Type = RENDER_RESOURCE_TYPE_RENDER_TARGET;
        AddRenderScriptBinding(instance, name, binding);
    }

    void ClearRenderScriptInstanceRenderResources(HRenderScriptInstance render_script_instance)
    {
        render_script_instance->m_RenderResources.Clear();
    }

    static void RefreshRenderResourceBindings(HRenderContext context, RenderResourceType type, uint64_t previous_resource,
                                              const dmGraphics::HTexture* previous_textures, const dmGraphics::HTexture* textures, uint32_t texture_count)
    {
        // Reload currently updates renderer bindings directly on the game thread.
        // This is only safe inline, where that thread owns both game and rendering.
        // Threaded reloads must route these updates to the render owner first.
        assert(IsRenderExecutionOwner(context->m_Execution, EXECUTION_OWNER_GAME));
        assert(IsRenderExecutionOwner(context->m_Execution, EXECUTION_OWNER_RENDER));
        if (type == RENDER_RESOURCE_TYPE_MATERIAL && (uint64_t)context->m_Material == previous_resource)
        {
            context->m_Material = 0;
        }
        else if (type == RENDER_RESOURCE_TYPE_COMPUTE && (uint64_t)context->m_ComputeProgram == previous_resource)
        {
            context->m_ComputeProgram = 0;
        }

        for (uint32_t i = 0; i < context->m_TextureBindTable.Size(); ++i)
        {
            TextureBinding& texture_binding = context->m_TextureBindTable[i];
            for (uint32_t j = 0; j < texture_count; ++j)
            {
                if (previous_textures[j] && texture_binding.m_Texture == previous_textures[j])
                {
                    texture_binding.m_Texture = textures ? textures[j] : 0;
                    if (!texture_binding.m_Texture)
                    {
                        texture_binding.m_Samplerhash = 0;
                    }
                    break;
                }
            }
        }
    }

    void RefreshRenderTargetTextureBindings(HRenderContext context, const dmGraphics::HTexture* previous, const dmGraphics::HTexture* textures, uint32_t count)
    {
        RefreshRenderResourceBindings(context, RENDER_RESOURCE_TYPE_RENDER_TARGET, 0, previous, textures, count);
    }

    void ClearRenderResourceBindings(HRenderContext context, RenderResourceType type, uint64_t resource,
                                     const dmGraphics::HTexture* textures, uint32_t texture_count)
    {
        RefreshRenderResourceBindings(context, type, resource, textures, 0, texture_count);
    }

    RenderScriptResult RunScript(HRenderScriptInstance script_instance, RenderScriptFunction script_function, void* args)
    {
        DM_PROFILE("RenderScript");

        const HRenderCamera previous_camera = script_instance->m_SelectedRenderCamera;
        const bool previous_use_frustum = script_instance->m_SelectedCameraUseFrustum;
        if (!script_instance->m_RecordingFrame)
        {
            script_instance->m_RecordingResult = RENDER_FRAME_OK;
        }
        RenderScriptResult result = RENDER_SCRIPT_RESULT_OK;
        HRenderScript script = script_instance->m_RenderScript;
        if (script->m_FunctionReferences[script_function] != LUA_NOREF)
        {
            lua_State* L = script_instance->m_RenderContext->m_Recording.m_RenderScriptContext.m_LuaState;
            int top = lua_gettop(L);
            (void) top;

            lua_rawgeti(L, LUA_REGISTRYINDEX, script_instance->m_InstanceReference);
            dmScript::SetInstance(L);

            lua_rawgeti(L, LUA_REGISTRYINDEX, script->m_FunctionReferences[script_function]);
            lua_rawgeti(L, LUA_REGISTRYINDEX, script_instance->m_InstanceReference);

            int arg_count = 1;

            const char* message_name = 0;
            if (script_function == RENDER_SCRIPT_FUNCTION_ONMESSAGE)
            {
                arg_count = 4;

                dmMessage::Message* message = (dmMessage::Message*)args;
                dmScript::PushHash(L, message->m_Id);
                if (message->m_Descriptor != 0)
                {
                    dmDDF::Descriptor* descriptor = (dmDDF::Descriptor*)message->m_Descriptor;
                    // TODO: setjmp/longjmp here... how to handle?!!! We are not running "from lua" here
                    // lua_cpcall?
                    message_name = descriptor->m_Name;
                    dmScript::PushDDF(L, descriptor, (const char*)message->m_Data, true);
                }
                else
                {
                    if (ProfileIsInitialized())
                    {
                        // Try to find the message name via id and reverse hash
                        message_name = (const char*)dmHashReverse64(message->m_Id, 0);
                    }
                    if (message->m_DataSize > 0)
                    {
                        dmScript::PushTable(L, (const char*)message->m_Data, message->m_DataSize);
                    }
                    else
                    {
                        lua_newtable(L);
                    }
                }
                dmScript::PushURL(L, message->m_Sender);
            }
            else if (script_function == RENDER_SCRIPT_FUNCTION_UPDATE)
            {
                float* dt = (float*)args;
                lua_pushnumber(L, (lua_Number) *dt);
                arg_count += 1;
            }

            {
                char buffer[128];
                const char* profiler_string = dmScript::GetProfilerString(L, 0, script->m_SourceFileName, RENDER_SCRIPT_FUNCTION_NAMES[script_function], message_name, buffer, sizeof(buffer));
                DM_PROFILE_DYN(profiler_string, 0);

                if (dmScript::PCall(L, arg_count, 0) != 0)
                {
                    assert(top == lua_gettop(L));
                    result = RENDER_SCRIPT_RESULT_FAILED;
                }
            }

            lua_pushnil(L);
            dmScript::SetInstance(L);

            assert(top == lua_gettop(L));
        }

        if (script_function != RENDER_SCRIPT_FUNCTION_UPDATE)
        {
            // Lifecycle commands are discarded, so they cannot commit camera selection.
            script_instance->m_SelectedRenderCamera = previous_camera;
            script_instance->m_SelectedCameraUseFrustum = previous_use_frustum;
        }
        return result;
    }

    RenderScriptResult InitRenderScriptInstance(HRenderScriptInstance instance)
    {
        return RunScript(instance, RENDER_SCRIPT_FUNCTION_INIT, 0x0);
    }

    struct DispatchContext
    {
        HRenderScriptInstance m_Instance;
        RenderScriptResult m_Result;
    };

    void DispatchCallback(dmMessage::Message *message, void* user_ptr)
    {
        DispatchContext* context = (DispatchContext*)user_ptr;
        HRenderScriptInstance instance = context->m_Instance;
        if (message->m_Descriptor != 0)
        {
            dmDDF::Descriptor* descriptor = (dmDDF::Descriptor*)message->m_Descriptor;
            bool is_draw_message = descriptor == dmRenderDDF::DrawText::m_DDFDescriptor || descriptor == dmRenderDDF::DrawDebugText::m_DDFDescriptor ||
                                   descriptor == dmRenderDDF::DrawLine::m_DDFDescriptor;
            if (is_draw_message && IsRenderPaused(instance->m_RenderContext))
            {
                // Nothing is drawn while the graphics context is lost, and the text and lines would only
                // fill the buffers until the restore.
                return;
            }
            if (descriptor == dmRenderDDF::DrawText::m_DDFDescriptor || descriptor == dmRenderDDF::DrawDebugText::m_DDFDescriptor)
            {
                if (instance->m_RenderContext->m_SystemFontMap == 0)
                {
                    dmLogWarning("The text can not be rendered since the system font is not set.");
                    context->m_Result = RENDER_SCRIPT_RESULT_FAILED;
                    return;
                }

                DrawTextParams params;
                if (descriptor == dmRenderDDF::DrawText::m_DDFDescriptor)
                {
                    dmRenderDDF::DrawText* dt = (dmRenderDDF::DrawText*)message->m_Data;
                    const char* text = (const char*) ((uintptr_t) dt + (uintptr_t) dt->m_Text);
                    params.m_Text = text;
                    params.m_WorldTransform.setTranslation(dmVMath::Vector3(dt->m_Position));
                    params.m_FaceColor = dmVMath::Vector4(0.0f, 0.0f, 1.0f, 1.0f);
                }
                else
                {
                    dmRenderDDF::DrawDebugText* dt = (dmRenderDDF::DrawDebugText*)message->m_Data;
                    const char* text = (const char*) ((uintptr_t) dt + (uintptr_t) dt->m_Text);
                    params.m_Text = text;
                    params.m_WorldTransform.setTranslation(dmVMath::Vector3(dt->m_Position));
                    params.m_FaceColor = dt->m_Color;
                }
                DrawText(instance->m_RenderContext, instance->m_RenderContext->m_SystemFontMap, 0, 0, params);
                return;
            }
            else if (descriptor == dmRenderDDF::DrawLine::m_DDFDescriptor)
            {
                dmRenderDDF::DrawLine* dl = (dmRenderDDF::DrawLine*)message->m_Data;
                Line3D(instance->m_RenderContext, dl->m_StartPoint, dl->m_EndPoint, dl->m_Color, dl->m_Color);
                return;
            }
            else if (descriptor == dmRenderDDF::Resize::m_DDFDescriptor)
            {
                dmRenderDDF::Resize* resize_msg = (dmRenderDDF::Resize*)message->m_Data;
                dmGraphics::ResizeWindow(instance->m_RenderContext->m_GraphicsContext, resize_msg->m_Width, resize_msg->m_Height);
                return;
            }
        }
        context->m_Result = RunScript(instance, RENDER_SCRIPT_FUNCTION_ONMESSAGE, message);
    }

    RenderScriptResult DispatchRenderScriptInstance(HRenderScriptInstance instance)
    {
        DM_PROFILE("DispatchRSI");
        DispatchContext context;
        context.m_Instance = instance;
        context.m_Result = RENDER_SCRIPT_RESULT_OK;
        dmMessage::Dispatch(instance->m_RenderContext->m_Socket, DispatchCallback, (void*)&context);
        dmGraphics::HContext graphics_context = instance->m_RenderContext->m_GraphicsContext;
        if (IsRenderPaused(instance->m_RenderContext) || dmGraphics::GetWindowWidth(graphics_context) == 0 || dmGraphics::GetWindowHeight(graphics_context) == 0)
        {
            // No update follows while rendering is paused or the surface is unavailable, so release message command storage here.
            ClearRenderScriptCommands(instance);
            if (instance->m_ScratchFrame)
            {
                ResetRenderFrame(instance->m_ScratchFrame);
            }
        }

        return context.m_Result;
    }

    void UpdateRenderScriptTimers(HRenderScriptInstance instance, float dt)
    {
        const HRenderCamera previous_camera = instance->m_SelectedRenderCamera;
        const bool previous_use_frustum = instance->m_SelectedCameraUseFrustum;
        dmScript::UpdateScriptWorld(instance->m_ScriptWorld, dt);
        instance->m_SelectedRenderCamera = previous_camera;
        instance->m_SelectedCameraUseFrustum = previous_use_frustum;
        ClearRenderScriptCommands(instance);
        if (instance->m_ScratchFrame)
        {
            ResetRenderFrame(instance->m_ScratchFrame);
        }
    }

    RenderScriptResult UpdateRenderScriptInstance(HRenderScriptInstance instance, float dt)
    {
        DM_PROFILE("UpdateRSI");
        ClearRenderScriptCommands(instance);
        HRenderFrameStorage frame = GetRenderScriptScratchFrame(instance);
        if (!frame)
        {
            return RENDER_SCRIPT_RESULT_FAILED;
        }
        ResetRenderFrame(frame);
        BeginRenderFrame(frame, 1);
        RenderFrameResult result = RecordRenderScriptInstance(instance, dt, frame);
        if (result != RENDER_FRAME_OK || SealRenderFrame(frame) != RENDER_FRAME_OK)
        {
            ResetRenderFrame(frame);
            return RENDER_SCRIPT_RESULT_FAILED;
        }

        dmGraphics::HContext graphics_context = instance->m_RenderContext->m_GraphicsContext;
        if (dmGraphics::GetWindowWidth(graphics_context) == 0 || dmGraphics::GetWindowHeight(graphics_context) == 0)
        {
            ResetRenderFrame(frame);
            return RENDER_SCRIPT_RESULT_OK;
        }

        const RenderFrameView& view = *GetRenderFrameView(frame);
        ConsumeRenderCommands(instance->m_RenderContext, view);
        // Keep a borrowed diagnostic view until the next recording/discard boundary.
        // The scratch slot retains storage for reuse; it never owns a second copy.
        for (uint32_t i = 0; i < view.m_Usage.m_TableCount; ++i)
        {
            if (view.m_Tables[i].m_Type == RENDER_COMMAND_TABLE_TYPE)
            {
                instance->m_CommandBuffer.Set((Command*)view.m_Tables[i].m_Data, view.m_Tables[i].m_Count,
                                              instance->m_CommandCapacity, true);
                break;
            }
        }
        return RENDER_SCRIPT_RESULT_OK;
    }

    void SetRenderScriptInstanceResourceCapture(HRenderScriptInstance instance, FRenderScriptResourceCapture capture, void* context, void* resource)
    {
        instance->m_CaptureResources = capture;
        instance->m_ResourceCaptureContext = context;
        instance->m_ResourceOwner = resource;
    }

    RenderFrameResult RecordRenderScriptInstance(HRenderScriptInstance instance, float dt, HRenderFrameStorage frame)
    {
        DM_PROFILE("RecordRSI");
        const HRenderCamera previous_camera = instance->m_SelectedRenderCamera;
        const bool previous_use_frustum = instance->m_SelectedCameraUseFrustum;
        ClearRenderScriptCommands(instance);
        if (instance->m_ScratchFrame && instance->m_ScratchFrame != frame)
        {
            ResetRenderFrame(instance->m_ScratchFrame);
        }
        instance->m_RecordingFrame = frame;

        // Retain the complete declared resource set, including bindings inherited
        // from earlier updates and render-target attachment aliases. Scratch is
        // consumed synchronously by its owner; retaining that owner in its own
        // scratch storage would create a self-reference cycle.
        if (instance->m_CaptureResources && frame != instance->m_ScratchFrame)
        {
            RenderFrameResult result = instance->m_CaptureResources(instance->m_ResourceCaptureContext, instance->m_ResourceOwner, frame);
            if (result != RENDER_FRAME_OK)
            {
                ClearRenderScriptCommands(instance);
                return FailRenderFrame(frame, result);
            }
        }

        dmScript::UpdateScriptWorld(instance->m_ScriptWorld, dt);
        dmGraphics::HContext graphics_context = instance->m_RenderContext->m_GraphicsContext;
        RenderScriptResult script_result = RENDER_SCRIPT_RESULT_OK;
        // A render timer can invalidate the surface before the update callback runs.
        if (dmGraphics::GetWindowWidth(graphics_context) != 0 && dmGraphics::GetWindowHeight(graphics_context) != 0)
        {
            script_result = RunScript(instance, RENDER_SCRIPT_FUNCTION_UPDATE, (void*)&dt);
        }

        RenderFrameResult result = instance->m_RecordingResult;
        if (script_result == RENDER_SCRIPT_RESULT_FAILED)
        {
            result = FailRenderFrame(frame, RENDER_FRAME_INVALID_ARGUMENT);
        }
        if (result == RENDER_FRAME_OK && instance->m_CommandBuffer.Size())
        {
            result = TrimRenderFrameTable(frame, instance->m_CommandTable, instance->m_CommandBuffer.Size());
        }

        if (result != RENDER_FRAME_OK || dmGraphics::GetWindowWidth(graphics_context) == 0 || dmGraphics::GetWindowHeight(graphics_context) == 0)
        {
            // A rejected snapshot cannot change selection inherited by the next frame.
            instance->m_SelectedRenderCamera = previous_camera;
            instance->m_SelectedCameraUseFrustum = previous_use_frustum;
        }

        // Commands and operands stay in the frame, including cancelled partial captures.
        ClearRenderScriptCommands(instance);
        return result;
    }

    void OnReloadRenderScriptInstance(HRenderScriptInstance render_script_instance)
    {
        RunScript(render_script_instance, RENDER_SCRIPT_FUNCTION_ONRELOAD, 0x0);
    }
}
