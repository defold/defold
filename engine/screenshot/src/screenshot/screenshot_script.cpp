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

#include "screenshot.h"

#include <dmsdk/engine/engine_event.hpp>
#include <dmsdk/extension/extension.hpp>
#include <dmsdk/gamesys/script.h>
#include <graphics/graphics.h>
#include <dmsdk/script/script.h>
#include <record/recorder_events.h>
#include <string.h>

namespace dmScreenshot
{
    static bool                       g_Initialized;
    static dmScript::LuaCallbackInfo* g_Callback;

    static void OnCaptureComplete(void*, CaptureResult& capture)
    {
        dmScript::LuaCallbackInfo* callback = g_Callback;
        g_Callback = 0;
        if (dmScript::IsCallbackValid(callback) && dmScript::SetupCallback(callback))
        {
            lua_State* L = dmScript::GetCallbackLuaContext(callback);
            lua_pushinteger(L, capture.m_Result == RESULT_OK ? dmRecord::EVENT_SCREENSHOT_READY : dmRecord::EVENT_ERROR);
            lua_newtable(L);
            if (capture.m_Path)
            {
                lua_pushstring(L, capture.m_Path);
                lua_setfield(L, -2, "path");
            }
            else if (capture.m_Result == RESULT_OK)
            {
                dmScript::PushBuffer(L, dmScript::LuaHBuffer(capture.m_Buffer, dmScript::OWNER_LUA));
                capture.m_Buffer = 0;
                lua_setfield(L, -2, "buffer");
                lua_pushliteral(L, "rgba");
                lua_setfield(L, -2, "type");
            }

            lua_pushnumber(L, capture.m_EngineFrame);
            lua_setfield(L, -2, "engine_frame");
            lua_pushinteger(L, capture.m_Width);
            lua_setfield(L, -2, "width");
            lua_pushinteger(L, capture.m_Height);
            lua_setfield(L, -2, "height");
            if (capture.m_Result != RESULT_OK)
            {
                lua_pushstring(L, GetResultString(capture.m_Result));
                lua_setfield(L, -2, "error");
            }

            dmScript::PCall(L, 3, 0);
            dmScript::TeardownCallback(callback);
        }

        dmScript::DestroyCallback(callback);
    }

    static int ScriptScreenshot(lua_State* L)
    {
        luaL_checktype(L, 1, LUA_TTABLE);
        luaL_checktype(L, 2, LUA_TFUNCTION);
        CaptureParams params = {};
        params.m_ResolutionMultiplier = 1.0;
        bool has_after_frames = false;
        lua_pushnil(L);
        while (lua_next(L, 1))
        {
            luaL_checktype(L, -2, LUA_TSTRING);
            size_t key_size;
            const char* key = lua_tolstring(L, -2, &key_size);
            if (key_size == 4 && !memcmp(key, "path", 4))
            {
                luaL_checktype(L, -1, LUA_TSTRING);
                size_t length;
                params.m_Path = lua_tolstring(L, -1, &length);
                if (!length || length >= MAX_PATH_SIZE || memchr(params.m_Path, 0, length))
                {
                    return luaL_error(L, "recorder.screenshot path must contain 1-1023 bytes without NUL characters");
                }
            }
            else if (key_size == 5 && !memcmp(key, "frame", 5))
            {
                luaL_checktype(L, -1, LUA_TNUMBER);
                lua_Number frame = lua_tonumber(L, -1);
                if (!(frame >= 1 && frame <= UINT32_MAX) || (uint32_t)frame != frame)
                {
                    return luaL_error(L, "recorder.screenshot frame must be an integer from 1 to 4294967295");
                }

                params.m_Frame = (uint32_t)frame;
            }
            else if (key_size == 12 && !memcmp(key, "after_frames", 12))
            {
                luaL_checktype(L, -1, LUA_TNUMBER);
                lua_Number delay = lua_tonumber(L, -1);
                if (!(delay >= 0 && delay <= MAX_AFTER_FRAMES) || (uint32_t)delay != delay)
                {
                    return luaL_error(L, "recorder.screenshot after_frames must be an integer from 0 to 600");
                }

                has_after_frames = true;
                params.m_AfterFrames = (uint32_t)delay;
            }
            else if (key_size == 21 && !memcmp(key, "resolution_multiplier", 21))
            {
                luaL_checktype(L, -1, LUA_TNUMBER);
                params.m_ResolutionMultiplier = lua_tonumber(L, -1);
                if (!IsValidResolutionMultiplier(params.m_ResolutionMultiplier))
                {
                    return luaL_error(L, "recorder.screenshot resolution_multiplier must be a number from 0.01 to 1.0");
                }
            }
            else if (key_size == 13 && !memcmp(key, "render_target", 13))
            {
                luaL_checktype(L, -1, LUA_TNUMBER);
                lua_Number value = lua_tonumber(L, -1);
                if (!(value >= 0 && value <= dmGraphics::MAX_ASSET_HANDLE_VALUE) || (dmGraphics::HRenderTarget)value != value)
                {
                    return luaL_error(L, "recorder.screenshot expects a render target handle");
                }

                params.m_RenderTarget = (dmGraphics::HRenderTarget)value;
            }
            else
            {
                return luaL_error(L, "unknown recorder.screenshot option '%s'", key);
            }

            lua_pop(L, 1);
        }

        if (params.m_Frame && has_after_frames)
        {
            return luaL_error(L, "recorder.screenshot cannot combine frame and after_frames");
        }

        if (!g_Initialized)
        {
            lua_pushnil(L);
            lua_pushliteral(L, "Cannot take a screenshot because the engine is shutting down.");
            return 2;
        }

        dmScript::LuaCallbackInfo* callback = dmScript::CreateCallback(L, 2);
        if (!callback)
        {
            return luaL_error(L, "unable to create screenshot callback");
        }

        params.m_Output = params.m_Path ? OUTPUT_PNG_FILE : OUTPUT_RGBA_BUFFER;
        Result result = Capture(params, OnCaptureComplete, 0);
        if (result != RESULT_OK)
        {
            dmScript::DestroyCallback(callback);
            lua_pushnil(L);
            lua_pushstring(L, GetResultString(result));
            return 2;
        }

        g_Callback = callback;
        lua_pushboolean(L, 1);
        return 1;
    }

    static dmExtension::Result InitializeScript(dmExtension::Params* params)
    {
        lua_State* L = params->m_L;
        DM_LUA_STACK_CHECK(L, 0);
        const luaL_Reg methods[] = { { "screenshot", ScriptScreenshot }, { 0, 0 } };
        luaL_register(L, "recorder", methods);
        lua_pushinteger(L, dmRecord::EVENT_ERROR);
        lua_setfield(L, -2, "EVENT_ERROR");
        lua_pushinteger(L, dmRecord::EVENT_SCREENSHOT_READY);
        lua_setfield(L, -2, "EVENT_SCREENSHOT_READY");
        lua_pushinteger(L, dmRecord::EVENT_SCREENSHOT_SAVED);
        lua_setfield(L, -2, "EVENT_SCREENSHOT_SAVED");
        lua_pop(L, 1);
        g_Initialized = true;
        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result UpdateScript(dmExtension::Params*)
    {
        // A buffer has no recipient once its script is deleted. File captures can still finish.
        if (g_Callback && !dmScript::IsCallbackValid(g_Callback) && CancelPendingCapture(OUTPUT_RGBA_BUFFER, 0))
        {
            dmScript::DestroyCallback(g_Callback);
            g_Callback = 0;
        }

        return dmExtension::RESULT_OK;
    }

    static dmExtension::Result FinalizeScript(dmExtension::Params*)
    {
        g_Initialized = false;
        if (g_Callback)
        {
            Finalize();
            dmScript::DestroyCallback(g_Callback);
            g_Callback = 0;
        }

        return dmExtension::RESULT_OK;
    }

    static void OnEvent(dmExtension::Params* params, dmhash_t id, const void* data, uint32_t size)
    {
        if (id == dmEngine::EVENT_STATE && data && size == sizeof(dmEngine::StateEvent) &&
            ((const dmEngine::StateEvent*)data)->m_State == dmEngine::STATE_DELETE_BEGIN)
        {
            FinalizeScript(params);
        }
    }

}

static dmExtension::Result RegisterExtension(dmExtension::HExtension extension)
{
    dmExtension::SetInitializeFn(extension, dmScreenshot::InitializeScript);
    dmExtension::SetUpdateFn(extension, dmScreenshot::UpdateScript);
    dmExtension::SetFinalizeFn(extension, dmScreenshot::FinalizeScript);
    dmExtension::SetEventFn(extension, dmScreenshot::OnEvent);
    return dmExtension::RESULT_OK;
}

DM_DECLARE_EXTENSION(ScriptScreenshot, RegisterExtension, 0)
