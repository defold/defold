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

#include "test_gamesys_private.h"
#include <dlib/atomic.h>
#include "../geometry.h"
#include <dlib/thread.h>
#include <dmsdk/gameobject/res_collection.h>
#include <font/render/text_arc.h>
#include <script/script_instance.h>

using namespace dmVMath;

struct PreloadedFont
{
    dmGameSystem::FontResource* m_Font;
};

static FontResult GetGlyph(dmRender::HFontMap font_map, HFont font, uint32_t codepoint, FontGlyph** glyph)
{
    if (!font)
    {
        return FONT_RESULT_ERROR;
    }

    FontResult r = dmRender::GetOrCreateGlyph(font_map, font, codepoint, glyph);
    if ((*glyph))
        (*glyph)->m_Codepoint = codepoint;
    return r;
}

static dmGameSystem::LabelComponent* GetLabelComponent(dmGameObject::HInstance instance, dmhash_t component_id)
{
    uint32_t component_type = 0;
    dmGameObject::HComponent component = 0;
    dmGameObject::HComponentWorld world = 0;
    EXPECT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(instance, component_id, &component_type, &component, &world));
    EXPECT_NE((void*)0, component);
    return (dmGameSystem::LabelComponent*) component;
}

static dmGameSystem::GuiComponent* GetGuiComponent(dmGameObject::HCollection collection)
{
    uint32_t component_type_index = dmGameObject::GetComponentTypeIndex(collection, dmHashString64("guic"));
    dmGameSystem::GuiWorld* gui_world = (dmGameSystem::GuiWorld*) dmGameObject::GetWorld(collection, component_type_index);
    EXPECT_NE((void*)0, gui_world);
    EXPECT_GT(gui_world->m_Components.Size(), 0u);
    return gui_world->m_Components.Size() > 0 ? gui_world->m_Components[0] : 0;
}

static HTextLayout GetGuiTextLayout(dmGui::HScene scene, dmGui::HNode node)
{
    dmGui::TextLayout layout = {};
    dmGui::GetNodeTextLayout(scene, node, &layout);
    return layout.m_Handle;
}

// Picking and rendering can share static text. Mutable layouts need a snapshot.
static void CheckDrawLayout(HTextLayout layout, HTextLayout queued)
{
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_NE((HTextLayout)0, queued);
    ASSERT_EQ(layout->m_IsFrozen ? layout : layout->m_DrawLayout, queued);
}

static void PostLabelSetText(dmGameObject::HCollection collection, dmhash_t go_id, dmhash_t component_id, const char* text, uintptr_t user_data)
{
    dmMessage::URL url;
    dmMessage::ResetURL(&url);
    url.m_Socket = dmGameObject::GetMessageSocket(collection);
    url.m_Path = go_id;
    url.m_Fragment = component_id;

    uint32_t text_len = strlen(text);
    uint32_t data_size = sizeof(dmGameSystemDDF::SetText) + text_len + 1;
    ASSERT_LE(data_size, dmMessage::DM_MESSAGE_MAX_DATA_SIZE);

    uint8_t data[dmMessage::DM_MESSAGE_MAX_DATA_SIZE];
    dmGameSystemDDF::SetText* message = (dmGameSystemDDF::SetText*)data;
    message->m_Text = (const char*)sizeof(dmGameSystemDDF::SetText);
    memcpy(data + sizeof(dmGameSystemDDF::SetText), text, text_len + 1);

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(&url, &url, dmGameSystemDDF::SetText::m_DDFDescriptor->m_NameHash, user_data, 0, (uintptr_t)dmGameSystemDDF::SetText::m_DDFDescriptor, data, data_size, 0));
}

struct GuiTextSubmitResult
{
    HTextLayout m_TextLayout;
    uint32_t    m_TextEntryCount;
    uint32_t    m_TextBufferSize;
};

// Submit the captured inputs without a draw so tests can inspect the queued
// text before the renderer clears it at the end of the inline frame.
static GuiTextSubmitResult QueueGuiAndGetTextLayout(dmGameSystem::HContext context, dmGameObject::HCollection collection)
{
    BeginInlineCollection(context, collection);
    dmRender::HRenderContext renderer = context->m_Params.m_RenderContext;
    GuiTextSubmitResult result;
    result.m_TextEntryCount = dmRender::TestGetQueuedTextCount(renderer);
    result.m_TextBufferSize = dmRender::TestGetTextBufferSize(renderer);
    result.m_TextLayout = result.m_TextEntryCount > 0 ? dmRender::TestGetQueuedText(renderer, 0).m_TextLayout : 0;
    return result;
}

static GuiTextSubmitResult PrepareGuiAndGetTextLayout(dmGameSystem::HContext context, dmGameObject::HCollection collection)
{
    GuiTextSubmitResult result = QueueGuiAndGetTextLayout(context, collection);
    EndInlineCollection(context);
    return result;
}

// Keep the previous draw layout alive until the new one is ready. Otherwise
// the allocator could reuse its address and hide the cache invalidation.
static GuiTextSubmitResult PrepareChangedGuiLayout(dmGameSystem::HContext context, dmGameObject::HCollection collection, HTextLayout previous)
{
    TextLayoutAcquire(previous);
    GuiTextSubmitResult next = PrepareGuiAndGetTextLayout(context, collection);
    EXPECT_NE(previous, next.m_TextLayout);
    TextLayoutRelease(previous);
    return next;
}

static HTextLayout GetSingleQueuedLayout(dmRender::HRenderContext context)
{
    uint32_t count = dmRender::TestGetQueuedTextCount(context);
    EXPECT_EQ(1u, count);
    EXPECT_EQ(0u, dmRender::TestGetTextBufferSize(context));
    return count == 1 ? dmRender::TestGetQueuedText(context, 0).m_TextLayout : 0;
}

static HTextLayout QueueLabelAndGetTextLayout(dmGameSystem::HContext context, dmGameObject::HCollection collection)
{
    BeginInlineCollection(context, collection);
    return GetSingleQueuedLayout(context->m_Params.m_RenderContext);
}

static HTextLayout PrepareLabelAndGetTextLayout(dmGameSystem::HContext context, dmGameObject::HCollection collection)
{
    HTextLayout layout = QueueLabelAndGetTextLayout(context, collection);
    EndInlineCollection(context);
    return layout;
}

static HTextLayout RenderLabelAndGetTextLayout(dmGameSystem::HContext context, dmGameObject::HCollection collection)
{
    DrawAndInspectInlineCollection(context, collection);
    HTextLayout layout = GetSingleQueuedLayout(context->m_Params.m_RenderContext);
    EndInlineCollection(context);
    return layout;
}

// Keep the frame open so a test can change game data before submission.
static void CaptureInlineFrame(dmGameSystem::HContext context, dmGameObject::HCollection collection, float dt)
{
    ASSERT_TRUE(dmGameSystem::BeginFrame(context));
    dmGameSystem::BeginRender(context, 0.0f, dt, false);
    ASSERT_TRUE(dmGameSystem::Render(context, collection));
}

static void DrawTextFrame(dmGameSystem::HContext context, dmGameObject::HCollection collection, float dt, HTextLayout expected)
{
    ASSERT_TRUE(dmGameSystem::SubmitRender(context, 0, dt, 0));
    EXPECT_EQ(expected, GetSingleQueuedLayout(context->m_Params.m_RenderContext));
    ASSERT_TRUE(dmGameSystem::PostUpdate(context, collection));
    dmGameSystem::EndRender(context);
}

// Ordered by LabelDesc::Pivot so the index is also the serialized pivot value.
static const char* layout_object_pivots[] = { "CENTER", "N", "NE", "E", "SE", "S", "SW", "W", "NW" };

struct LayoutObjectTextCase
{
    const char* m_Text;
    float m_Width;
    uint32_t m_MinLineCount;
    uint8_t m_MonospacePadding;
};

static const LayoutObjectTextCase layout_object_text_cases[] = {
    { "Here is the <sprite src=/icon.png width=1em height=1em/> logo", 200.0f, 1, 0 },
    { "Title\nHere is the <sprite src=/icon.png width=1em height=1em/> logo", 200.0f, 2, 0 },
    { "Here is the <sprite src=/icon.png width=1em height=1em/> logo", 80.0f, 2, 0 },
    { "سلام <sprite src=/icon.png width=1em height=1em/> سلام", 200.0f, 1, 0 },
    { "Here is the <sprite src=/icon.png width=1em height=1em/> logo", 80.0f, 2, 6 },
    { "سلام <sprite src=/icon.png width=1em height=1em/> سلام", 200.0f, 1, 6 },
};

class GuiLayoutObjectPivotTest : public GuiTest {};

class LabelLayoutObjectPivotTest : public LabelComponentTest
{
public:
    const char* GetContentFolder() const override { return "label"; }
};

static int CompareLastQueuedTextTransform(dmRender::HRenderContext context, const Matrix4& transform)
{
    const dmRender::TestTextEntry entry = dmRender::TestGetQueuedText(context, dmRender::TestGetQueuedTextCount(context) - 1);
    return memcmp(&transform, &entry.m_Transform, sizeof(transform));
}

static void CheckLayoutObjectRenderPosition(lua_State* L, dmRender::HRenderContext render_context, HTextLayout layout, const Point3& origin, bool north_west)
{
    DM_LUA_STACK_CHECK(L, 0);
    lua_getglobal(L, "layout_objects");
    ASSERT_TRUE(lua_istable(L, -1));
    ASSERT_EQ(1u, lua_objlen(L, -1));
    lua_rawgeti(L, -1, 1);
    lua_getfield(L, -1, "x");
    float x = lua_tonumber(L, -1);
    lua_pop(L, 1);
    lua_getfield(L, -1, "y");
    float y = lua_tonumber(L, -1);
    lua_pop(L, 3);

    dmRender::HRenderContext context = (dmRender::HRenderContext)render_context;
    ASSERT_EQ(1u, dmRender::TestGetQueuedTextCount(context));
    const dmRender::TestTextEntry entry = dmRender::TestGetQueuedText(context, 0);
    CheckDrawLayout(layout, entry.m_TextLayout);
    ASSERT_EQ(1u, TextLayoutGetObjectCount(layout));
    ASSERT_EQ(dmHashString64("sprite"), TextLayoutGetObjects(layout)[0].m_Tag);
    const float monospace_padding = dmRender::GetFontMapMonospaced(entry.m_FontMap) ? dmRender::GetFontMapPadding(entry.m_FontMap) : 0.0f;

    if (north_west && TextLayoutGetParagraphs(layout)[0].m_Direction == TEXT_DIRECTION_LTR)
    {
        // Working NW content retains the exact original coordinates. Legacy monospace padding needs rendering's inset.
        float layout_width, layout_height, original_x, original_y;
        TextLayoutGetBounds(layout, &layout_width, &layout_height);
        ASSERT_TRUE(TextLayoutGetObjectPosition(layout, TextLayoutGetObjects(layout), 0.0f, 0.0f, layout_width, &original_x, &original_y));
        EXPECT_EQ(original_x - monospace_padding * 0.5f, x);
        EXPECT_EQ(original_y, y);
    }

    // Use the render entry's alignment and transform to obtain the sprite's hit box.
    TextLayoutHitTestParams hit_test = {};
    hit_test.m_Tag = dmHashString64("sprite");
    hit_test.m_Width = entry.m_Width;
    hit_test.m_Height = entry.m_Height;
    hit_test.m_Align = entry.m_Align;
    hit_test.m_VAlign = entry.m_VAlign;
    hit_test.m_FontSize = dmRender::GetFontMapSize(entry.m_FontMap);
    hit_test.m_MonospacePadding = monospace_padding;
    TextLayoutHitTestObject(layout, hit_test);
    ASSERT_EQ(1u, layout->m_ObjectBounds.Size());
    const TextLayoutObjectBounds& bounds = layout->m_ObjectBounds[0];
    Vector4 rendered_position = entry.m_Transform * Point3(bounds.m_MinX, bounds.m_MinY, 0.0f);
    EXPECT_NEAR(rendered_position.getX(), origin.getX() + x, 0.0001f);
    EXPECT_NEAR(rendered_position.getY(), origin.getY() + y, 0.0001f);
}

static void CheckScriptObjectPosition(lua_State* L, const Point3& expected)
{
    DM_LUA_STACK_CHECK(L, 0);
    lua_getglobal(L, "layout_objects");
    ASSERT_TRUE(lua_istable(L, -1));
    ASSERT_EQ(1u, lua_objlen(L, -1));
    lua_rawgeti(L, -1, 1);
    const char* fields[] = { "x", "y", "z" };
    for (uint32_t i = 0; i < 3; ++i)
    {
        lua_getfield(L, -1, fields[i]);
        ASSERT_TRUE(lua_isnumber(L, -1));
        EXPECT_NEAR(expected.getElem(i), lua_tonumber(L, -1), 0.001f);
        lua_pop(L, 1);
    }
    lua_pop(L, 2);
}

static void SetLayoutObjectTextCase(lua_State* L, const LayoutObjectTextCase& text_case, dmGameSystem::FontResource* font_resource)
{
    // Exercise the padding settings supplied by legacy compiled monospaced fonts.
    dmRender::HFontMap font_map = (dmRender::HFontMap)dmGameSystem::ResFontGetHandle(font_resource);
    dmRender::TestSetFontMapPadding(font_map, text_case.m_MonospacePadding);
    lua_pushstring(L, text_case.m_Text);
    lua_setglobal(L, "layout_object_text");
    lua_pushnumber(L, text_case.m_Width);
    lua_setglobal(L, "layout_object_width");
}

static dmhash_t GetTextLayoutGlyphFontPathHash(dmGameSystem::FontResource* font_resource, HTextLayout layout)
{
    EXPECT_NE((HTextLayout)0, layout);
    if (!layout)
        return 0;

    uint32_t glyph_count = TextLayoutGetGlyphCount(layout);
    EXPECT_GT(glyph_count, 0u);
    if (glyph_count == 0)
        return 0;

    return dmGameSystem::ResFontGetPathHashFromFont(font_resource, TextLayoutGetGlyphs(layout)[0].m_Font);
}

static bool FindFallbackCodepoint(HFont primary_font, HFont fallback_font, uint32_t first_codepoint, uint32_t last_codepoint, uint32_t* out_codepoint)
{
    for (uint32_t codepoint = first_codepoint; codepoint <= last_codepoint; ++codepoint)
    {
        if (FontGetGlyphIndex(primary_font, codepoint) == 0 && FontGetGlyphIndex(fallback_font, codepoint) != 0)
        {
            *out_codepoint = codepoint;
            return true;
        }
    }
    return false;
}

static float GetFloatProperty(dmGameObject::HInstance go, dmhash_t component_id, dmhash_t property_id)
{
    dmGameObject::PropertyDesc property_desc;
    dmGameObject::PropertyOptions property_opt;
    dmGameObject::GetProperty(go, component_id, property_id, property_opt, property_desc);
    return property_desc.m_Variant.m_Number;
}

TEST_F(CursorTest, GuiFlipbookCursor)
{
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);

    dmhash_t go_id = dmHashString64("/go");
    dmhash_t gui_comp_id = dmHashString64("gui");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_flipbook_cursor.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    dmMessage::URL msg_url;
    dmMessage::ResetURL(&msg_url);
    msg_url.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    msg_url.m_Path = go_id;
    msg_url.m_Fragment = gui_comp_id;

    // Update one second at a time.
    // The tilesource animation is one frame per second,
    // will make it easier to predict the cursor.
    m_UpdateContext.m_DT = 1.0f;

    bool continue_test = true;
    while (continue_test) {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

        // check if there was an error
        lua_getglobal(L, "test_err");
        bool test_err = lua_toboolean(L, -1);
        lua_pop(L, 1);
        lua_getglobal(L, "test_err_str");
        const char* test_err_str = lua_tostring(L, -1);
        lua_pop(L, 1);

        if (test_err) {
            dmLogError("Lua Error: %s", test_err_str);
        }

        ASSERT_FALSE(test_err);

        // continue test?
        lua_getglobal(L, "continue_test");
        continue_test = lua_toboolean(L, -1);
        lua_pop(L, 1);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_P(CursorTest, Cursor)
{
    const CursorTestParams& params = GetParam();
    const char* anim_id_str = params.m_AnimationId;
    dmhash_t go_id = dmHashString64("/go");
    dmhash_t cursor_prop_id = dmHashString64("cursor");
    dmhash_t sprite_comp_id = dmHashString64("sprite");
    dmhash_t animation_id = dmHashString64(anim_id_str);
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/sprite/cursor.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    // Dummy URL, just needed to kick flipbook animation on sprite
    dmMessage::URL msg_url;
    dmMessage::ResetURL(&msg_url);
    msg_url.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    msg_url.m_Path = go_id;
    msg_url.m_Fragment = sprite_comp_id;

    // Send animation to sprite component
    dmGameSystemDDF::PlayAnimation msg;
    msg.m_Id = animation_id;
    msg.m_Offset = params.m_CursorStart;
    msg.m_PlaybackRate = params.m_PlaybackRate;

    ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::PostDDF(&msg, &msg_url, &msg_url, (uintptr_t)go, 0, 0));

    m_UpdateContext.m_DT = 0.0f;
    dmGameObject::Update(m_Collection, &m_UpdateContext);

    // Update one second at a time.
    // The tilesource animation is one frame per second,
    // will make it easier to predict the cursor.
    m_UpdateContext.m_DT = 1.0f;

    for (int i = 0; i < params.m_ExpectedCount; ++i)
    {
        ASSERT_EQ(params.m_Expected[i], GetFloatProperty(go, sprite_comp_id, cursor_prop_id));
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, GetSetMaterialConstants)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/get_set_material_constants.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
}

// Each GUI world has its own collection before any GUI components are created.
TEST_F(GuiTest, WorldCollectionBeforeComponentCreation)
{
    dmGameObject::HCollection second_collection = dmGameObject::NewCollection("second_gui", m_Factory, m_Register, 1, 0);
    ASSERT_NE((dmGameObject::HCollection)0, second_collection);

    const dmGameObject::HCollection collections[] = { m_Collection, second_collection };
    const uint32_t type_index = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("guic"));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(collections); ++i)
    {
        dmGameSystem::GuiWorld* world = (dmGameSystem::GuiWorld*)dmGameObject::GetWorld(collections[i], type_index);
        ASSERT_NE((void*)0, world);
        EXPECT_EQ(0u, world->m_Components.Size());
        EXPECT_EQ(collections[i], world->m_Collection);
    }

    dmGameObject::DeleteCollection(second_collection);
}

// A GUI created before its owner is named must cache the assigned URL at init.
TEST_F(GuiTest, ScriptURLWithLateOwnerIdentifier)
{
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/gui/valid_gui.goc");
    ASSERT_NE((dmGameObject::HInstance)0, go);
    dmGameSystem::GuiComponent* component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0, component);
    dmScript::ScriptInstance* script = dmGui::GetSceneScriptInstance(component->m_Scene);
    ASSERT_EQ(0, dmScript::GetURL(script).m_Socket);

    dmhash_t id = dmHashString64("/panel");
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::SetIdentifier(m_Collection, go, id));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const dmMessage::URL& url = dmScript::GetURL(script);
    ASSERT_EQ(dmGameObject::GetMessageSocket(m_Collection), url.m_Socket);
    ASSERT_EQ(id, url.m_Path);
    ASSERT_EQ(dmHashString64("gui"), url.m_Fragment);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Reload callbacks must see the reattached GUI socket, including for a scene spawned into a finalized collection.
TEST_F(GuiTest, ScriptURLAfterFailedCollectionReload)
{
    dmGameObjectDDF::InstanceDesc panel;
    // DDF serializes a fourth Vector3 lane, which is padding in scalar Vectormath.
    memset(&panel, 0, sizeof(panel));
    panel.m_Id = "/panel";
    panel.m_Prototype = "/gui/valid_gui.goc";
    panel.m_Position = Point3(0.0f, 0.0f, 0.0f);
    panel.m_Rotation = Quat::identity();
    panel.m_Scale = 1.0f;
    panel.m_Scale3 = Vector3(1.0f);
    dmGameObjectDDF::CollectionDesc desc = {};
    desc.m_Name = "original";
    desc.m_Instances.m_Data = &panel;
    desc.m_Instances.m_Count = 1;
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&desc, desc.m_DDFDescriptor, buffer));

    const char* path = "/gui/reload.collectionc";
    dmGameObject::CollectionResource* resource;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, path, buffer.Begin(), buffer.Size(), (void**)&resource));
    dmGameObject::HCollection collection = dmGameObject::ResCollectionGetCollection(resource);
    dmGui::HScene scene = GetGuiComponent(collection)->m_Scene;
    const char code[] = "function on_reload(self) observed_gui_url = msg.url() end";
    dmLuaDDF::LuaSource source = {};
    source.m_Filename = "@/gui/valid.gui_script";
    source.m_Script.m_Data = (uint8_t*)code;
    source.m_Script.m_Count = sizeof(code) - 1;
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetScript(dmGui::GetSceneScript(scene), &source));

    panel.m_Prototype = "/gui/missing.goc";
    const char* names[] = { "before_init", "active", "after_final", "spawned" };
    const char* owner = "/panel";
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(names); ++i)
    {
        if (i == 1)
        {
            ASSERT_TRUE(dmGameObject::Init(collection));
        }
        else if (i == 2)
        {
            ASSERT_TRUE(dmGameObject::Final(collection));
        }
        else if (i == 3)
        {
            owner = "/spawned";
            dmGameObject::HInstance go = Spawn(m_Factory, collection, "/gui/valid_gui.goc", dmHashString64(owner));
            ASSERT_NE((dmGameObject::HInstance)0, go);
            uint32_t type;
            dmGameObject::HComponent component;
            ASSERT_EQ(dmGameObject::RESULT_OK, dmGameObject::GetComponent(go, dmHashString64("gui"), &type, &component, 0));
            scene = ((dmGameSystem::GuiComponent*)component)->m_Scene;
        }

        // A GUI resource reload can run the scene's init even while its game object is inactive.
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/gui/valid.guic", 0));
        desc.m_Name = names[i];
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&desc, desc.m_DDFDescriptor, buffer));
        ASSERT_NE(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
        ASSERT_EQ(collection, dmGameObject::ResCollectionGetCollection(resource));
        ASSERT_EQ(dmHashString64(names[i]), dmGameObject::GetMessageSocket(collection));

        ASSERT_EQ(dmGui::RESULT_OK, dmGui::ReloadScene(scene));
        lua_getglobal(L, "observed_gui_url");
        const dmMessage::URL* url = dmScript::ToURL(L, -1);
        ASSERT_NE((void*)0, url);
        EXPECT_EQ(dmHashString64(names[i]), url->m_Socket);
        EXPECT_EQ(dmHashString64(owner), url->m_Path);
        EXPECT_EQ(dmHashString64("gui"), url->m_Fragment);
        lua_pop(L, 1);
    }

    dmResource::Release(m_Factory, resource);
}

// Tests the animation done message/callback
TEST_F(GuiTest, GuiFlipbookAnim)
{
    dmhash_t go_id = dmHashString64("/go");
    dmhash_t gui_comp_id = dmHashString64("gui");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_flipbook_anim.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    dmMessage::URL msg_url;
    dmMessage::ResetURL(&msg_url);
    msg_url.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    msg_url.m_Path = go_id;
    msg_url.m_Fragment = gui_comp_id;

    m_UpdateContext.m_DT = 1.0f;

    bool tests_done = false;
    WaitForTestsDone(100, true, &tests_done);

    if (!tests_done)
    {
        dmLogError("The playback didn't finish");
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Tests the different types of textures (atlas, texture, dynamic)
// This test makes sure that we can use the correct resource pointers.
TEST_F(GuiTest, TextureResources)
{
    dmhash_t go_id = dmHashString64("/go");

    dmGameSystem::TextureSetResource* valid_atlas = 0;
    dmGameSystem::TextureResource* valid_texture = 0;

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/gui/atlas_valid.a.texturesetc", (void**) &valid_atlas));
    ASSERT_TRUE(valid_atlas != 0x0);

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/gui/texture_valid_png.texturec", (void**) &valid_texture));
    ASSERT_TRUE(valid_atlas != 0x0);

    dmGraphics::HTexture valid_atlas_th = valid_atlas->m_Texture->m_Texture;
    dmGraphics::HTexture valid_texture_th = valid_texture->m_Texture;

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/texture_resources_texture_resources.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    dmResource::Release(m_Factory, valid_atlas);
    dmResource::Release(m_Factory, valid_texture);

    // Update + render the GO - this is needed to trigger the creation of the dynamic texture
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_BACK_TO_FRONT);

    uint32_t component_type_index        = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("guic"));
    dmGameSystem::GuiWorld* gui_world    = (dmGameSystem::GuiWorld*) dmGameObject::GetWorld(m_Collection, component_type_index);
    dmGameSystem::GuiComponent* gui_comp = gui_world->m_Components[0];

    {
        // Box1 is using the "texture" entry, which should equate to a texture resource
        dmGui::HNode box1 = dmGui::GetNodeById(gui_comp->m_Scene, "box1");
        ASSERT_NE(0, box1);

        dmGui::NodeTextureType texture_type;
        dmGui::HTextureSource texture_source = dmGui::GetNodeTexture(gui_comp->m_Scene, box1, &texture_type);
        ASSERT_EQ(dmGui::NODE_TEXTURE_TYPE_TEXTURE, texture_type);

        dmGameSystem::TextureResource* texture_res = (dmGameSystem::TextureResource*) texture_source;
        ASSERT_EQ(texture_res, valid_texture);
        ASSERT_EQ(valid_texture_th, texture_res->m_Texture); // same texture

        ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, texture_res->m_Texture));
    }

    {
        // Box2 is using the "texture set" entry, which should equate to a texture set resource
        dmGui::HNode box2 = dmGui::GetNodeById(gui_comp->m_Scene, "box2");
        ASSERT_NE(0, box2);

        dmGui::NodeTextureType texture_type;
        dmGui::HTextureSource texture_source = dmGui::GetNodeTexture(gui_comp->m_Scene, box2, &texture_type);
        ASSERT_EQ(dmGui::NODE_TEXTURE_TYPE_TEXTURE_SET, texture_type);

        dmGameSystem::TextureSetResource* texture_set_res = (dmGameSystem::TextureSetResource*) texture_source;
        ASSERT_EQ(valid_atlas, texture_set_res);
        ASSERT_NE(valid_texture_th, texture_set_res->m_Texture->m_Texture); // NOT the same texture, we swap it out in the script

        ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, texture_set_res->m_Texture->m_Texture));
        ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, valid_atlas_th)); // Old texture has been removed
    }

    {
        // Box2 is using the "texture set" entry, which should equate to a texture set resource
        dmGui::HNode box3 = dmGui::GetNodeById(gui_comp->m_Scene, "box3");
        ASSERT_NE(0, box3);

        dmGui::NodeTextureType texture_type;
        dmGui::HTextureSource texture_source = dmGui::GetNodeTexture(gui_comp->m_Scene, box3, &texture_type);
        ASSERT_EQ(dmGui::NODE_TEXTURE_TYPE_TEXTURE, texture_type);

        dmGameSystem::TextureResource* texture_res = (dmGameSystem::TextureResource*) texture_source;
        ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, texture_res->m_Texture));
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, TextureSetterOverrideRefreshesAtlasState)
{
    dmGameSystem::TextureSetResource* expected_atlas = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/gui/texture_setter_override_b.a.texturesetc", (void**)&expected_atlas));
    ASSERT_NE((void*)0x0, expected_atlas);

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/texture_setter_override.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_BACK_TO_FRONT);

    uint32_t component_type_index        = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("guic"));
    dmGameSystem::GuiWorld* gui_world    = (dmGameSystem::GuiWorld*) dmGameObject::GetWorld(m_Collection, component_type_index);
    dmGameSystem::GuiComponent* gui_comp = gui_world->m_Components[0];

    dmGui::HNode box = dmGui::GetNodeById(gui_comp->m_Scene, "box");
    ASSERT_NE(0, box);

    dmGui::NodeTextureType texture_type;
    dmGui::HTextureSource texture_source = dmGui::GetNodeTexture(gui_comp->m_Scene, box, &texture_type);
    ASSERT_EQ(dmGui::NODE_TEXTURE_TYPE_TEXTURE_SET, texture_type);
    ASSERT_EQ((dmGui::HTextureSource) expected_atlas, texture_source);

    dmGui::TextureSetAnimDesc* anim_desc = dmGui::GetNodeTextureSet(gui_comp->m_Scene, box);
    ASSERT_NE((void*)0x0, anim_desc);
    dmGui::TextureSetFrame frame;
    ASSERT_NE((const float*)0, dmGui::GetNodeFlipbookAnimUV(gui_comp->m_Scene, box, &frame));
    ASSERT_EQ((const void*)expected_atlas, frame.m_TextureSet);
    ASSERT_EQ(64, anim_desc->m_State.m_OriginalTextureWidth);
    ASSERT_EQ(64, anim_desc->m_State.m_OriginalTextureHeight);

    Point3 size = dmGui::GetNodeSize(gui_comp->m_Scene, box);
    ASSERT_EQ(64.0f, size.getX());
    ASSERT_EQ(64.0f, size.getY());

    dmResource::Release(m_Factory, expected_atlas);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, TextureReloadRefreshesAtlasState)
{
    dmGameSystem::TextureSetResource* expected_atlas = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/gui/texture_setter_override_a.a.texturesetc", (void**)&expected_atlas));
    ASSERT_NE((void*)0x0, expected_atlas);

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/texture_reload_override.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    // The atlas swap happens from script update(), so step one more frame to
    // exercise the GUI scene refresh in UpdateScene().
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_BACK_TO_FRONT);

    uint32_t component_type_index        = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("guic"));
    dmGameSystem::GuiWorld* gui_world    = (dmGameSystem::GuiWorld*) dmGameObject::GetWorld(m_Collection, component_type_index);
    dmGameSystem::GuiComponent* gui_comp = gui_world->m_Components[0];

    dmGui::HNode box = dmGui::GetNodeById(gui_comp->m_Scene, "box");
    ASSERT_NE(0, box);

    dmGui::NodeTextureType texture_type;
    dmGui::HTextureSource texture_source = dmGui::GetNodeTexture(gui_comp->m_Scene, box, &texture_type);
    ASSERT_EQ(dmGui::NODE_TEXTURE_TYPE_TEXTURE_SET, texture_type);
    ASSERT_EQ((dmGui::HTextureSource) expected_atlas, texture_source);

    dmGui::TextureSetAnimDesc* anim_desc = dmGui::GetNodeTextureSet(gui_comp->m_Scene, box);
    ASSERT_NE((void*)0x0, anim_desc);
    dmGui::TextureSetFrame frame;
    ASSERT_NE((const float*)0, dmGui::GetNodeFlipbookAnimUV(gui_comp->m_Scene, box, &frame));
    ASSERT_EQ((const void*)expected_atlas, frame.m_TextureSet);
    ASSERT_EQ(64, anim_desc->m_State.m_OriginalTextureWidth);
    ASSERT_EQ(64, anim_desc->m_State.m_OriginalTextureHeight);

    Point3 size = dmGui::GetNodeSize(gui_comp->m_Scene, box);
    ASSERT_EQ(64.0f, size.getX());
    ASSERT_EQ(64.0f, size.getY());

    dmResource::Release(m_Factory, expected_atlas);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verifies that atlas resources assigned through gui.set(msg.url(), "textures", ...)
// can be replaced and then explicitly removed. This guards the component-owned
// resource references so script-side resource.release() can fully destroy the
// old and current runtime atlases.
TEST_F(GuiTest, GuiSetNilRemovesRuntimeTextureMapping)
{
    const char* atlas_a_path = "/gui/set_texture_nil_a.texturesetc";
    const char* atlas_b_path = "/gui/set_texture_nil_b.texturesetc";
    const dmhash_t atlas_a_hash = dmHashString64(atlas_a_path);
    const dmhash_t atlas_b_hash = dmHashString64(atlas_b_path);
    const dmhash_t texture_a_hash = dmHashString64("/gui/set_texture_nil_a.texturec");
    const dmhash_t texture_b_hash = dmHashString64("/gui/set_texture_nil_b.texturec");

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_set_texture_nil.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    uint32_t component_type_index        = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("guic"));
    dmGameSystem::GuiWorld* gui_world    = (dmGameSystem::GuiWorld*) dmGameObject::GetWorld(m_Collection, component_type_index);
    dmGameSystem::GuiComponent* gui_comp = gui_world->m_Components[0];
    dmGui::HNode box = dmGui::GetNodeById(gui_comp->m_Scene, "box");
    ASSERT_NE(0, box);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, atlas_a_hash));

    dmGameSystem::TextureSetResource* atlas_a = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, atlas_a_path, (void**)&atlas_a));
    ASSERT_NE((void*)0x0, atlas_a);
    ASSERT_EQ(3, dmResource::GetRefCount(m_Factory, atlas_a_hash));

    dmGui::NodeTextureType texture_type;
    dmGui::HTextureSource texture_source = dmGui::GetNodeTexture(gui_comp->m_Scene, box, &texture_type);
    ASSERT_EQ(dmGui::NODE_TEXTURE_TYPE_TEXTURE_SET, texture_type);
    ASSERT_EQ((dmGui::HTextureSource) atlas_a, texture_source);

    dmResource::Release(m_Factory, atlas_a);
    ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, atlas_a_hash));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, atlas_a_hash));
    ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, atlas_b_hash));

    dmGameSystem::TextureSetResource* atlas_b = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, atlas_b_path, (void**)&atlas_b));
    ASSERT_NE((void*)0x0, atlas_b);
    ASSERT_EQ(3, dmResource::GetRefCount(m_Factory, atlas_b_hash));

    texture_source = dmGui::GetNodeTexture(gui_comp->m_Scene, box, &texture_type);
    ASSERT_EQ(dmGui::NODE_TEXTURE_TYPE_TEXTURE_SET, texture_type);
    ASSERT_EQ((dmGui::HTextureSource) atlas_b, texture_source);

    dmResource::Release(m_Factory, atlas_b);
    ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, atlas_b_hash));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    lua_State* L = m_Scriptlibcontext.m_LuaState;
    lua_getglobal(L, "gui_set_texture_nil_done");
    bool done = lua_toboolean(L, -1);
    lua_pop(L, 1);
    ASSERT_TRUE(done);

    ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, atlas_a_hash));
    ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, atlas_b_hash));
    ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, texture_a_hash));
    ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, texture_b_hash));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, AsyncTextureAutoSize)
{
    dmGraphics::HContext null_context = m_GraphicsContext;
    dmGraphics::TestSetAsyncTextureLoad(null_context, true);

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/async_texture_auto_size.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(UpdateAndWaitUntilDone(m_Scriptlibcontext, m_Collection, &m_UpdateContext, false, "tests_done"));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Tests creating and deleting dynamic textures
TEST_F(GuiTest, MaxDynamictextures)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_max_dynamic_textures.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    uint32_t component_type_index        = dmGameObject::GetComponentTypeIndex(m_Collection, dmHashString64("guic"));
    dmGameSystem::GuiWorld* gui_world    = (dmGameSystem::GuiWorld*) dmGameObject::GetWorld(m_Collection, component_type_index);
    dmGameSystem::GuiComponent* gui_comp = gui_world->m_Components[0];

    dmGui::HScene scene = gui_comp->m_Scene;

    ASSERT_EQ(32, dmGui::TestGetDynamicTextureCapacity(scene));
    ASSERT_EQ(0, dmGui::TestGetDynamicTextureCount(scene));

    // Test 1: create textures
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    ASSERT_EQ(32, dmGui::TestGetDynamicTextureCount(scene));

    // Test 2: delete textures
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // Trigger a render to finalize deletion of the textures
    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_BACK_TO_FRONT);

    ASSERT_EQ(0, dmGui::TestGetDynamicTextureCount(scene));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}


// Test setting gui font
TEST_F(GuiResourceTest, ScriptSetFonts)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/goscript.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    void* font1 = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/valid_font.fontc", (void**) &font1));
    ASSERT_TRUE(font1 != 0x0);

    void* font2 = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/glyph_bank_test_1.fontc", (void**) &font2));
    ASSERT_TRUE(font2 != 0x0);

    for (int i = 0; i < 3; ++i)
    {
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_BACK_TO_FRONT);
    }

    dmResource::Release(m_Factory, font1);
    dmResource::Release(m_Factory, font2);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// TrueType resources retain their source font for runtime glyph generation.
TEST_F(FontTest, TrueTypeFontsUseRuntimeGeneration)
{
    const char path_font_1[] = "/font/glyph_bank_test_1.fontc";
    const char path_font_2[] = "/font/glyph_bank_test_2.fontc";

    dmGameSystem::FontResource* font_1;
    dmGameSystem::FontResource* font_2;

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_font_1, (void**) &font_1));
    ASSERT_NE((void*)0, font_1);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_font_2, (void**) &font_2));
    ASSERT_NE((void*)0, font_2);

    dmRender::HFontMap font_map_1 = dmGameSystem::ResFontGetHandle(font_1);
    ASSERT_NE((void*)0, font_map_1);
    dmRender::HFontMap font_map_2 = dmGameSystem::ResFontGetHandle(font_2);
    ASSERT_NE((void*)0, font_map_2);

    // Font effects differ in render parameters; both TTF resources retain the
    // source font and generate their SDF glyph data on demand.
    ASSERT_TRUE(font_1->m_IsDynamic);
    ASSERT_TRUE(font_2->m_IsDynamic);

    dmResource::Release(m_Factory, font_1);
    dmResource::Release(m_Factory, font_2);
}

// Static banks keep independent bitmap and layout metrics across effect settings.
TEST_F(FontTest, GlyphBankTest)
{
    const char path_font_1[] = "/font/static_glyph_bank_test_1.fontc";
    const char path_font_2[] = "/font/static_glyph_bank_test_2.fontc";

    dmGameSystem::FontResource* font_1;
    dmGameSystem::FontResource* font_2;

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_font_1, (void**) &font_1));
    ASSERT_NE((void*)0, font_1);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_font_2, (void**) &font_2));
    ASSERT_NE((void*)0, font_2);

    dmRender::HFontMap font_map_1 = dmGameSystem::ResFontGetHandle(font_1);
    ASSERT_NE((void*)0, font_map_1);
    dmRender::HFontMap font_map_2 = dmGameSystem::ResFontGetHandle(font_2);
    ASSERT_NE((void*)0, font_map_2);

    HFontCollection font_collection1 = dmRender::GetFontCollection(font_map_1);
    HFontCollection font_collection2 = dmRender::GetFontCollection(font_map_2);
    HFont hfont_1 = FontCollectionGetFont(font_collection1, 0);
    HFont hfont_2 = FontCollectionGetFont(font_collection2, 0);

    FontResult r;
    FontGlyph* glyph_1 = 0;
    r = GetGlyph(font_map_1, hfont_1, 'A', &glyph_1);
    ASSERT_EQ(FONT_RESULT_OK, r);
    ASSERT_NE((FontGlyph*)0, glyph_1);

    FontGlyph* glyph_2 = 0;
    r = GetGlyph(font_map_2, hfont_2, 'A', &glyph_2);
    ASSERT_EQ(FONT_RESULT_OK, r);
    ASSERT_NE((FontGlyph*)0, glyph_2);

    ASSERT_NE(glyph_1->m_Bitmap.m_Data, glyph_2->m_Bitmap.m_Data);

    dmGameSystem::TTFResource* ttf_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/valid.ttf", (void**)&ttf_resource));
    HFont ttf = dmGameSystem::GetFont(ttf_resource);
    FontGlyphOptions options;
    FontGlyph native_glyph;
    ASSERT_EQ(FONT_RESULT_OK, FontGetGlyphByIndex(ttf, FontGetGlyphIndex(ttf, 'A'), &options, &native_glyph));
    dmRender::HFontMap font_maps[] = { font_map_1, font_map_2 };
    HFont fonts[] = { hfont_1, hfont_2 };
    for (uint32_t i = 0; i < 2; ++i)
    {
        FontGlyph layout_glyph;
        ASSERT_EQ(FONT_RESULT_OK, FontGetGlyphByIndex(fonts[i], FontGetGlyphIndex(fonts[i], 'A'), &options, &layout_glyph));
        float scale = FontGetScaleFromSize(ttf, dmRender::GetFontMapSize(font_maps[i]));
        ASSERT_NEAR(native_glyph.m_Width * scale, layout_glyph.m_Width, 0.001f);
        ASSERT_NEAR(native_glyph.m_LeftBearing * scale, layout_glyph.m_LeftBearing, 0.001f);
        ASSERT_FALSE(dmRender::GetFontMapMonospaced(font_maps[i]));
        ASSERT_EQ(0u, dmRender::GetFontMapPadding(font_maps[i]));
    }
    dmResource::Release(m_Factory, ttf_resource);

    dmResource::Release(m_Factory, font_1);
    dmResource::Release(m_Factory, font_2);
}

TEST_F(FontTest, GlyphBankRecreateKeepsFontHandle)
{
    dmGameSystem::FontResource* font_1;
    dmGameSystem::FontResource* font_2;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/static_glyph_bank_test_1.fontc", (void**)&font_1));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/static_glyph_bank_test_2.fontc", (void**)&font_2));
    ASSERT_NE((dmGameSystem::GlyphBankResource*)0, font_1->m_GlyphBankResource);
    ASSERT_NE((dmGameSystem::GlyphBankResource*)0, font_2->m_GlyphBankResource);

    HFont    hfont_1 = dmGameSystem::GetFont(font_1->m_GlyphBankResource);
    HFont    hfont_2 = dmGameSystem::GetFont(font_2->m_GlyphBankResource);
    uint32_t glyph_index_1 = FontGetGlyphIndex(hfont_1, 'A');
    uint32_t glyph_index_2 = FontGetGlyphIndex(hfont_2, 'A');
    ASSERT_NE(0U, glyph_index_1);
    ASSERT_NE(0U, glyph_index_2);

    FontGlyphOptions options = {};
    options.m_GenerateImage = true;
    FontGlyph original_glyph;
    FontGlyph replacement_glyph;
    ASSERT_EQ(FONT_RESULT_OK, FontGetGlyphByIndex(hfont_1, glyph_index_1, &options, &original_glyph));
    ASSERT_EQ(FONT_RESULT_OK, FontGetGlyphByIndex(hfont_2, glyph_index_2, &options, &replacement_glyph));

    const char* replacement_path = font_2->m_DDF->m_GlyphBank;
    char        replacement_host_path[256];
    dmTestUtil::MakeHostPathf(replacement_host_path, sizeof(replacement_host_path), "build/src/gamesys/test/%s%s", GetContentFolder(), replacement_path);
    uint32_t replacement_size = 0;
    uint8_t* replacement_data = dmTestUtil::ReadFile(replacement_host_path, &replacement_size);
    ASSERT_NE((uint8_t*)0, replacement_data);

    const char*         target_path = font_1->m_DDF->m_GlyphBank;
    HResourceDescriptor descriptor = dmResource::FindByHash(m_Factory, dmHashString64(target_path));
    ASSERT_NE((HResourceDescriptor)0, descriptor);
    HResourceType resource_type;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetTypeFromExtension(m_Factory, "glyph_bankc", &resource_type));

    dmResource::ResourceRecreateParams params = {};
    params.m_Factory = m_Factory;
    params.m_Type = resource_type;
    params.m_FilenameHash = dmHashString64(target_path);
    params.m_Filename = target_path;
    params.m_Buffer = replacement_data;
    params.m_BufferSize = replacement_size;
    params.m_FileSize = replacement_size;
    params.m_Resource = descriptor;
    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResGlyphBankRecreate(&params));
    AlignedFree(replacement_data);

    FontGlyph recreated_glyph;
    ASSERT_EQ(FONT_RESULT_OK, FontGetGlyphByIndex(hfont_1, FontGetGlyphIndex(hfont_1, 'A'), &options, &recreated_glyph));
    ASSERT_NE(original_glyph.m_Bitmap.m_Data, recreated_glyph.m_Bitmap.m_Data);
    ASSERT_EQ(replacement_glyph.m_Bitmap.m_DataSize, recreated_glyph.m_Bitmap.m_DataSize);
    ASSERT_EQ(0, memcmp(replacement_glyph.m_Bitmap.m_Data, recreated_glyph.m_Bitmap.m_Data, recreated_glyph.m_Bitmap.m_DataSize));

    dmResource::Release(m_Factory, font_1);
    dmResource::Release(m_Factory, font_2);
}

class FontScriptTest : public ScriptBaseTest
{
public:
    FontScriptTest() { SetContentFolder("font"); }
};

// Verifies Lua whitespace metrics for glyph banks and runtime fonts on either layout backend (#13375).
TEST_F(FontScriptTest, ScriptGetTextMetricsWhitespace)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/font/text_metrics_whitespace.goc", dmHashString64("/text_metrics_whitespace"));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    lua_getglobal(m_Scriptlibcontext.m_LuaState, "text_metrics_whitespace_passed");
    EXPECT_TRUE(lua_toboolean(m_Scriptlibcontext.m_LuaState, -1));
    lua_pop(m_Scriptlibcontext.m_LuaState, 1);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verifies Lua wrapped metrics measure overflowing words and fitting text on either layout backend (#13387).
TEST_F(FontScriptTest, ScriptGetTextMetricsWrapped)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/font/text_metrics_whitespace.goc", dmHashString64("/text_metrics_wrapped"));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    lua_getglobal(m_Scriptlibcontext.m_LuaState, "text_metrics_wrapped_passed");
    EXPECT_TRUE(lua_toboolean(m_Scriptlibcontext.m_LuaState, -1));
    lua_pop(m_Scriptlibcontext.m_LuaState, 1);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(FontTest, DynamicGlyph)
{
    const char path_font[] = "/font/dyn_glyph_bank_test_1.fontc";
    dmGameSystem::FontResource* font;

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_font, (void**) &font));
    ASSERT_NE((void*)0, font);

    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
    HFontCollection font_collection = dmRender::GetFontCollection(font_map);
    HFont hfont = FontCollectionGetFont(font_collection, 0);

    uint32_t codepoint = 'A';

    // Triggers a cache miss
    {
        FontGlyph* glyph = 0;
        FontResult r = GetGlyph(font_map, hfont, codepoint, &glyph);
        ASSERT_EQ(FONT_RESULT_OK, r); // glyph fallback returns OK, but cannot create a sdf bitmap from a ttf font via this api
        ASSERT_NE((FontGlyph*)0, glyph);
        ASSERT_EQ(codepoint, glyph->m_Codepoint);
        ASSERT_EQ(36U, glyph->m_GlyphIndex);
    }

    // Add a new glyph
    const char* data = "Test Image Data";
    {
        FontGlyph* glyph = new FontGlyph;
        memset(glyph, 0, sizeof(*glyph));

        glyph->m_Codepoint = codepoint;
        glyph->m_GlyphIndex = FontGetGlyphIndex(hfont, codepoint);
        glyph->m_Width = 1;
        glyph->m_Height = 2;
        glyph->m_Advance = 3;
        glyph->m_LeftBearing = 4;
        glyph->m_Ascent = 5;
        glyph->m_Descent = 6;
        glyph->m_Bitmap.m_Width = 10;
        glyph->m_Bitmap.m_Height = 11;
        glyph->m_Bitmap.m_Channels = 12;
        glyph->m_Bitmap.m_Flags = 0;
        glyph->m_Bitmap.m_Data = (uint8_t*)strdup(data);;

        dmResource::Result r = dmGameSystem::ResFontAddGlyph(font, 0, glyph);
        ASSERT_EQ(dmResource::RESULT_OK, r);
    }

    {
        FontGlyph* glyph = 0;
        FontResult r = GetGlyph(font_map, hfont, codepoint, &glyph);
        ASSERT_EQ(FONT_RESULT_OK, r);
        ASSERT_NE((FontGlyph*)0, glyph);
        ASSERT_EQ(codepoint, glyph->m_Codepoint);
        ASSERT_EQ(36U, glyph->m_GlyphIndex);

        ASSERT_EQ(1U, glyph->m_Width);
        ASSERT_EQ(2U, glyph->m_Height);
        ASSERT_EQ(3U, glyph->m_Advance);
        ASSERT_EQ(4U, glyph->m_LeftBearing);
        ASSERT_EQ(5U, glyph->m_Ascent);
        ASSERT_EQ(6U, glyph->m_Descent);

        ASSERT_EQ(10U, glyph->m_Bitmap.m_Width);
        ASSERT_EQ(11U, glyph->m_Bitmap.m_Height);
        ASSERT_EQ(12U, glyph->m_Bitmap.m_Channels);
        ASSERT_EQ(0U, (uint32_t)glyph->m_Bitmap.m_Flags);
        ASSERT_STREQ(data, (const char*)glyph->m_Bitmap.m_Data);
    }

    dmResource::Release(m_Factory, font);
}

struct DynamicFontJobCallbackState
{
    uint32_t                    m_CallbackCount;
    int                         m_Result;
    char                        m_ErrMsg[128];
    dmResource::HFactory        m_Factory;
    const char*                 m_Path;
    uint32_t                    m_ReloadCount;
    dmResource::Result          m_ReloadResult;
};

static void DynamicFontJobCallback(void* ctx, int result, const char* errmsg)
{
    DynamicFontJobCallbackState* state = (DynamicFontJobCallbackState*)ctx;
    state->m_CallbackCount++;
    state->m_Result = result;
    dmStrlCpy(state->m_ErrMsg, errmsg ? errmsg : "", sizeof(state->m_ErrMsg));
}

static void DynamicFontJobReloadCallback(void* ctx, int result, const char* errmsg)
{
    DynamicFontJobCallback(ctx, result, errmsg);

    DynamicFontJobCallbackState* state = (DynamicFontJobCallbackState*)ctx;
    if (state->m_ReloadCount == 0)
    {
        state->m_ReloadCount++;
        state->m_ReloadResult = dmResource::ReloadResource(state->m_Factory, state->m_Path, 0);
    }
}

static bool WaitForDynamicFontJobCallbacks(HJobContext job_context, DynamicFontJobCallbackState* state, uint32_t callback_count)
{
    uint64_t stop_time = dmTime::GetMonotonicTime() + 500000;
    while (state->m_CallbackCount < callback_count && dmTime::GetMonotonicTime() < stop_time)
    {
        JobSystemUpdate(job_context, 0);
        dmTime::Sleep(1000);
    }
    return state->m_CallbackCount >= callback_count;
}

static int32_t FontLoadUnrelatedProcess(HJobContext, HJob, void*, void*)
{
    return 0;
}

static void FontLoadUnrelatedCallback(HJobContext, HJob, JobSystemStatus, void* context, void*, int32_t)
{
    ++*(uint32_t*)context;
}

static dmResource::Result FontLoadPreload(const dmResource::ResourcePreloadParams* params)
{
    PreloadedFont* resource = new PreloadedFont;
    dmResource::Result result = dmResource::Get(params->m_Factory, "/font/dyn_negative_ascent.fontc", (void**)&resource->m_Font);
    if (result != dmResource::RESULT_OK)
    {
        delete resource;
        return result;
    }
    *params->m_PreloadData = resource;
    return dmResource::RESULT_OK;
}

static dmResource::Result FontLoadCreate(const dmResource::ResourceCreateParams* params)
{
    dmResource::SetResource(params->m_Resource, params->m_PreloadData);
    return dmResource::RESULT_OK;
}

static dmResource::Result FontLoadDestroy(const dmResource::ResourceDestroyParams* params)
{
    PreloadedFont* resource = (PreloadedFont*)dmResource::GetResource(params->m_Resource);
    dmResource::Release(params->m_Factory, resource->m_Font);
    delete resource;
    return dmResource::RESULT_OK;
}

// A Preload callback occupying the only job worker can synchronously load and prewarm a font.
TEST_F(FontTest, SynchronousPrewarmFromPreloadJob)
{
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RegisterType(m_Factory, "preloadfont", 0, FontLoadPreload, FontLoadCreate, 0, FontLoadDestroy, 0));
    const char data = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::AddFile(m_Factory, "/test.preloadfont", sizeof(data), &data));
    dmResource::HPreloader preloader = dmResource::NewPreloader(m_Factory, "/test.preloadfont");
    uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    dmResource::Result result = dmResource::RESULT_PENDING;
    while (result == dmResource::RESULT_PENDING && dmTime::GetMonotonicTime() < deadline)
        result = dmResource::UpdatePreloader(preloader, 0, 0, 1000);
    ASSERT_EQ(dmResource::RESULT_OK, result);
    PreloadedFont* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/test.preloadfont", (void**)&resource));
    ASSERT_TRUE(resource->m_Font->m_PrewarmDone);
    ASSERT_TRUE(resource->m_Font->m_PendingJobs.Empty());
    dmResource::DeletePreloader(preloader);
    dmResource::Release(m_Factory, resource);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RemoveFile(m_Factory, "/test.preloadfont"));
}

// Loading and prewarming a dynamic font completes without dispatching unrelated shared callbacks.
TEST_F(FontTest, SynchronousPrewarmLeavesSharedCallbacksToOwner)
{
    uint32_t callbacks = 0;
    Job job = {};
    job.m_Process = FontLoadUnrelatedProcess;
    job.m_Callback = FontLoadUnrelatedCallback;
    job.m_Context = &callbacks;
    JobSystemPushJob(m_JobContext, JobSystemCreateJob(m_JobContext, &job));

    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_negative_ascent.fontc", (void**)&font));
    ASSERT_EQ(0u, callbacks);
    ASSERT_TRUE(font->m_PrewarmDone);
    ASSERT_EQ((dmGameSystem::FontJobResourceInfo*)0, font->m_PrewarmJob);
    ASSERT_TRUE(font->m_PendingJobs.Empty());
    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
    HFont hfont = FontCollectionGetFont(dmRender::GetFontCollection(font_map), 0);
    for (uint32_t codepoint = '!'; codepoint <= '~'; ++codepoint)
    {
        FontGlyph* glyph = 0;
        ASSERT_EQ(FONT_RESULT_OK, GetGlyph(font_map, hfont, codepoint, &glyph));
        ASSERT_NE((FontGlyph*)0, glyph);
    }
    ASSERT_TRUE(font->m_PendingJobs.Empty());
    dmResource::Release(m_Factory, font);

    uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    while (!callbacks && dmTime::GetMonotonicTime() < deadline)
        JobSystemUpdate(m_JobContext, 0);
    ASSERT_EQ(1u, callbacks);
}

// Asynchronous preloading consumes font results through PostCreate without any shared job-system updates.
TEST_F(FontTest, AsyncPrewarmCompletesThroughResourceUpdates)
{
    dmResource::HPreloader preloader = dmResource::NewPreloader(m_Factory, "/font/dyn_negative_ascent.fontc");
    uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    dmResource::Result result = dmResource::RESULT_PENDING;
    while (result == dmResource::RESULT_PENDING && dmTime::GetMonotonicTime() < deadline)
        result = dmResource::UpdatePreloader(preloader, 0, 0, 1000);
    ASSERT_EQ(dmResource::RESULT_OK, result);
    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_negative_ascent.fontc", (void**)&font));
    ASSERT_TRUE(font->m_PrewarmDone);
    ASSERT_TRUE(font->m_PendingJobs.Empty());
    dmResource::Release(m_Factory, font);
    dmResource::DeletePreloader(preloader);
}

// Reloading before PostCreate replaces the pending batch without making the load depend on shared callbacks.
TEST_F(FontTest, ReloadDuringPrewarmKeepsResourceOwnedCompletion)
{
    const char* path = "/font/dyn_negative_ascent.fontc";
    dmResource::HPreloader preloader = dmResource::NewPreloader(m_Factory, path);
    uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    ResourceDescriptor* descriptor = 0;
    while (!descriptor && dmTime::GetMonotonicTime() < deadline)
    {
        dmResource::UpdatePreloader(preloader, 0, 0, 0);
        descriptor = dmResource::FindByHash(m_Factory, dmHashString64(path));
    }
    ASSERT_NE((ResourceDescriptor*)0, descriptor);
    dmGameSystem::FontResource* font = (dmGameSystem::FontResource*)dmResource::GetResource(descriptor);
    ASSERT_NE((dmGameSystem::FontJobResourceInfo*)0, font->m_PrewarmJob);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, path, 0));
    ASSERT_NE((dmGameSystem::FontJobResourceInfo*)0, font->m_PrewarmJob);

    dmResource::Result result = dmResource::RESULT_PENDING;
    while (result == dmResource::RESULT_PENDING && dmTime::GetMonotonicTime() < deadline)
        result = dmResource::UpdatePreloader(preloader, 0, 0, 1000);
    ASSERT_EQ(dmResource::RESULT_OK, result);
    ASSERT_TRUE(font->m_PrewarmDone);
    ASSERT_TRUE(font->m_PendingJobs.Empty());
    dmResource::DeletePreloader(preloader);
}

// Adding characters before the first PostCreate must retain resource-owned completion even without an old batch.
TEST_F(FontTest, RecreateAddsPrewarmBeforePostCreate)
{
    const char* path = "/font/dyn_negative_ascent_empty.fontc";
    dmResource::HPreloader preloader = dmResource::NewPreloader(m_Factory, path);
    uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    ResourceDescriptor* descriptor = 0;
    while (!descriptor && dmTime::GetMonotonicTime() < deadline)
    {
        dmResource::UpdatePreloader(preloader, 0, 0, 0);
        descriptor = dmResource::FindByHash(m_Factory, dmHashString64(path));
    }
    ASSERT_NE((ResourceDescriptor*)0, descriptor);
    dmGameSystem::FontResource* font = (dmGameSystem::FontResource*)dmResource::GetResource(descriptor);
    ASSERT_TRUE(font->m_PrewarmDone);
    ASSERT_EQ((dmGameSystem::FontJobResourceInfo*)0, font->m_PrewarmJob);

    dmRenderDDF::FontMap replacement = *font->m_DDF;
    replacement.m_Characters = "A";
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&replacement, dmRenderDDF::FontMap::m_DDFDescriptor, buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
    ASSERT_FALSE(font->m_PrewarmDone);
    ASSERT_NE((dmGameSystem::FontJobResourceInfo*)0, font->m_PrewarmJob);

    dmResource::Result result = dmResource::RESULT_PENDING;
    while (result == dmResource::RESULT_PENDING && dmTime::GetMonotonicTime() < deadline)
        result = dmResource::UpdatePreloader(preloader, 0, 0, 1000);
    ASSERT_EQ(dmResource::RESULT_OK, result);
    ASSERT_TRUE(font->m_PrewarmDone);
    ASSERT_TRUE(font->m_PendingJobs.Empty());
    HFont hfont = FontCollectionGetFont(dmGameSystem::ResFontGetFontCollection(font), 0);
    FontGlyph* glyph = 0;
    ASSERT_EQ(FONT_RESULT_OK, GetGlyph(dmGameSystem::ResFontGetHandle(font), hfont, 'A', &glyph));
    ASSERT_NE((FontGlyph*)0, glyph);
    ASSERT_GT(glyph->m_Bitmap.m_Height, 0u);

    // Once PostCreate has finished, recreation uses the normal runtime job callbacks.
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
    ASSERT_EQ((dmGameSystem::FontJobResourceInfo*)0, font->m_PrewarmJob);
    while (!font->m_PrewarmDone && dmTime::GetMonotonicTime() < deadline)
        JobSystemUpdate(m_JobContext, 0);
    ASSERT_TRUE(font->m_PrewarmDone);
    ASSERT_TRUE(font->m_PendingJobs.Empty());
    dmResource::DeletePreloader(preloader);
}

// An empty font still finishes PostCreate, so later recreation must use runtime callbacks for new characters.
TEST_F(FontTest, RecreateAddsPrewarmAfterEmptyPostCreate)
{
    const char* path = "/font/dyn_negative_ascent_empty.fontc";
    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&font));
    ASSERT_TRUE(font->m_PrewarmDone);

    dmRenderDDF::FontMap replacement = *font->m_DDF;
    replacement.m_Characters = "A";
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&replacement, dmRenderDDF::FontMap::m_DDFDescriptor, buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
    ASSERT_FALSE(font->m_PrewarmDone);
    ASSERT_EQ((dmGameSystem::FontJobResourceInfo*)0, font->m_PrewarmJob);
    uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    while (!font->m_PrewarmDone && dmTime::GetMonotonicTime() < deadline)
        JobSystemUpdate(m_JobContext, 0);
    ASSERT_TRUE(font->m_PrewarmDone);
    ASSERT_TRUE(font->m_PendingJobs.Empty());
    HFont hfont = FontCollectionGetFont(dmGameSystem::ResFontGetFontCollection(font), 0);
    FontGlyph* glyph = 0;
    ASSERT_EQ(FONT_RESULT_OK, GetGlyph(dmGameSystem::ResFontGetHandle(font), hfont, 'A', &glyph));
    ASSERT_NE((FontGlyph*)0, glyph);
    ASSERT_GT(glyph->m_Bitmap.m_Height, 0u);
    dmResource::Release(m_Factory, font);
}

static bool FinishPendingFontJobs(dmGameSystem::FontResource* font, HJobContext jobs)
{
    const uint64_t deadline = dmTime::GetMonotonicTime() + 5000000;
    bool deadline_reached = false;
    while (!font->m_PendingJobs.Empty() && !deadline_reached)
    {
        // Dispatch queued completions even if the test thread resumes after the deadline.
        deadline_reached = dmTime::GetMonotonicTime() >= deadline;
        JobSystemUpdate(jobs, 0);
    }

    return font->m_PendingJobs.Empty();
}

static void CheckRecreatedFontGeneratesGlyph(dmGameSystem::FontResource* font, HJobContext jobs)
{
    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
    ASSERT_TRUE(font->m_IsDynamic);
    ASSERT_EQ((void*)font, dmRender::GetFontMapUserData(font_map));

    HFont hfont = FontCollectionGetFont(dmRender::GetFontCollection(font_map), 0);
    FontGlyph* glyph = 0;
    ASSERT_EQ(FONT_RESULT_OK, GetGlyph(font_map, hfont, 'A', &glyph));
    ASSERT_EQ(1u, font->m_PendingJobs.Size());

    ASSERT_TRUE(FinishPendingFontJobs(font, jobs));
    ASSERT_EQ(FONT_RESULT_OK, GetGlyph(font_map, hfont, 'A', &glyph));
    ASSERT_NE((FontGlyph*)0, glyph);
    ASSERT_GT(glyph->m_Bitmap.m_DataSize, 0u);
}

// Replacing a dynamic font with its own bytes must generate an uncached glyph on the live resource.
TEST_F(FontTest, RecreatedDynamicFontGeneratesMissingGlyph)
{
    const char* path = "/font/dyn_negative_ascent_empty.fontc";
    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&font));

    void* bytes = 0;
    uint32_t size = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, path, &bytes, &size));
    dmResource::Result result = dmResource::SetResource(m_Factory, dmHashString64(path), bytes, size);
    free(bytes);
    ASSERT_EQ(dmResource::RESULT_OK, result);
    CheckRecreatedFontGeneratesGlyph(font, m_JobContext);
    dmResource::Release(m_Factory, font);
}

// A static replacement adopts its baked mode, and reloading the original dynamic font restores glyph generation.
TEST_F(FontTest, RecreateSwitchesBetweenStaticAndDynamicFonts)
{
    const char* path = "/font/dyn_negative_ascent_empty.fontc";
    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&font));

    void* bytes = 0;
    uint32_t size = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, "/font/static_glyph_bank_test_1.fontc", &bytes, &size));
    dmResource::Result result = dmResource::SetResource(m_Factory, dmHashString64(path), bytes, size);
    free(bytes);
    ASSERT_EQ(dmResource::RESULT_OK, result);
    ASSERT_FALSE(font->m_IsDynamic);
    ASSERT_EQ((void*)font, dmRender::GetFontMapUserData(dmGameSystem::ResFontGetHandle(font)));
    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
    HFont hfont = FontCollectionGetFont(dmRender::GetFontCollection(font_map), 0);
    FontGlyph* glyph = 0;
    ASSERT_EQ(FONT_RESULT_OK, GetGlyph(font_map, hfont, 'A', &glyph));
    ASSERT_NE((FontGlyph*)0, glyph);

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, path, 0));
    CheckRecreatedFontGeneratesGlyph(font, m_JobContext);
    dmResource::Release(m_Factory, font);
}

// Replacing a shared TTF must refresh every fallback and primary slot, even with glyph jobs in flight.
TEST_F(FontTest, ReloadSharedTrueTypeFace)
{
    const char* path = "/font/IBMPlexMono-Bold.ttf";
    const dmhash_t hash = dmHashString64(path);
    dmGameSystem::FontResource* fonts[3];
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_glyph_bank_test_1.fontc", (void**)&fonts[0]));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dynamic_vector.fontc", (void**)&fonts[1]));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_negative_ascent_empty.fontc", (void**)&fonts[2]));
    dmGameSystem::TTFResource* ttf = fonts[2]->m_TTFResource;
    HFont original = dmGameSystem::GetFont(ttf);
    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontAddFontByPath(m_Factory, fonts[0], path));
    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontAddFontByPathHash(m_Factory, fonts[1], hash));
    ASSERT_EQ(3u, dmResource::GetRefCount(m_Factory, hash));

    const uint32_t slots[] = { 1, 1, 0 };
    const uint64_t key = dmRender::MakeGlyphIndexKey(original, FontGetGlyphIndex(original, 'A'));
    HFontCollection collections[DM_ARRAY_SIZE(fonts)];
    uint32_t versions[DM_ARRAY_SIZE(fonts)], generations[DM_ARRAY_SIZE(fonts)];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(fonts); ++i)
    {
        collections[i] = dmGameSystem::ResFontGetFontCollection(fonts[i]);
        ASSERT_EQ(original, FontCollectionGetFont(collections[i], slots[i]));
        versions[i] = dmGameSystem::ResFontGetVersion(fonts[i]);
        generations[i] = dmGameSystem::ResFontGetMapGeneration(fonts[i]);
        FontGlyph* glyph = 0;
        ASSERT_EQ(FONT_RESULT_OK, GetGlyph(fonts[i]->m_FontMap, original, 'A', &glyph));
        ASSERT_NE((FontGlyph*)0, dmRender::TestGetCachedFontGlyph(fonts[i]->m_FontMap, key));
    }

    ASSERT_FALSE(fonts[0]->m_PendingJobs.Empty());

    // resource.set supplies only the hash and replacement bytes.
    void* bytes = 0;
    uint32_t size = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, "/font/valid.ttf", &bytes, &size));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, hash, bytes, size));
    free(bytes);
    HFont replacement = dmGameSystem::GetFont(ttf);
    ASSERT_NE(original, replacement);
    ASSERT_EQ(size, FontGetResourceSize(replacement));
    ASSERT_STREQ(path, FontGetPath(replacement));

    for (uint32_t i = 0; i < DM_ARRAY_SIZE(fonts); ++i)
    {
        ASSERT_TRUE(FinishPendingFontJobs(fonts[i], m_JobContext));
        ASSERT_EQ(collections[i], dmGameSystem::ResFontGetFontCollection(fonts[i]));
        ASSERT_EQ(replacement, FontCollectionGetFont(collections[i], slots[i]));
        ASSERT_EQ(hash, dmGameSystem::ResFontGetPathHashFromFont(fonts[i], replacement));
        ASSERT_GT(dmGameSystem::ResFontGetVersion(fonts[i]), versions[i]);
        ASSERT_GT(dmGameSystem::ResFontGetMapGeneration(fonts[i]), generations[i]);
        ASSERT_EQ((FontGlyph*)0, dmRender::TestGetCachedFontGlyph(fonts[i]->m_FontMap, key));
    }

    ASSERT_EQ(3u, dmResource::GetRefCount(m_Factory, hash));
    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontRemoveFont(m_Factory, fonts[0], hash));
    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontRemoveFont(m_Factory, fonts[1], hash));
    ASSERT_EQ(1u, dmResource::GetRefCount(m_Factory, hash));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(fonts); ++i)
    {
        dmResource::Release(m_Factory, fonts[i]);
    }

    ASSERT_EQ(0u, dmResource::GetRefCount(m_Factory, hash));
}

TEST_F(FontTest, DynamicFontPrewarmedGlyphsFitCacheRows)
{
    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_negative_ascent.fontc", (void**)&font));
    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
    HFont hfont = FontCollectionGetFont(dmRender::GetFontCollection(font_map), 0);
    dmRender::UpdateCacheTexture(font_map);

    bool used_next_row = false;
    for (uint32_t codepoint = '!'; codepoint <= '~'; ++codepoint)
    {
        FontGlyph* glyph = 0;
        ASSERT_EQ(FONT_RESULT_OK, GetGlyph(font_map, hfont, codepoint, &glyph));
        ASSERT_NE((FontGlyph*)0, glyph);
        if (codepoint == '_')
            ASSERT_EQ(-3.0f, glyph->m_Ascent);
        if (glyph->m_Bitmap.m_Height == 0)
            continue;

        int32_t offset_y = dmRender::TestGetFontCacheState(font_map).m_CacheCellMaxAscent - (int32_t)glyph->m_Ascent;
        ASSERT_GE(offset_y, 0);
        ASSERT_LE(offset_y + glyph->m_Bitmap.m_Height, dmRender::TestGetFontCacheState(font_map).m_CacheCellHeight);
        ASSERT_LE(glyph->m_Bitmap.m_Width, dmRender::TestGetFontCacheState(font_map).m_CacheCellWidth);
        uint64_t key = dmRender::MakeGlyphIndexKey(hfont, glyph->m_GlyphIndex);
        dmRender::CacheGlyph* cached = dmRender::AddGlyphToCache(font_map, 1, key, glyph, offset_y);
        ASSERT_NE((dmRender::CacheGlyph*)0, cached);
        used_next_row |= cached->m_Y > 0;
    }
    ASSERT_TRUE(used_next_row);
    dmResource::Release(m_Factory, font);
}

TEST_F(FontTest, DynamicFontFirstBitmapHasNegativeAscent)
{
    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_negative_ascent_empty.fontc", (void**)&font));
    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
    HFont hfont = FontCollectionGetFont(dmRender::GetFontCollection(font_map), 0);
    ASSERT_EQ(0u, dmRender::TestGetFontCacheState(font_map).m_GlyphCount);
    ASSERT_EQ(0, dmRender::TestGetFontCacheState(font_map).m_CacheCellHeight);
    ASSERT_EQ(0, dmRender::TestGetFontCacheState(font_map).m_CacheCellCount);
    ASSERT_FALSE(dmRender::TestGetFontCacheState(font_map).m_HasCache);

    // A space has layout metrics but no bitmap, so it must not establish the cache baseline.
    DynamicFontJobCallbackState space_callback_state = {};
    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontPrewarmText(font, " ", DynamicFontJobCallback, &space_callback_state));
    ASSERT_TRUE(WaitForDynamicFontJobCallbacks(m_JobContext, &space_callback_state, 1));
    ASSERT_EQ(1, space_callback_state.m_Result);
    FontGlyph* space = 0;
    ASSERT_EQ(FONT_RESULT_OK, GetGlyph(font_map, hfont, ' ', &space));
    ASSERT_NE((FontGlyph*)0, space);
    ASSERT_EQ(0, space->m_Bitmap.m_Height);
    ASSERT_EQ(0, dmRender::TestGetFontCacheState(font_map).m_CacheCellHeight);
    uint64_t space_key = dmRender::MakeGlyphIndexKey(hfont, space->m_GlyphIndex);
    ASSERT_EQ((dmRender::CacheGlyph*)0, dmRender::AddGlyphToCache(font_map, 0, space_key, space, 0));

    const char* texts[] = {"_", "I", "\xc3\x85"};
    const uint32_t codepoints[] = {'_', 'I', 0xc5};
    FontGlyph* glyphs[3];
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(texts); ++i)
    {
        DynamicFontJobCallbackState callback_state = {};
        ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontPrewarmText(font, texts[i], DynamicFontJobCallback, &callback_state));
        ASSERT_TRUE(WaitForDynamicFontJobCallbacks(m_JobContext, &callback_state, 1));
        ASSERT_EQ(1, callback_state.m_Result);
        ASSERT_EQ(FONT_RESULT_OK, GetGlyph(font_map, hfont, codepoints[i], &glyphs[i]));
        ASSERT_NE((FontGlyph*)0, glyphs[i]);
        if (i == 0)
        {
            ASSERT_EQ(-3.0f, glyphs[i]->m_Ascent);
            ASSERT_EQ(-3, dmRender::TestGetFontCacheState(font_map).m_CacheCellMaxAscent);
            ASSERT_EQ(19, dmRender::TestGetFontCacheState(font_map).m_CacheCellHeight);
        }

        dmRender::UpdateCacheTexture(font_map);
        // Raising the baseline for a new glyph must still leave room for earlier glyphs.
        for (uint32_t j = 0; j <= i; ++j)
        {
            FontGlyph* glyph = glyphs[j];
            int32_t offset_y = dmRender::TestGetFontCacheState(font_map).m_CacheCellMaxAscent - (int32_t)glyph->m_Ascent;
            ASSERT_GE(offset_y, 0);
            ASSERT_LE(offset_y + glyph->m_Bitmap.m_Height, dmRender::TestGetFontCacheState(font_map).m_CacheCellHeight);
            uint64_t key = dmRender::MakeGlyphIndexKey(hfont, glyph->m_GlyphIndex);
            ASSERT_NE((dmRender::CacheGlyph*)0, dmRender::AddGlyphToCache(font_map, i + 1, key, glyph, offset_y));
        }
    }
    dmResource::Release(m_Factory, font);
}

static int32_t ProcessBlockingFontJob(HJobContext job_context, HJob job, void* user_context, void* user_data)
{
    (void)job_context;
    (void)job;
    int32_atomic_t* started = (int32_atomic_t*)user_context;
    int32_atomic_t* allow_finish = (int32_atomic_t*)user_data;
    dmAtomicStore32(started, 1);

    uint64_t stop_time = dmTime::GetMonotonicTime() + 500000;
    while (!dmAtomicGet32(allow_finish) && dmTime::GetMonotonicTime() < stop_time)
    {
        dmTime::Sleep(1000);
    }
    return 1;
}

// A completed prewarm request must not use callback/self references from a new
// script instance that reused the destroyed instance's Lua context-table slot.
TEST_F(FontTest, PrewarmTextRejectsCallbackAfterScriptInstanceReuse)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_glyph_bank_test_1.fontc", (void**)&font));
    ASSERT_NE((void*)0, font);

    // Occupy the worker so both requests remain pending during instance reuse.
    // Without workers they already remain pending until JobSystemUpdate().
    int32_t blocker_started = 0;
    int32_t blocker_allow_finish = 0;
    Job blocker = {};
    blocker.m_Process = ProcessBlockingFontJob;
    blocker.m_Context = &blocker_started;
    blocker.m_Data = &blocker_allow_finish;

    if (dmThread::PlatformHasThreadSupport())
    {
        HJob blocker_job = JobSystemCreateJob(m_JobContext, &blocker);
        ASSERT_NE((HJob)0, blocker_job);
        ASSERT_EQ(JOBSYSTEM_RESULT_OK, JobSystemPushJob(m_JobContext, blocker_job));

        uint64_t blocker_stop_time = dmTime::GetMonotonicTime() + 500000;
        while (!dmAtomicGet32(&blocker_started) && dmTime::GetMonotonicTime() < blocker_stop_time)
        {
            dmTime::Sleep(1000);
        }
        ASSERT_EQ(1, dmAtomicGet32(&blocker_started));
    }

    // The first instance starts a prewarm request. Its Lua callback remembers
    // this instance's context-table reference plus callback/self indices.
    dmGameObject::HInstance first = Spawn(m_Factory, m_Collection, "/font/prewarm_callback_instance_reuse.goc", dmHashString64("/first"), 0,
                                          Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, first);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // Destroy the first instance before its prewarm job completes. The Lua
    // registry can now reuse its released context-table reference.
    dmGameObject::Delete(m_Collection, first, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    // The replacement instance deterministically reuses that registry slot and
    // creates another callback with the same table-local callback/self indices.
    // SetupCallback() alone cannot distinguish the old and new instances.
    dmGameObject::HInstance replacement = Spawn(m_Factory, m_Collection, "/font/prewarm_callback_instance_reuse.goc", dmHashString64("/replacement"), 0,
                                                Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, replacement);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    // Let the blocker and both font jobs finish, then dispatch their callbacks
    // on this thread through JobSystemUpdate().
    dmAtomicStore32(&blocker_allow_finish, 1);

    uint64_t stop_time = dmTime::GetMonotonicTime() + 500000;
    while (!font->m_PendingJobs.Empty() && dmTime::GetMonotonicTime() < stop_time)
    {
        JobSystemUpdate(m_JobContext, 0);
        dmTime::Sleep(1000);
    }

    // IsCallbackValid() must reject the stale callback by unique script id.
    // Without that check, the first completion resolves through the replacement
    // context table and invokes its callback, making this count two instead of one.
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    ASSERT_TRUE(font->m_PendingJobs.Empty());

    lua_getglobal(L, "prewarm_stale_callback_count");
    ASSERT_EQ(0, lua_tointeger(L, -1));
    lua_pop(L, 1);

    lua_getglobal(L, "prewarm_replacement_callback_count");
    ASSERT_EQ(1, lua_tointeger(L, -1));
    lua_pop(L, 1);

    dmResource::Release(m_Factory, font);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Face-only vector prewarming uses the curve reference size without allocating effect bitmaps.
TEST_F(FontTest, VectorFontPrewarmWithoutEffectsUsesCurveReferenceSize)
{
    const char path_font[] = "/font/dynamic_vector.fontc";
    dmGameSystem::FontResource* font = 0;
    DynamicFontJobCallbackState callback_state = {0, -1, {0}};

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_font, (void**) &font));
    ASSERT_NE((void*)0, font);

    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
    ASSERT_TRUE(dmRender::GetFontMapIsVector(font_map));
    ASSERT_EQ(16.0f, dmRender::GetFontMapSize(font_map));
    ASSERT_TRUE(font->m_PrewarmDone);
    HFontCollection font_collection = dmRender::GetFontCollection(font_map);
    HFont hfont = FontCollectionGetFont(font_collection, 0);
    uint64_t prewarm_key = dmRender::MakeGlyphIndexKey(hfont, FontGetGlyphIndex(hfont, 'P'));
    FontGlyph* prewarmed_glyph = dmRender::TestGetCachedFontGlyph(font_map, prewarm_key);
    ASSERT_NE((FontGlyph*)0, prewarmed_glyph);
    ASSERT_GT(prewarmed_glyph->m_Outline.m_CommandCount, 0u);
    ASSERT_EQ((const uint8_t*)0, prewarmed_glyph->m_Bitmap.m_Data);

    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontPrewarmText(font, "Curve only", DynamicFontJobCallback, &callback_state));
    ASSERT_EQ(16.0f, dmRender::GetFontMapSize(font_map));
    ASSERT_TRUE(WaitForDynamicFontJobCallbacks(m_JobContext, &callback_state, 1));
    ASSERT_EQ(1, callback_state.m_Result);

    FontGlyph* glyph = 0;
    ASSERT_EQ(FONT_RESULT_OK, GetGlyph(font_map, hfont, 'C', &glyph));
    ASSERT_NE((FontGlyph*)0, glyph);
    ASSERT_GT(glyph->m_Outline.m_CommandCount, 0u);
    ASSERT_EQ((const uint8_t*)0, glyph->m_Bitmap.m_Data);

    dmResource::Release(m_Factory, font);
}

// Vector effect prewarming uses the bitmap size authored on the font resource.
TEST_F(FontTest, VectorFontBitmapPrewarmUsesFontResourceSize)
{
    const char path_font[] = "/font/dynamic_vector_outline.fontc";
    dmGameSystem::FontResource* font = 0;
    DynamicFontJobCallbackState callback_state = {0, -1, {0}};

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_font, (void**) &font));
    ASSERT_NE((void*)0, font);

    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
    ASSERT_TRUE(dmRender::GetFontMapIsVector(font_map));
    ASSERT_EQ(32.0f, dmRender::GetFontMapSize(font_map));
    ASSERT_TRUE(font->m_PrewarmDone);
    ASSERT_TRUE(dmRender::TestGetFontCacheState(font_map).m_VectorBitmapEffects);

    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontPrewarmText(font, "Bitmap outline", DynamicFontJobCallback, &callback_state));
    ASSERT_EQ(32.0f, dmRender::GetFontMapSize(font_map));
    ASSERT_TRUE(WaitForDynamicFontJobCallbacks(m_JobContext, &callback_state, 1));
    ASSERT_EQ(1, callback_state.m_Result);

    HFontCollection font_collection = dmRender::GetFontCollection(font_map);
    HFont hfont = FontCollectionGetFont(font_collection, 0);
    ASSERT_TRUE(font->m_PrewarmDone);
    uint64_t prewarm_key = dmRender::MakeGlyphIndexKey(hfont, FontGetGlyphIndex(hfont, 'P'));
    FontGlyph* prewarmed_glyph = dmRender::TestGetCachedFontGlyph(font_map, prewarm_key);
    ASSERT_NE((FontGlyph*)0, prewarmed_glyph);
    ASSERT_GT(prewarmed_glyph->m_Outline.m_CommandCount, 0u);
    ASSERT_NE((const uint8_t*)0, prewarmed_glyph->m_Bitmap.m_Data);
    FontGlyph* glyph = 0;
    ASSERT_EQ(FONT_RESULT_OK, GetGlyph(font_map, hfont, 'S', &glyph));
    ASSERT_NE((FontGlyph*)0, glyph);
    ASSERT_GT(glyph->m_Outline.m_CommandCount, 0u);
    ASSERT_NE((const uint8_t*)0, glyph->m_Bitmap.m_Data);

    dmResource::Release(m_Factory, font);
}

// Static vector effects render from baked bitmaps without loading the source font.
TEST_F(FontTest, StaticVectorEffectsUseBakedBitmapsWithoutSourceFont)
{
    const char* paths[] = { "/font/static_vector_outline.fontc", "/font/static_vector_shadow.fontc" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(paths); ++i)
    {
        dmGameSystem::FontResource* font = 0;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, paths[i], (void**)&font));
        ASSERT_FALSE(font->m_IsDynamic);
        ASSERT_EQ((dmGameSystem::TTFResource*)0, font->m_TTFResource);
        dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
        ASSERT_TRUE(dmRender::TestGetFontCacheState(font_map).m_VectorBitmapEffects);
        ASSERT_TRUE(dmRender::GetFontMapIsVector(font_map));

        HFont hfont = FontCollectionGetFont(dmRender::GetFontCollection(font_map), 0);
        FontGlyph* glyph = 0;
        ASSERT_EQ(FONT_RESULT_OK, GetGlyph(font_map, hfont, 'A', &glyph));
        ASSERT_GT(glyph->m_Vector.m_CurveCount, 0u);
        ASSERT_NE((const uint8_t*)0, glyph->m_Bitmap.m_Data);
        ASSERT_EQ(3u, glyph->m_Bitmap.m_Channels);
        const uint64_t key = dmRender::MakeGlyphIndexKey(hfont, FontGetGlyphIndex(hfont, 'A'));
        dmRender::CacheGlyph* cached = dmRender::AddGlyphToCache(font_map, 1, key, glyph, 0);
        ASSERT_NE((dmRender::CacheGlyph*)0, cached);
        ASSERT_TRUE(cached->m_VectorSdfCached);

        // The null backend records the exact last upload, including distinct
        // bitmap channels after glyph-bank decompression.
        dmGraphics::HTexture bitmap = dmRender::TestGetFontCacheState(font_map).m_VectorSdfTexture;
        ASSERT_EQ(dmGraphics::TEXTURE_FORMAT_RGB, dmGraphics::TestGetTextureFormat(m_GraphicsContext, bitmap));
        const uint8_t* pixels = (const uint8_t*)dmGraphics::TestGetTextureData(m_GraphicsContext, bitmap);
        uint32_t outline_pixels = 0;
        uint32_t shadow_pixels = 0;
        for (uint32_t p = 0; p < (uint32_t)glyph->m_Bitmap.m_Width * glyph->m_Bitmap.m_Height; ++p)
        {
            outline_pixels += pixels[p * 3 + 1] > pixels[p * 3];
            // The outline channel is an SDF and can stay nonzero outside the face.
            shadow_pixels += pixels[p * 3] == 0 && pixels[p * 3 + 2] > 0 && pixels[p * 3 + 2] != pixels[p * 3 + 1];
        }
        ASSERT_GT(outline_pixels, 0u);
        if (i == 1)
            ASSERT_GT(shadow_pixels, 0u);

        ASSERT_EQ(cached, dmRender::GetFromCache(font_map, key, 2));
        dmResource::Release(m_Factory, font);
    }
}

// Script prewarming reports the unsupported generation mode of a static font.
TEST_F(FontTest, ScriptPrewarmStaticFontReportsGlyphGeneration)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    scriptlibcontext.m_JobContext      = m_JobContext;
    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/valid_font.fontc", (void**)&font));

    lua_State* L = scriptlibcontext.m_LuaState;
    ASSERT_NE(0, luaL_dostring(L, "font.prewarm_text('/font/valid_font.fontc', 'Static')"));

    const char* error = lua_tostring(L, -1);
    ASSERT_NE((const char*)0, error);
    ASSERT_NE((const char*)0,
              strstr(error, "font.prewarm_text() cannot be used with static font /font/valid_font.fontc"));
    ASSERT_NE((const char*)0, strstr(error, "'Glyph Generation' property to 'Dynamic'"));
    lua_pop(L, 1);

    dmResource::Release(m_Factory, font);
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

// Script prewarming generates vector effects before the font is first rendered.
TEST_F(FontTest, ScriptPrewarmVectorEffectsBeforeRendering)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    scriptlibcontext.m_JobContext      = m_JobContext;
    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dynamic_vector_outline.fontc", (void**)&font));
    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
    ASSERT_TRUE(dmRender::GetFontMapIsVector(font_map));
    ASSERT_TRUE(dmRender::TestGetFontCacheState(font_map).m_VectorBitmapEffects);

    lua_State* L = scriptlibcontext.m_LuaState;
    const char* request = "font.prewarm_text('/font/dynamic_vector_outline.fontc', 'Vector')";
    ASSERT_EQ(0, luaL_dostring(L, request));
    ASSERT_EQ(32.0f, dmRender::GetFontMapSize(font_map));

    dmResource::Release(m_Factory, font);
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

// Reloading a dynamic font with pending work must cancel the old jobs and
// suppress callbacks after the old font state has been torn down.
TEST_F(FontTest, ReloadCancelsPendingDynamicFontJobs)
{
    const char path_font[] = "/font/dyn_glyph_bank_test_1.fontc";
    dmGameSystem::FontResource* font = 0;
    DynamicFontJobCallbackState callback_state = {0, -1, {0}};

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_font, (void**) &font));
    ASSERT_NE((void*)0, font);
    ASSERT_EQ(0u, font->m_PendingJobs.Size());

    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontPrewarmText(font, "Reload pending jobs", DynamicFontJobCallback, &callback_state));
    ASSERT_GT(font->m_PendingJobs.Size(), 0u);

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, path_font, 0));
    ASSERT_EQ(0u, font->m_PendingJobs.Size());
    ASSERT_EQ(0u, callback_state.m_CallbackCount);

    JobSystemUpdate(m_JobContext, 0);
    ASSERT_EQ(0u, callback_state.m_CallbackCount);

    dmResource::Release(m_Factory, font);
}

// Releasing a dynamic font with pending work must cancel the jobs and suppress
// callbacks that would otherwise touch destroyed font job data.
TEST_F(FontTest, ReleaseCancelsPendingDynamicFontJobs)
{
    const char path_font[] = "/font/dyn_glyph_bank_test_1.fontc";
    dmGameSystem::FontResource* font = 0;
    DynamicFontJobCallbackState callback_state = {0, -1, {0}};

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_font, (void**) &font));
    ASSERT_NE((void*)0, font);
    ASSERT_EQ(0u, font->m_PendingJobs.Size());

    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontPrewarmText(font, "Release pending jobs", DynamicFontJobCallback, &callback_state));
    ASSERT_GT(font->m_PendingJobs.Size(), 0u);

    dmResource::Release(m_Factory, font);
    ASSERT_EQ(0u, callback_state.m_CallbackCount);

    JobSystemUpdate(m_JobContext, 0);
    ASSERT_EQ(0u, callback_state.m_CallbackCount);
}

// A successful prewarm callback may reload the same font because job ownership
// is destroyed before invoking the user callback.
TEST_F(FontTest, DynamicFontPrewarmCallbackCanReloadSameFont)
{
    const char path_font[] = "/font/dyn_glyph_bank_test_1.fontc";
    dmGameSystem::FontResource* font = 0;
    DynamicFontJobCallbackState callback_state = {0, -1, {0}};

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_font, (void**) &font));
    ASSERT_NE((void*)0, font);
    ASSERT_EQ(0u, font->m_PendingJobs.Size());

    callback_state.m_Factory = m_Factory;
    callback_state.m_Path = path_font;
    callback_state.m_ReloadResult = dmResource::RESULT_NOT_LOADED;

    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontPrewarmText(font, "Callback reloads same font", DynamicFontJobReloadCallback, &callback_state));
    ASSERT_GT(font->m_PendingJobs.Size(), 0u);

    ASSERT_TRUE(WaitForDynamicFontJobCallbacks(m_JobContext, &callback_state, 1));
    ASSERT_EQ(1u, callback_state.m_CallbackCount);
    ASSERT_EQ(1, callback_state.m_Result);
    ASSERT_STREQ("", callback_state.m_ErrMsg);
    ASSERT_EQ(1u, callback_state.m_ReloadCount);
    ASSERT_EQ(dmResource::RESULT_OK, callback_state.m_ReloadResult);

    dmResource::Release(m_Factory, font);
}

// While a font resource is being destroyed, new dynamic glyph jobs must be
// rejected from both explicit prewarm and cache-miss paths.
TEST_F(FontTest, DestroyingDynamicFontRejectsNewJobs)
{
    const char path_font[] = "/font/dyn_glyph_bank_test_1.fontc";
    dmGameSystem::FontResource* font = 0;

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path_font, (void**) &font));
    ASSERT_NE((void*)0, font);
    ASSERT_EQ(0u, font->m_PendingJobs.Size());

    font->m_Destroying = 1;
    ASSERT_EQ(dmResource::RESULT_INVAL, dmGameSystem::ResFontPrewarmText(font, "Rejected while destroying", 0, 0));
    ASSERT_EQ(0u, font->m_PendingJobs.Size());

    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
    HFontCollection font_collection = dmRender::GetFontCollection(font_map);
    HFont hfont = FontCollectionGetFont(font_collection, 0);

    FontGlyph* glyph = 0;
    ASSERT_EQ(FONT_RESULT_ERROR, GetGlyph(font_map, hfont, 'A', &glyph));
    ASSERT_EQ((FontGlyph*)0, glyph);
    ASSERT_EQ(0u, font->m_PendingJobs.Size());

    font->m_Destroying = 0;
    dmResource::Release(m_Factory, font);
}

// Verifies the Lua API for dynamic font collections updates resource refs and collection membership.
TEST_F(FontTest, ScriptAddRemoveFont)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    scriptlibcontext.m_JobContext      = m_JobContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    // Create a temporary .ttf resource by copying an existing test font into the custom file mount.
    // We avoid the default font path used by the dynamic font to exercise add/remove behavior.
    const char* ttf_source_path = "/font/valid.ttf";
    const char* ttf_test_path = "/font/valid_copy.ttf";
    void* ttf_data = 0;
    uint32_t ttf_size = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetRaw(m_Factory, ttf_source_path, &ttf_data, &ttf_size));
    ASSERT_NE((void*)0, ttf_data);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::AddFile(m_Factory, ttf_test_path, ttf_size, ttf_data));

    dmhash_t ttf_hash = dmHashString64(ttf_test_path);
    ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, ttf_hash));

    // Load the temp font so the hash-based Lua API can find it via the resource system.
    dmGameSystem::TTFResource* ttf_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetWithExt(m_Factory, ttf_test_path, "ttf", (void**) &ttf_resource));
    ASSERT_NE((void*)0, ttf_resource);
    ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, ttf_hash));

    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_glyph_bank_test_1.fontc", (void**) &font));
    ASSERT_NE((void*)0, font);

    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font);
    HFontCollection font_collection = dmRender::GetFontCollection(font_map);
    uint32_t font_count_before = FontCollectionGetFontCount(font_collection);
    uint32_t font_version = dmGameSystem::ResFontGetVersion(font);

    // Add the font via Lua and verify refcount + collection size.
    lua_State* L = scriptlibcontext.m_LuaState;
    ASSERT_TRUE(RunString(L, "font.add_font(hash(\"/font/dyn_glyph_bank_test_1.fontc\"), hash(\"/font/valid_copy.ttf\"))"));
    ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, ttf_hash));
    ASSERT_EQ(font_count_before + 1, FontCollectionGetFontCount(font_collection));
    ASSERT_EQ(font_version + 1, dmGameSystem::ResFontGetVersion(font));
    font_version = dmGameSystem::ResFontGetVersion(font);

    dmLogInfo("Expected errors ->");
    // Adding the same font twice should fail and keep counts intact.
    ASSERT_FALSE(RunString(L, "font.add_font(hash(\"/font/dyn_glyph_bank_test_1.fontc\"), hash(\"/font/valid_copy.ttf\"))"));
    ASSERT_EQ(2, dmResource::GetRefCount(m_Factory, ttf_hash));
    ASSERT_EQ(font_count_before + 1, FontCollectionGetFontCount(font_collection));
    ASSERT_EQ(font_version, dmGameSystem::ResFontGetVersion(font));

    // Remove the font via Lua and verify refcount + collection size restored.
    ASSERT_TRUE(RunString(L, "font.remove_font(hash(\"/font/dyn_glyph_bank_test_1.fontc\"), hash(\"/font/valid_copy.ttf\"))"));
    ASSERT_EQ(1, dmResource::GetRefCount(m_Factory, ttf_hash));
    ASSERT_EQ(font_count_before, FontCollectionGetFontCount(font_collection));
    ASSERT_EQ(font_version + 1, dmGameSystem::ResFontGetVersion(font));
    font_version = dmGameSystem::ResFontGetVersion(font);

    // The default font referenced by the .fontc should not be re-added (string path).
    ASSERT_FALSE(RunString(L, "font.add_font(hash(\"/font/dyn_glyph_bank_test_1.fontc\"), \"/font/valid.ttf\")"));
    ASSERT_EQ(font_count_before, FontCollectionGetFontCount(font_collection));
    ASSERT_EQ(font_version, dmGameSystem::ResFontGetVersion(font));

    // The default font referenced by the .fontc should not be re-added (hashed path).
    ASSERT_FALSE(RunString(L, "font.add_font(hash(\"/font/dyn_glyph_bank_test_1.fontc\"), hash(\"/font/valid.ttf\"))"));
    ASSERT_EQ(font_count_before, FontCollectionGetFontCount(font_collection));
    ASSERT_EQ(font_version, dmGameSystem::ResFontGetVersion(font));

    // The default font referenced by the .fontc should not be removable.
    ASSERT_FALSE(RunString(L, "font.remove_font(hash(\"/font/dyn_glyph_bank_test_1.fontc\"), hash(\"/font/valid.ttf\"))"));
    ASSERT_EQ(font_count_before, FontCollectionGetFontCount(font_collection));
    ASSERT_EQ(font_version, dmGameSystem::ResFontGetVersion(font));

    dmLogInfo("<- End of expected errors.");

    dmResource::Release(m_Factory, font);
    dmResource::Release(m_Factory, ttf_resource);
    ASSERT_EQ(0, dmResource::GetRefCount(m_Factory, ttf_hash));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RemoveFile(m_Factory, ttf_test_path));
    free(ttf_data);

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_F(FontTest, CompiledFontStyleTable)
{
    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/authored_styles.fontc", (void**)&font));
    ASSERT_EQ(2u, font->m_DDF->m_Styles.m_Count);
    HFontCollection        collection = dmGameSystem::ResFontGetFontCollection(font);
    const TextRenderStyle* defaults = FontCollectionGetNamedStyle(collection, dmHashString64("default"));
    ASSERT_NE((const TextRenderStyle*)0, defaults);
    ASSERT_EQ(1.375f, defaults->m_OutlineWidth);
    ASSERT_EQ(0.3725f, defaults->m_OutlineAlpha);
    ASSERT_EQ(0.6235f, defaults->m_ShadowAlpha);
    ASSERT_EQ(-1.625f, defaults->m_ShadowY);
    ASSERT_EQ(0u, defaults->m_Flags & (TEXT_RENDER_STYLE_OUTLINE_COLOR | TEXT_RENDER_STYLE_SHADOW_COLOR));
    ASSERT_EQ((const TextRenderStyle*)0, FontCollectionGetNamedStyle(collection, dmHashString64("link")));
    dmhash_t                        notice = dmHashString64("notice");
    const TextNamedStyleDecoration* decoration = FontCollectionGetNamedStyleDecoration(collection, notice);
    ASSERT_NE((const TextNamedStyleDecoration*)0, decoration);
    ASSERT_EQ((uint8_t)TEXT_RESOLVED_DECORATION_UNDERLINE, decoration->m_Flags);
    uint32_t          count = 0;
    const TextEffect* effects = FontCollectionGetNamedStyleEffects(collection, notice, &count);
    ASSERT_EQ(2u, count);
    ASSERT_EQ((uint16_t)TEXT_EFFECT_WAVE, effects[0].m_Type);
    ASSERT_EQ((uint16_t)TEXT_EFFECT_SHAKE, effects[1].m_Type);
    dmResource::Release(m_Factory, font);
}

TEST_F(FontTest, EmptyCompiledFontStyleTable)
{
    const char* path = "/font/authored_styles.fontc";
    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&font));

    dmRenderDDF::FontMap replacement = *font->m_DDF;
    replacement.m_Styles.m_Data = 0;
    replacement.m_Styles.m_Count = 0;
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&replacement, dmRenderDDF::FontMap::m_DDFDescriptor, buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));

    HFontCollection collection = dmGameSystem::ResFontGetFontCollection(font);
    const char* names[] = { "default", "link", "link:hover", "link:active", "notice" };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(names); ++i)
    {
        dmhash_t name = dmHashString64(names[i]);
        ASSERT_EQ((const TextRenderStyle*)0, FontCollectionGetNamedStyle(collection, name));
        ASSERT_EQ((const TextNamedStyleDecoration*)0, FontCollectionGetNamedStyleDecoration(collection, name));
    }

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, path, 0));
    collection = dmGameSystem::ResFontGetFontCollection(font);
    ASSERT_NE((const TextRenderStyle*)0, FontCollectionGetNamedStyle(collection, dmHashString64("default")));
    ASSERT_NE((const TextNamedStyleDecoration*)0, FontCollectionGetNamedStyleDecoration(collection, dmHashString64("notice")));
    dmResource::Release(m_Factory, font);
}

TEST_F(FontTest, ScriptSetNamedFontStyle)
{
    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;
    scriptlibcontext.m_JobContext      = m_JobContext;
    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    dmGameSystem::FontResource* font = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_glyph_bank_test_1.fontc", (void**)&font));

    HFontCollection collection = dmGameSystem::ResFontGetFontCollection(font);
    const TextNamedStyleDecoration* link_decoration = FontCollectionGetNamedStyleDecoration(collection, dmHashString64("link"));
    ASSERT_NE((const TextNamedStyleDecoration*)0, link_decoration);
    ASSERT_EQ((uint8_t)TEXT_RESOLVED_DECORATION_UNDERLINE, link_decoration->m_Flags);

    lua_State* L = scriptlibcontext.m_LuaState;
    ASSERT_TRUE(RunString(L, "font.set_style('/font/dyn_glyph_bank_test_1.fontc', 'link', '<color=#336699CC>')"));
    link_decoration = FontCollectionGetNamedStyleDecoration(collection, dmHashString64("link"));
    ASSERT_NE((const TextNamedStyleDecoration*)0, link_decoration);
    ASSERT_EQ((uint8_t)TEXT_RESOLVED_DECORATION_UNDERLINE, link_decoration->m_Flags);
    ASSERT_TRUE(RunString(L, "font.set_style('/font/dyn_glyph_bank_test_1.fontc', 'link:hover', '<color=#336699CC><outline size=2><shadow x=-1 blur=3>')"));

    const TextRenderStyle* style = FontCollectionGetNamedStyle(collection, dmHashString64("link:hover"));
    ASSERT_NE((const TextRenderStyle*)0, style);
    ASSERT_EQ(TEXT_RENDER_STYLE_FACE_COLOR | TEXT_RENDER_STYLE_OUTLINE_WIDTH | TEXT_RENDER_STYLE_SHADOW_X | TEXT_RENDER_STYLE_SHADOW_BLUR, style->m_Flags);
    ASSERT_NEAR(0.2f, style->m_FaceColor[0], 0.0001f);
    ASSERT_NEAR(0.8f, style->m_FaceColor[3], 0.0001f);
    ASSERT_EQ(2.0f, style->m_OutlineWidth);
    ASSERT_EQ(-1.0f, style->m_ShadowX);
    ASSERT_EQ(3.0f, style->m_ShadowBlur);

    dmLogInfo("Expected errors ->");
    ASSERT_FALSE(RunString(L, "font.set_style('/font/dyn_glyph_bank_test_1.fontc', 'bad', '<shadow blur=-1>')"));
    ASSERT_FALSE(RunString(L, "font.set_style('/font/dyn_glyph_bank_test_1.fontc', 'bad', '<color=#ffffff></color>')"));
    dmLogInfo("<- End of expected errors.");

    dmResource::Release(m_Factory, font);
    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

TEST_F(FontTest, OpenTypeResource)
{
    const char* otf_path = "/font/SourceCodePro-Regular.otf";
    uint32_t data_size = 0;
    uint8_t* data = dmTestUtil::ReadHostFile("src/gamesys/test/font/SourceCodePro-Regular.otf", &data_size);
    ASSERT_NE((uint8_t*)0, data);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::AddFile(m_Factory, otf_path, data_size, data));

    dmGameSystem::TTFResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, otf_path, (void**)&resource));
    ASSERT_NE((dmGameSystem::TTFResource*)0, resource);

    HFont font = dmGameSystem::GetFont(resource);
    uint32_t glyph_index = FontGetGlyphIndex(font, 'A');
    ASSERT_NE(0u, glyph_index);
    FontGlyphOptions options;
    options.m_Scale = FontGetScaleFromSize(font, 32);
    options.m_GenerateImage = true;
    FontGlyph glyph;
    ASSERT_EQ(FONT_RESULT_OK, FontGetGlyphByIndex(font, glyph_index, &options, &glyph));
    ASSERT_NE((uint8_t*)0, glyph.m_Bitmap.m_Data);
    ASSERT_EQ(FONT_RESULT_OK, FontFreeGlyph(font, &glyph));

    dmGameSystem::FontResource* font_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_glyph_bank_test_1.fontc", (void**)&font_resource));
    dmRender::HFontMap font_map = dmGameSystem::ResFontGetHandle(font_resource);
    HFontCollection font_collection = dmRender::GetFontCollection(font_map);
    uint32_t font_count = FontCollectionGetFontCount(font_collection);
    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontAddFontByPath(m_Factory, font_resource, otf_path));
    ASSERT_EQ(font_count + 1, FontCollectionGetFontCount(font_collection));
    ASSERT_EQ(dmResource::RESULT_OK, dmGameSystem::ResFontRemoveFont(m_Factory, font_resource, dmHashString64(otf_path)));
    ASSERT_EQ(font_count, FontCollectionGetFontCount(font_collection));
    dmResource::Release(m_Factory, font_resource);

    dmResource::Release(m_Factory, resource);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RemoveFile(m_Factory, otf_path));
    AlignedFree(data);
}

// Test that a GUI with mixed nodes (box + multiple text nodes) produces a single font
// dispatch for all text (not one per text node), and that text render order is preserved.
// Empty frames must disable pooled items, and resuming must reuse their handles.
TEST_F(GuiComponentTest, GuiTextSingleFlushAndOrder)
{
    const char* go_path = "/gui/gui_text_flush_test.goc";
    const uint32_t num_text_nodes = 5;

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    DrawAndInspectInlineCollection(m_GameSystem, m_Collection);
    ASSERT_EQ(num_text_nodes, dmRender::TestGetQueuedTextCount(m_RenderContext));

    // The scene alternates between five text nodes and four boxes. Each type
    // uses one dispatch, but the sorted entries must still follow scene order.
    const uint32_t drawn_count = dmRender::TestGetSortedRenderListCount(m_RenderContext);
    ASSERT_EQ(9u, drawn_count);
    const uint32_t first = dmRender::TestGetSortedRenderListEntry(m_RenderContext, 0);
    const uint32_t second = dmRender::TestGetSortedRenderListEntry(m_RenderContext, 1);
    const uint8_t text_dispatch = dmRender::TestGetRenderListEntry(m_RenderContext, first).m_Dispatch;
    const uint8_t box_dispatch = dmRender::TestGetRenderListEntry(m_RenderContext, second).m_Dispatch;
    ASSERT_NE(text_dispatch, box_dispatch);
    ASSERT_LT(text_dispatch, dmRender::TestGetRenderListDispatchCount(m_RenderContext));
    ASSERT_LT(box_dispatch, dmRender::TestGetRenderListDispatchCount(m_RenderContext));

    uint32_t previous_order = 0;
    for (uint32_t i = 0; i < drawn_count; ++i)
    {
        uint32_t index = dmRender::TestGetSortedRenderListEntry(m_RenderContext, i);
        const dmRender::RenderListEntry& entry = dmRender::TestGetRenderListEntry(m_RenderContext, index);
        ASSERT_EQ(i % 2 == 0 ? text_dispatch : box_dispatch, entry.m_Dispatch);
        if (i > 0)
        {
            ASSERT_LT(previous_order, entry.m_Order);
        }

        previous_order = entry.m_Order;
    }

    EndInlineCollection(m_GameSystem);

    const uint32_t item_count = dmRender::TestGetPersistentRenderItemCount(m_RenderContext);
    dmGameSystem::GuiComponent* component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0, component);
    for (uint32_t frame = 0; frame < 4; ++frame)
    {
        component->m_Enabled = frame & 1;
        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_BACK_TO_FRONT);
        ASSERT_EQ(component->m_Enabled ? drawn_count : 0u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
        ASSERT_EQ(item_count, dmRender::TestGetPersistentRenderItemCount(m_RenderContext));
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A stopped flipbook must use the reloaded atlas for slice 9 and pie UVs,
// falling back to the full texture if the selected frame no longer exists.
TEST_F(GuiTest, ReloadStoppedFlipbookBeforeCapture)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/gui/render_box_test1.goc", dmHashString64("/go")));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode box = dmGui::GetNodeById(scene, "box");
    dmGui::HNode pie = dmGui::NewNode(scene, Point3(0, 0, 0), Vector3(32, 32, 0), dmGui::NODE_TYPE_PIE, 0);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTexture(scene, pie, "render_box"));
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::PlayNodeFlipbookAnim(scene, pie, "anim", 1.0f, 1.0f));
    dmGui::SetNodeFlipbookCursor(scene, box, 1.0f);
    dmGui::CancelNodeFlipbookAnim(scene, box);
    dmGui::CancelNodeFlipbookAnim(scene, pie);
    dmGui::TextureSetAnimDesc* animation = dmGui::GetNodeTextureSet(scene, box);
    animation->m_FlipHorizontal = 1;
    dmGui::GetNodeTextureSet(scene, pie)->m_FlipHorizontal = 1;
    const uint32_t anim_frame = dmGui::GetNodeAnimationFrame(scene, box);
    ASSERT_EQ(anim_frame, (uint32_t)dmGui::GetNodeAnimationFrame(scene, pie));

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/gui/render_box_test1.t.texturesetc", 0));
    dmGui::NodeTextureType texture_type;
    dmGameSystem::TextureSetResource* resource = (dmGameSystem::TextureSetResource*)dmGui::GetNodeTexture(scene, box, &texture_type);
    dmGameSystemDDF::TextureSet* atlas = resource->m_TextureSet;
    // The new frame occupies 24 x 32 pixels of the 64 x 64 texture.
    const float uv[] = { 0.25f, 0.125f, 0.25f, 0.625f, 0.625f, 0.625f, 0.625f, 0.125f };
    const uint32_t frame_count = atlas->m_FrameIndices.m_Count;
    const uint32_t uv_bytes = atlas->m_TexCoords.m_Count;
    ASSERT_LT(anim_frame, frame_count);
    ASSERT_LT(anim_frame, uv_bytes / sizeof(uv));
    memcpy(atlas->m_TexCoords.m_Data + anim_frame * sizeof(uv), uv, sizeof(uv));
    atlas->m_PageIndices[atlas->m_FrameIndices[anim_frame]] = 2;

    // Shorten each table independently to exercise both bounds checks.
    for (uint32_t i = 0; i < 3; ++i)
    {
        atlas->m_FrameIndices.m_Count = i == 1 ? anim_frame : frame_count;
        atlas->m_TexCoords.m_Count = i == 2 ? anim_frame * sizeof(uv) : uv_bytes;
        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1);
        ASSERT_NEAR(24.0f, dmGui::GetNodeSize(scene, box).getX(), EPSILON);
        ASSERT_NEAR(32.0f, dmGui::GetNodeSize(scene, box).getY(), EPSILON);
        dmGameSystem::GuiRenderState* state = GetGuiRenderState(m_RenderContext);
        ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
        ASSERT_EQ(2u, state->m_GuiRenderObjects.Size());
        const dmRender::RenderObject& grid = state->m_GuiRenderObjects[0].m_RenderObject;
        const dmRender::RenderObject& slice = state->m_GuiRenderObjects[1].m_RenderObject;
        ASSERT_EQ(dmGameSystem::SLICE9_INDEX_COUNT, grid.m_VertexCount);
        ASSERT_GT(slice.m_VertexCount, 0u);
        const dmGameSystem::BoxVertex& corner = state->m_ClientVertexBuffer[grid.m_VertexStart];
        const dmGameSystem::BoxVertex& rim = state->m_ClientVertexBuffer[slice.m_VertexStart];
        ASSERT_NEAR(i == 0 ? 0.625f : 0.0f, corner.m_UV[0], EPSILON);
        ASSERT_NEAR(i == 0 ? 0.125f : 0.0f, corner.m_UV[1], EPSILON);
        ASSERT_NEAR(i == 0 ? 0.25f : 1.0f, rim.m_UV[0], EPSILON);
        ASSERT_NEAR(i == 0 ? 0.375f : 0.5f, rim.m_UV[1], EPSILON);
        ASSERT_EQ(i == 0 ? 2.0f : 0.0f, corner.m_PageIndex);
        ASSERT_EQ(corner.m_PageIndex, rim.m_PageIndex);
    }

    atlas->m_FrameIndices.m_Count = frame_count;
    atlas->m_TexCoords.m_Count = uv_bytes;
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Reloading the atlas after capture must preserve the mask's shape, pivot and UVs.
TEST_F(GuiTest, ReloadClipperAtlasAfterCapture)
{
    dmGui::SetDefaultResolution(m_GuiContext, 640, 480);
    dmGui::SetPhysicalResolution(m_GuiContext, 640, 480);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/gui/texture_setter_override.goc", dmHashString64("/go")));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode box = dmGui::GetNodeById(scene, "box");
    dmGui::SetNodeClippingMode(scene, box, dmGui::CLIPPING_MODE_STENCIL);
    dmGui::SetNodeClippingVisible(scene, box, false);
    dmGui::HNode child = dmGui::NewNode(scene, Point3(0, 0, 0), Vector3(30, 30, 0), dmGui::NODE_TYPE_BOX, 0);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeParent(scene, child, box, false));

    // Trim the 64-pixel box to one triangle. Reloading restores the original quad.
    dmGui::NodeTextureType texture_type;
    dmGameSystem::TextureSetResource* resource = (dmGameSystem::TextureSetResource*)dmGui::GetNodeTexture(scene, box, &texture_type);
    dmGameSystemDDF::TextureSet* atlas = resource->m_TextureSet;
    const uint32_t frame = atlas->m_FrameIndices[dmGui::GetNodeAnimationFrame(scene, box)];
    dmGameSystemDDF::SpriteGeometry& geometry = atlas->m_Geometries[frame];
    geometry.m_Indices.m_Count = 3;
    geometry.m_PivotX = 0.25f;
    const uint32_t first = geometry.m_Indices.m_Data[0] * 2;
    geometry.m_Vertices.m_Data[first] = -0.125f;
    geometry.m_Uvs.m_Data[first] = 0.375f;

    CaptureInlineFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/gui/texture_setter_override_b.a.texturesetc", 0));
    ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, 0, m_UpdateContext.m_DT, 0));
    dmGameSystem::GuiRenderState* state = GetGuiRenderState(m_RenderContext);
    ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
    ASSERT_EQ(2u, state->m_GuiRenderObjects.Size());
    const dmRender::RenderObject& mask = state->m_GuiRenderObjects[0].m_RenderObject;
    ASSERT_EQ(3u, mask.m_VertexCount);
    ASSERT_TRUE(mask.m_StencilTestParams.m_ClearBuffer);
    const dmGameSystem::BoxVertex& vertex = state->m_ClientVertexBuffer[mask.m_VertexStart];
    ASSERT_NEAR((-0.125f - 0.25f) * 64.0f, vertex.m_Position[0], EPSILON);
    ASSERT_NEAR(0.375f, vertex.m_UV[0], EPSILON);
    EndInlineCollection(m_GameSystem);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Reloading a font skips its text mask and children. An empty pie mask must
// pass the pending stencil clear to its child, the first draw with vertices.
TEST_F(GuiTest, ReloadClipperFontAfterCapture)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go")));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode text = dmGui::GetNodeById(scene, "text");
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeFont(scene, text, "secondary_font"));
    dmGui::SetNodeText(scene, text, "AB");
    dmGui::HNode pie = dmGui::NewNode(scene, Point3(0, 0, 0), Vector3(0, 60, 0), dmGui::NODE_TYPE_PIE, 0);
    dmGui::HNode box = dmGui::NewNode(scene, Point3(0, 0, 0), Vector3(60, 60, 0), dmGui::NODE_TYPE_BOX, 0);

    dmGui::HNode masks[] = { text, pie, box };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(masks); ++i)
    {
        dmGui::SetNodeClippingMode(scene, masks[i], dmGui::CLIPPING_MODE_STENCIL);
        dmGui::SetNodeClippingVisible(scene, masks[i], false);
        dmGui::HNode child = dmGui::NewNode(scene, Point3(0, 0, 0), Vector3(30, 30, 0), dmGui::NODE_TYPE_BOX, 0);
        ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeParent(scene, child, masks[i], false));
        if (masks[i] == text)
        {
            // This text uses a different font, but still depends on the outer mask.
            dmGui::SetNodeClippingMode(scene, child, dmGui::CLIPPING_MODE_STENCIL);
            dmGui::SetNodeClippingInverted(scene, child, true);
            dmGui::SetNodeClippingVisible(scene, child, false);
            dmGui::HNode nested = dmGui::NewNode(scene, Point3(0, 0, 0), Vector3(20, 20, 0), dmGui::NODE_TYPE_TEXT, 0);
            ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeParent(scene, nested, child, false));
            ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeFont(scene, nested, "dynamic_font"));
            dmGui::SetNodeText(scene, nested, "CD");
        }
    }

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    BeginInlineCollection(m_GameSystem, m_Collection);
    ASSERT_EQ(2u, dmRender::TestGetQueuedTextCount(m_RenderContext));
    EndInlineCollection(m_GameSystem);

    CaptureInlineFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/gui/font_valid_font.fontc", 0));
    ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, 0, m_UpdateContext.m_DT, 0));

    ASSERT_EQ(0u, dmRender::TestGetQueuedTextCount(m_RenderContext));
    dmGameSystem::GuiRenderState* state = GetGuiRenderState(m_RenderContext);
    ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
    ASSERT_EQ(4u, state->m_GuiRenderObjects.Size());
    const dmRender::RenderObject& pie_mask = state->m_GuiRenderObjects[0].m_RenderObject;
    const dmRender::RenderObject& pie_child = state->m_GuiRenderObjects[1].m_RenderObject;
    ASSERT_EQ(0u, pie_mask.m_VertexCount);
    ASSERT_FALSE(pie_mask.m_StencilTestParams.m_ClearBuffer);
    ASSERT_GT(pie_child.m_VertexCount, 0u);
    ASSERT_TRUE(pie_child.m_StencilTestParams.m_ClearBuffer);
    ASSERT_EQ(0u, pie_child.m_StencilTestParams.m_BufferMask);
    ASSERT_EQ(pie_mask.m_StencilTestParams.m_Ref, pie_child.m_StencilTestParams.m_Ref);

    const dmRender::StencilTestParams& mask = state->m_GuiRenderObjects[2].m_RenderObject.m_StencilTestParams;
    const dmRender::StencilTestParams& child = state->m_GuiRenderObjects[3].m_RenderObject.m_StencilTestParams;
    ASSERT_FALSE(mask.m_ClearBuffer);
    ASSERT_GT(mask.m_BufferMask, 0u);
    ASSERT_FALSE(child.m_ClearBuffer);
    ASSERT_EQ(0u, child.m_BufferMask);
    ASSERT_EQ(mask.m_Ref, child.m_Ref);
    EndInlineCollection(m_GameSystem);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

typedef CapturedComponentTest<GuiTest> CapturedGuiTest;

// Exercise the same custom node callbacks that a native extension registers.
static void* CreateTriangle(const dmGameSystem::CompGuiNodeContext*, void*, dmGui::HScene, dmGui::HNode, uint32_t)
{
    return new uint32_t(0);
}

static void DestroyTriangle(const dmGameSystem::CompGuiNodeContext*, const dmGameSystem::CustomNodeCtx* node)
{
    delete (uint32_t*)node->m_NodeData;
}

static void GetTriangleVertices(const dmGameSystem::CustomNodeCtx* node, uint32_t, dmBuffer::StreamDeclaration*, uint32_t stride, dmArray<uint8_t>& vertices)
{
    ++*(uint32_t*)node->m_NodeData;
    ASSERT_EQ(sizeof(dmGameSystem::BoxVertex), stride);
    Vector4 color(1.0f, 0.5f, 1.0f, 1.0f);
    dmGameSystem::BoxVertex triangle[] = {
        dmGameSystem::BoxVertex(Vector4(0, 0, 0, 1), 0, 0, color, 0),
        dmGameSystem::BoxVertex(Vector4(1, 0, 0, 1), 1, 0, color, 0),
        dmGameSystem::BoxVertex(Vector4(0, 1, 0, 1), 0, 1, color, 0),
    };
    vertices.SetCapacity(sizeof(triangle));
    vertices.PushArray((uint8_t*)triangle, sizeof(triangle));
}

static dmGameObject::Result CreateTriangleType(const dmGameSystem::CompGuiNodeTypeCtx*, dmGameSystem::CompGuiNodeType* type)
{
    dmGameSystem::CompGuiNodeTypeSetContext(type, 0);
    dmGameSystem::CompGuiNodeTypeSetCreateFn(type, CreateTriangle);
    dmGameSystem::CompGuiNodeTypeSetDestroyFn(type, DestroyTriangle);
    dmGameSystem::CompGuiNodeTypeSetUpdateFn(type, 0);
    dmGameSystem::CompGuiNodeTypeSetGetVerticesFn(type, GetTriangleVertices);
    return dmGameObject::RESULT_OK;
}

DM_DECLARE_COMPGUI_NODE_TYPE(TestGuiTriangle, "test_triangle", CreateTriangleType, 0)

// Capture calls the extension while the node exists. The renderer must use
// the saved vertices and tint after the node's private data has been freed.
TEST_F(CapturedGuiTest, CustomNodeVerticesSurviveSceneDeletion)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::SetNodeText(scene, dmGui::GetNodeById(scene, "text"), "");
    dmGui::HNode node = dmGui::NewNode(scene, Point3(40, 50, 0), Vector3(1, 1, 1), dmGui::NODE_TYPE_CUSTOM, dmHashString32("test_triangle"));
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_COLOR, Vector4(0.25f, 0.5f, 0, 1));

    ASSERT_TRUE(Capture());
    ASSERT_EQ(1u, *(uint32_t*)dmGui::GetNodeCustomData(scene, node));
    dmGameObject::Delete(m_Collection, go, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(Draw());

    dmGameSystem::GuiRenderState* state = GetGuiRenderState(m_RenderContext);
    ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
    ASSERT_EQ(3u, state->m_ClientVertexBuffer.Size());
    const dmGameSystem::BoxVertex& first = state->m_ClientVertexBuffer[0];
    ASSERT_NE(0.0f, first.m_Position[0]);
    ASSERT_EQ(0.25f, first.m_Color[0]);
    ASSERT_EQ(0.25f, first.m_Color[1]);
    ASSERT_EQ(0.0f, first.m_Color[2]);
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// GUI particles must draw from the captured vertices after both the emitter
// and its prototype have been released by the game.
TEST_F(CapturedGuiTest, ParticleVerticesSurviveSceneDeletion)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::SetNodeText(scene, dmGui::GetNodeById(scene, "text"), "");

    void* prototype = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/particlefx/valid.particlefxc", &prototype));
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::AddParticlefx(scene, "sparks", prototype));
    dmGui::HNode node = dmGui::NewNode(scene, Point3(0, 0, 0), Vector3(1, 1, 1), dmGui::NODE_TYPE_PARTICLEFX, 0);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeParticlefx(scene, node, dmHashString64("sparks")));
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::PlayNodeParticlefx(scene, node, 0));

    m_UpdateContext.m_DT = 0.05f;
    ASSERT_TRUE(Capture());
    dmGameObject::Delete(m_Collection, go, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmResource::Release(m_Factory, prototype);

    ASSERT_TRUE(Draw());
    dmGameSystem::GuiRenderState* state = GetGuiRenderState(m_RenderContext);
    ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
    ASSERT_EQ(1u, state->m_GuiRenderObjects.Size());
    const dmRender::RenderObject& particles = state->m_GuiRenderObjects[0].m_RenderObject;
    ASSERT_GT(particles.m_VertexCount, 0u);
    ASSERT_EQ(0u, particles.m_VertexCount % 6);
    ASSERT_EQ(particles.m_VertexCount, state->m_ClientVertexBuffer.Size());
    ASSERT_EQ(dmGraphics::BLEND_FACTOR_ONE, particles.m_DestinationBlendFactor);
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Changes to the clipper, text and pie after capture must not affect the
// geometry, draw order or stencil tests of the frame being consumed.
TEST_F(CapturedGuiTest, ClippedTextAndPieAfterSceneDeletion)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);

    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode clipper = dmGui::NewNode(scene, Point3(100, 100, 0), Vector3(80, 80, 0), dmGui::NODE_TYPE_BOX, 0);
    dmGui::SetNodeClippingMode(scene, clipper, dmGui::CLIPPING_MODE_STENCIL);
    dmGui::SetNodeClippingVisible(scene, clipper, false);

    dmGui::HNode text = dmGui::GetNodeById(scene, "text");
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeParent(scene, text, clipper, false));
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeFont(scene, text, "secondary_font"));
    dmGui::SetNodePosition(scene, text, Point3(0, 0, 0));
    dmGui::SetNodeText(scene, text, "AB");

    dmGui::HNode pie = dmGui::NewNode(scene, Point3(0, 0, 0), Vector3(64, 64, 0), dmGui::NODE_TYPE_PIE, 0);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeParent(scene, pie, clipper, false));
    dmGui::SetNodeOuterBounds(scene, pie, dmGui::PIEBOUNDS_ELLIPSE);
    dmGui::SetNodePerimeterVertices(scene, pie, 8);
    dmGui::SetNodePieFillAngle(scene, pie, 180.0f);
    dmGui::SetNodeProperty(scene, pie, dmGui::PROPERTY_COLOR, Vector4(1, 0, 0, 1));

    ASSERT_TRUE(Capture());
    ASSERT_EQ(0u, dmRender::TestGetQueuedTextCount(m_RenderContext));
    ASSERT_EQ(0u, dmRender::TestGetPersistentRenderItemCount(m_RenderContext));

    dmGui::SetNodeClippingMode(scene, clipper, dmGui::CLIPPING_MODE_NONE);
    dmGui::SetNodeText(scene, text, "");
    dmGui::SetNodePieFillAngle(scene, pie, 360.0f);
    dmGui::SetNodeProperty(scene, pie, dmGui::PROPERTY_COLOR, Vector4(0, 1, 0, 1));
    dmGameObject::Delete(m_Collection, go, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(Draw());

    // The text draw must stay between the mask and the pie.
    ASSERT_EQ(3u, dmRender::TestGetSortedRenderListCount(m_RenderContext));
    uint32_t first = dmRender::TestGetSortedRenderListEntry(m_RenderContext, 0);
    uint32_t second = dmRender::TestGetSortedRenderListEntry(m_RenderContext, 1);
    uint32_t third = dmRender::TestGetSortedRenderListEntry(m_RenderContext, 2);
    const dmRender::RenderListEntry& mask_entry = dmRender::TestGetRenderListEntry(m_RenderContext, first);
    const dmRender::RenderListEntry& text_entry = dmRender::TestGetRenderListEntry(m_RenderContext, second);
    const dmRender::RenderListEntry& pie_entry = dmRender::TestGetRenderListEntry(m_RenderContext, third);
    ASSERT_EQ(mask_entry.m_Dispatch, pie_entry.m_Dispatch);
    ASSERT_LT(mask_entry.m_Order, text_entry.m_Order);
    ASSERT_LT(text_entry.m_Order, pie_entry.m_Order);

    dmGameSystem::GuiRenderState* state = GetGuiRenderState(m_RenderContext);
    ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
    ASSERT_EQ(2u, state->m_GuiRenderObjects.Size());
    ASSERT_EQ(1u, dmRender::TestGetTextRenderObjectCount(m_RenderContext));
    const dmRender::RenderObject& mask = state->m_GuiRenderObjects[0].m_RenderObject;
    const dmRender::RenderObject& glyphs = dmRender::TestGetTextRenderObject(m_RenderContext, 0);
    const dmRender::RenderObject& slice = state->m_GuiRenderObjects[1].m_RenderObject;

    ASSERT_EQ(6u, mask.m_VertexCount);
    ASSERT_TRUE(mask.m_StencilTestParams.m_ClearBuffer);
    ASSERT_EQ(0u, (uint32_t)mask.m_StencilTestParams.m_ColorBufferMask);
    ASSERT_GT(mask.m_StencilTestParams.m_BufferMask, 0u);
    ASSERT_GT(glyphs.m_VertexCount, 0u);
    ASSERT_EQ(mask.m_StencilTestParams.m_Ref, glyphs.m_StencilTestParams.m_Ref);
    ASSERT_EQ(mask.m_StencilTestParams.m_Ref, slice.m_StencilTestParams.m_Ref);
    ASSERT_EQ(0u, glyphs.m_StencilTestParams.m_BufferMask);
    ASSERT_EQ(0u, slice.m_StencilTestParams.m_BufferMask);

    // Half a pie with eight perimeter vertices uses five vertex pairs
    // plus one degenerate vertex at each end of the strip.
    ASSERT_EQ(dmGraphics::PRIMITIVE_TRIANGLE_STRIP, slice.m_PrimitiveType);
    ASSERT_EQ(12u, slice.m_VertexCount);
    const dmGameSystem::BoxVertex& vertex = state->m_ClientVertexBuffer[slice.m_VertexStart];
    ASSERT_EQ(1.0f, vertex.m_Color[0]);
    ASSERT_EQ(0.0f, vertex.m_Color[1]);

    ASSERT_TRUE(Capture());
    ASSERT_TRUE(Draw());
    ASSERT_EQ(0u, dmGraphics::GetDrawCount());
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A render target can drop an attachment while the frame retains its wrapper.
// The box should use the white texture and the plain quad in that case.
TEST_F(GuiTest, RemovedAttachmentUsesWhiteTexture)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/gui/render_box_test1.goc", dmHashString64("/go")));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode box = dmGui::GetNodeById(scene, "box");

    const char* path = "/attachments.render_targetc";
    dmArray<uint8_t> buffer;
    dmGameSystem::RenderTargetResource* target = 0;
    ASSERT_EQ(dmDDF::RESULT_OK, MakeRenderTargetBuffer(2, 4, false, buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::CreateResource(m_Factory, path, buffer.Begin(), buffer.Size(), (void**)&target));
    dmGameSystem::TextureResource* attachment = target->m_ColorAttachmentResources[1];
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTexture(scene, box, dmGui::NODE_TEXTURE_TYPE_TEXTURE, (dmGui::HTextureSource)attachment));

    CaptureInlineFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT);
    ASSERT_EQ(dmDDF::RESULT_OK, MakeRenderTargetBuffer(1, 8, false, buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
    ASSERT_EQ((dmGraphics::HTexture)0, attachment->m_Texture);
    ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, 0, m_UpdateContext.m_DT, 0));

    dmGameSystem::GuiRenderState* state = GetGuiRenderState(m_RenderContext);
    ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
    ASSERT_EQ(1u, state->m_GuiRenderObjects.Size());
    const dmRender::RenderObject& draw = state->m_GuiRenderObjects[0].m_RenderObject;
    ASSERT_EQ(state->m_WhiteTexture, draw.m_Textures[0]);
    ASSERT_EQ(6u, draw.m_VertexCount);
    EndInlineCollection(m_GameSystem);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    dmResource::Release(m_Factory, target);
}

// Native extensions can supply a wrapper outside the factory. The inline
// renderer should only need the handle that was set at capture time.
TEST_F(GuiTest, InlineExtensionTexture)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/gui/render_box_test1.goc", dmHashString64("/go")));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode box = dmGui::GetNodeById(scene, "box");
    dmGui::NodeTextureType type;
    dmGui::HTextureSource source = dmGui::GetNodeTexture(scene, box, &type);
    ASSERT_EQ(dmGui::NODE_TEXTURE_TYPE_TEXTURE_SET, type);
    dmGraphics::HTexture handle = ((dmGameSystem::TextureSetResource*)source)->m_Texture->m_Texture;
    dmGameSystem::TextureResource external;
    external.m_Texture = handle;
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTexture(scene, box, dmGui::NODE_TEXTURE_TYPE_TEXTURE, (dmGui::HTextureSource)&external));

    CaptureInlineFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT);
    external.m_Texture = 0;
    ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, 0, m_UpdateContext.m_DT, 0));
    dmGameSystem::GuiRenderState* state = GetGuiRenderState(m_RenderContext);
    ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
    ASSERT_EQ(1u, state->m_GuiRenderObjects.Size());
    ASSERT_EQ(handle, state->m_GuiRenderObjects[0].m_RenderObject.m_Textures[0]);
    EndInlineCollection(m_GameSystem);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A texture removed from a GUI scene must survive its captured draw and be
// released when the frame retires.
TEST_F(CapturedGuiTest, DeleteDynamicTextureAfterCapture)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/gui/render_box_test1.goc", dmHashString64("/go")));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode box = dmGui::GetNodeById(scene, "box");
    dmhash_t name = dmHashString64("dynamic");
    const uint8_t data[2 * 2 * 3] = {};
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::NewDynamicTexture(scene, name, 2, 2, dmImage::TYPE_RGB, dmImage::COMPRESSION_TYPE_NONE, false, data, sizeof(data)));
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTexture(scene, box, name));
    dmGui::NodeTextureType type;
    dmGui::HTextureSource source = dmGui::GetNodeTexture(scene, box, &type);
    ASSERT_EQ(dmGui::NODE_TEXTURE_TYPE_TEXTURE, type);
    dmGraphics::HTexture texture = ((dmGameSystem::TextureResource*)source)->m_Texture;

    ASSERT_TRUE(Capture());
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::DeleteDynamicTexture(scene, name));
    ASSERT_TRUE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, texture));
    ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, 0, m_UpdateContext.m_DT, 0));

    dmGameSystem::GuiRenderState* state = GetGuiRenderState(m_RenderContext);
    ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
    ASSERT_EQ(1u, state->m_GuiRenderObjects.Size());
    ASSERT_EQ(texture, state->m_GuiRenderObjects[0].m_RenderObject.m_Textures[0]);
    ASSERT_TRUE(dmGameSystem::PostUpdate(m_GameSystem, m_Collection));
    dmGameSystem::EndRender(m_GameSystem);
    ASSERT_FALSE(dmGraphics::IsAssetHandleValid(m_GraphicsContext, texture));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

#if defined(DM_THREADED_RENDERING) && DM_THREADED_RENDERING && defined(DM_HAS_THREADS)
typedef ThreadedComponentTest<GuiTest> ThreadedGuiTest;

// The native reader must be able to render all four boxes and five text
// nodes after both the GUI scene and the owning collection have gone away.
TEST_F(ThreadedGuiTest, ConsumeAfterCollectionDeletion)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/gui/gui_text_flush_test.goc", dmHashString64("/go")));
    ASSERT_TRUE(Capture());
    dmGameObject::DeleteCollection(m_Collection);
    dmGameObject::PostUpdate(m_Register);
    m_Collection = 0;

    ASSERT_TRUE(Draw());
    ASSERT_EQ(9u, dmGraphics::GetDrawCount());
}
#endif

// Scripted curves reach the label render queue, retain their mapping across
// replacements, and ignore stored size/arc properties while preserving the three lines.
TEST_F(LabelComponentTest, LabelScriptedCurve)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/curve.goc", dmHashString64("/go"),
                                       0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    HTextLayout layout = QueueLabelAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_EQ(3u, TextLayoutGetLineCount(layout));
    const dmRender::TestTextEntry entry = dmRender::TestGetQueuedText(m_RenderContext, 0);
    HFontTextCurve curve = entry.m_Curve;
    ASSERT_NE((HFontTextCurve)0, curve);
    ASSERT_GT(FontTextCurveGetLength(curve), 680.0f);
    ASSERT_EQ(FontTextCurveGetLength(curve), entry.m_Width);
    ASSERT_EQ(0.0f, entry.m_Height);
    Matrix4 transform = entry.m_Transform;
    dmGameObject::PropertyOptions options;
    const dmhash_t                label_id = dmHashString64("label");
    EndInlineCollection(m_GameSystem);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("line_break"), options, dmGameObject::PropertyVar(true)));
    layout = PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection);
    TextLayoutAcquire(layout);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("arc_angle"), options, dmGameObject::PropertyVar(90.0f)));
    EXPECT_EQ(layout, PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("arc_radius"), options, dmGameObject::PropertyVar(10.0f)));
    EXPECT_EQ(layout, PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection));
    TextLayoutRelease(layout);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, dmHashString64("label"), dmHashString64("size"), options, dmGameObject::PropertyVar(Vector3(1, 1, 0))));
    QueueLabelAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(0, CompareLastQueuedTextTransform(m_RenderContext, transform));
    FontTextCurveRetain(curve);
    EndInlineCollection(m_GameSystem);
    dmGameSystem::CompLabelSetCurve(GetLabelComponent(go, label_id), 0);
    ASSERT_GT(TextLayoutGetLineCount(PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection)), 3u);
    dmGameSystem::CompLabelSetCurve(GetLabelComponent(go, label_id), curve);
    FontTextCurveRelease(curve);
    QueueLabelAndGetTextLayout(m_GameSystem, m_Collection);
    dmGameObject::Delete(m_Collection, go, false);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_GT(FontTextCurveGetLength(curve), 680.0f); // The queue still owns its reference.
    EndInlineCollection(m_GameSystem);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// GUI curves use their length for alignment/wrapping, and the render queue
// owns its mapping even when the node clears its curve before drawing.
TEST_F(GuiTest, GuiTextCurveLayout)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"),
                                       0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode node = dmGui::GetNodeById(scene, "text");
    FontTextCurveKnot knots[2] = {};
    knots[0].m_OutHandle = Vector3(60, 60, 0);
    knots[1].m_Position = Vector3(180, 0, 0);
    knots[1].m_InHandle = Vector3(-60, -60, 0);
    knots[0].m_Scale = knots[1].m_Scale = 1;
    HFontTextCurve curve = FontTextCurveCreate(knots, 2, false, Vector3(0, 1, 0));
    ASSERT_NE((HFontTextCurve)0, curve);
    dmGui::SetNodeTextCurve(scene, node, curve);
    FontTextCurveRelease(curve);
    dmGui::SetNodeText(scene, node, "Alpha\nBeta\nGamma");
    GuiTextSubmitResult curved = QueueGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(3u, TextLayoutGetLineCount(curved.m_TextLayout));
    const dmRender::TestTextEntry entry = dmRender::TestGetQueuedText(m_RenderContext, 0);
    ASSERT_EQ(curve, entry.m_Curve);
    ASSERT_EQ(FontTextCurveGetLength(curve), entry.m_Width);
    ASSERT_EQ(0.0f, entry.m_Height);
    dmGui::SetNodeTextCurve(scene, node, 0);
    ASSERT_GT(FontTextCurveGetLength(curve), 180.0f);
    EndInlineCollection(m_GameSystem);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// GUI text arcs reach the renderer, ignore the stored box, and wrap at arc
// length. Changing radius/angle or restoring textbox mode refreshes layout.
TEST_F(GuiTest, GuiTextArcLayout)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"),
                                       0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode node = dmGui::GetNodeById(scene, "text");
    ASSERT_EQ(100.0f, dmGui::GetNodeTextArcRadius(scene, node));
    ASSERT_EQ(0.0f, dmGui::GetNodeTextArcAngle(scene, node));
    dmGui::SetNodeText(scene, node, "Alpha beta gamma\nDelta epsilon");
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_SIZE, Vector4(40.0f, 200.0f, 0.0f, 0.0f));
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcRadius(scene, node, 200.0f));
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcAngle(scene, node, 90.0f));
    dmGui::SetNodeLineBreak(scene, node, false);
    GuiTextSubmitResult curved = QueueGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(2u, TextLayoutGetLineCount(curved.m_TextLayout));
    const dmRender::TestTextEntry entry = dmRender::TestGetQueuedText(m_RenderContext, 0);
    ASSERT_EQ(200.0f, entry.m_ArcRadius);
    ASSERT_EQ(90.0f, entry.m_ArcAngle);
    ASSERT_EQ(0.0f, entry.m_Width);
    ASSERT_EQ(0.0f, entry.m_Height);
    Matrix4 transform = entry.m_Transform;
    EndInlineCollection(m_GameSystem);
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_SIZE, Vector4(800.0f, 1000.0f, 0.0f, 0.0f));
    GuiTextSubmitResult resized = QueueGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(curved.m_TextLayout, resized.m_TextLayout);
    ASSERT_EQ(0, CompareLastQueuedTextTransform(m_RenderContext, transform));
    EndInlineCollection(m_GameSystem);
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_SIZE, Vector4(40.0f, 200.0f, 0.0f, 0.0f));
    dmGui::SetNodeLineBreak(scene, node, true);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcRadius(scene, node, 30.0f));
    ASSERT_GT(TextLayoutGetLineCount(QueueGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout), 2u);
    ASSERT_EQ(0, CompareLastQueuedTextTransform(m_RenderContext, transform));
    EndInlineCollection(m_GameSystem);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcRadius(scene, node, 300.0f));
    ASSERT_EQ(2u, TextLayoutGetLineCount(QueueGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout));
    ASSERT_EQ(0, CompareLastQueuedTextTransform(m_RenderContext, transform));
    EndInlineCollection(m_GameSystem);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcRadius(scene, node, -300.0f));
    ASSERT_EQ(2u, TextLayoutGetLineCount(QueueGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout));
    ASSERT_NEAR(300.0f * 1.5707963267948966f, dmGui::GetNodeTextSize(scene, node).getX(), 0.001f);
    ASSERT_EQ(-300.0f, dmRender::TestGetQueuedText(m_RenderContext, dmRender::TestGetQueuedTextCount(m_RenderContext) - 1).m_ArcRadius);
    EndInlineCollection(m_GameSystem);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcAngle(scene, node, 10.0f));
    ASSERT_GT(TextLayoutGetLineCount(PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout), 2u);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcAngle(scene, node, 0.0f));
    ASSERT_GT(TextLayoutGetLineCount(PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout), 2u);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// GUI picking and link input follow visible arc/3D curve glyphs, including
// node transforms and display scaling, and angle zero restores the textbox.
TEST_F(GuiTest, GuiCurvedTextPicking)
{
    dmGui::SetDefaultResolution(m_GuiContext, 640, 480);
    dmGui::SetPhysicalResolution(m_GuiContext, 1280, 960);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameSystem::GuiComponent* component = GetGuiComponent(m_Collection);
    dmGui::HScene               scene = component->m_Scene;
    dmGui::HNode                node = dmGui::GetNodeById(scene, "text");
    dmGui::SetNodePivot(scene, node, dmGui::PIVOT_SW);
    dmGui::SetNodePosition(scene, node, Point3(150, 100, 0));
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_SIZE, Vector4(20, 20, 0, 0));
    dmGui::SetNodeText(scene, node, "<link id=docs src=https://www.defold.com>AA</link>");
    dmGui::SetNodeLineBreak(scene, node, false);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcRadius(scene, node, 200));
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcAngle(scene, node, 90));
    HTextLayout layout = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout;
    ASSERT_NE((HTextLayout)0, layout);
    const TextGlyph& glyph = TextLayoutGetGlyphs(layout)[0];
    const float      pivot = glyph.m_X + glyph.m_Width * 0.5f;
    const float      baseline = TextLayoutGetLines(layout)[0].m_Baseline;
    FontTextArc      arc;
    ASSERT_TRUE(FontPrepareTextArc(layout, 0, 0, 0, 2, layout->m_MonospacePadding, 200, 90, &arc));
    Matrix4 arc_transform;
    FontGetTextArcTransform(&arc, pivot, baseline, (float*)&arc_transform);
    Matrix4 screen = dmGui::GetNodeScreenTransform(scene, node);
    Vector4 point = screen * arc_transform * Point3(pivot, baseline + 2, 0);
    ASSERT_TRUE(dmGui::PickNode(scene, node, point.getX(), point.getY()));
    const Vector4 origin = screen * Point3(0, 0, 0);
    ASSERT_FALSE(dmGui::PickNode(scene, node, origin.getX(), origin.getY()));

    FontTextCurveKnot knots[2] = {};
    knots[0].m_OutHandle = Vector3(40, 0, 40);
    knots[0].m_Position = Vector3(0, 80, 0);
    knots[1].m_Position = Vector3(120, 80, 120);
    knots[1].m_InHandle = Vector3(-40, 0, -40);
    knots[0].m_Scale = knots[1].m_Scale = 1;
    HFontTextCurve curve = FontTextCurveCreate(knots, 2, false, Vector3(0, 1, 0));
    ASSERT_NE((HFontTextCurve)0, curve);
    dmGui::SetNodeTextCurve(scene, node, curve);
    FontTextCurveRelease(curve);
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_ROTATION, Vector4(Quat::rotationY(0.2f)));
    screen = dmGui::GetNodeScreenTransform(scene, node);
    point = screen * FontTextCurveGetTransform(curve, pivot, baseline) * Point3(pivot, baseline + 2, 0);
    ASSERT_TRUE(dmGui::PickNode(scene, node, point.getX(), point.getY()));
    dmGameObject::AcquireInputFocus(m_Collection, go);
    dmGameObject::InputAction action = {};
    action.m_PositionSet = 1;
    action.m_X = point.getX();
    action.m_Y = point.getY();
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &action, 1));
    ASSERT_EQ(dmHashString64("docs"), component->m_HoveredLayoutObject.m_ObjectId);

    dmGui::SetNodeTextCurve(scene, node, 0);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcAngle(scene, node, 0));
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_ROTATION, Vector4(Quat(0, 0, 0, 1)));
    ASSERT_TRUE(dmGui::PickNode(scene, node, origin.getX() + 2, origin.getY() + 2));
    ASSERT_FALSE(dmGui::PickNode(scene, node, point.getX(), point.getY()));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, GuiPreparedTextLayoutInvalidation)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::GuiComponent* gui_component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0, gui_component);

    dmGui::HScene scene = gui_component->m_Scene;
    dmGui::HNode node = dmGui::GetNodeById(scene, "text");
    ASSERT_NE((dmGui::HNode)0, node);

    dmGameSystem::FontResource* dynamic_font_resource = (dmGameSystem::FontResource*) dmGui::GetNodeFont(scene, node);
    ASSERT_NE((void*)0, dynamic_font_resource);

    dmGui::TextLayout text_layout = {};
    dmGui::GetNodeTextLayout(scene, node, &text_layout);
    ASSERT_EQ((HTextLayout)0, text_layout.m_Handle);

    GuiTextSubmitResult initial = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(1u, initial.m_TextEntryCount);
    ASSERT_NE((HTextLayout)0, initial.m_TextLayout);
    ASSERT_EQ(0u, initial.m_TextBufferSize);
    ASSERT_EQ(dmHashString64("/gui/font_valid.ttf"), GetTextLayoutGlyphFontPathHash(dynamic_font_resource, initial.m_TextLayout));

    dmGui::GetNodeTextLayout(scene, node, &text_layout);
    CheckDrawLayout(text_layout.m_Handle, initial.m_TextLayout);

    GuiTextSubmitResult repeated = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(initial.m_TextLayout, repeated.m_TextLayout);

    dmGui::SetNodeText(scene, node, "Cache me differently");
    GuiTextSubmitResult text_changed = PrepareChangedGuiLayout(m_GameSystem, m_Collection, initial.m_TextLayout);
    ASSERT_EQ(1u, text_changed.m_TextEntryCount);
    ASSERT_EQ(0u, text_changed.m_TextBufferSize);

    Vector4 size = dmGui::GetNodeProperty(scene, node, dmGui::PROPERTY_SIZE);
    size.setX(size.getX() + 32.0f);
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_SIZE, size);
    GuiTextSubmitResult width_changed = PrepareChangedGuiLayout(m_GameSystem, m_Collection, text_changed.m_TextLayout);

    dmGui::SetNodeLineBreak(scene, node, false);
    GuiTextSubmitResult line_break_changed = PrepareChangedGuiLayout(m_GameSystem, m_Collection, width_changed.m_TextLayout);

    dmGui::SetNodeTextLeading(scene, node, 1.5f);
    GuiTextSubmitResult leading_changed = PrepareChangedGuiLayout(m_GameSystem, m_Collection, line_break_changed.m_TextLayout);

    dmGui::SetNodeTextTracking(scene, node, 0.5f);
    GuiTextSubmitResult tracking_changed = PrepareChangedGuiLayout(m_GameSystem, m_Collection, leading_changed.m_TextLayout);

    Vector4 position = dmGui::GetNodeProperty(scene, node, dmGui::PROPERTY_POSITION);
    position.setX(position.getX() + 10.0f);
    position.setY(position.getY() - 5.0f);
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_POSITION, position);

    Vector4 color = dmGui::GetNodeProperty(scene, node, dmGui::PROPERTY_COLOR);
    color.setXYZ(Vector3(0.25f, 0.5f, 0.75f));
    color.setW(0.8f);
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_COLOR, color);

    GuiTextSubmitResult transform_color_changed = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(tracking_changed.m_TextLayout, transform_color_changed.m_TextLayout);

    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeFont(scene, node, "secondary_font"));
    GuiTextSubmitResult font_changed = PrepareChangedGuiLayout(m_GameSystem, m_Collection, transform_color_changed.m_TextLayout);

    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeFont(scene, node, "dynamic_font"));
    GuiTextSubmitResult dynamic_font_changed = PrepareChangedGuiLayout(m_GameSystem, m_Collection, font_changed.m_TextLayout);

    uint32_t dynamic_font_version = dmGameSystem::ResFontGetVersion(dynamic_font_resource);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/gui/font_dyn_glyph_bank_test_1.fontc", 0));
    ASSERT_EQ(dynamic_font_version + 1, dmGameSystem::ResFontGetVersion(dynamic_font_resource));

    PrepareChangedGuiLayout(m_GameSystem, m_Collection, dynamic_font_changed.m_TextLayout);

    dmGui::SetNodeText(scene, node, "");
    GuiTextSubmitResult empty_text = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(0u, empty_text.m_TextEntryCount);
    ASSERT_EQ((HTextLayout)0, empty_text.m_TextLayout);
    ASSERT_EQ(0u, empty_text.m_TextBufferSize);

    dmGui::GetNodeTextLayout(scene, node, &text_layout);
    ASSERT_EQ((HTextLayout)0, text_layout.m_Handle);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, GuiPreparedTextLayoutLifecycle)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::GuiComponent* gui_component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0, gui_component);

    dmGui::HScene scene = gui_component->m_Scene;
    dmGui::HNode node = dmGui::GetNodeById(scene, "text");
    ASSERT_NE((dmGui::HNode)0, node);

    GuiTextSubmitResult initial = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_NE((HTextLayout)0, initial.m_TextLayout);

    dmGui::TextLayout text_layout = {};
    dmGui::GetNodeTextLayout(scene, node, &text_layout);
    CheckDrawLayout(text_layout.m_Handle, initial.m_TextLayout);

    dmGui::HNode cloned_node = 0;
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::CloneNode(scene, node, &cloned_node));
    ASSERT_NE((dmGui::HNode)0, cloned_node);

    dmGui::TextLayout cloned_text_layout = {};
    dmGui::GetNodeTextLayout(scene, cloned_node, &cloned_text_layout);
    ASSERT_EQ((HTextLayout)0, cloned_text_layout.m_Handle);

    dmGui::DeleteNode(scene, cloned_node);
    dmGui::ClearNodes(scene);
    ASSERT_EQ(0u, dmGui::GetNodeCount(scene));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, GuiSelectedBaseStyle)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode  node = dmGui::GetNodeById(scene, "text");
    ASSERT_EQ(dmHashString64("default"), dmGui::GetNodeTextStyle(scene, node));
    dmGui::SetNodeText(scene, node, "A<color=#ff0000>B</color>");
    dmGui::SetNodeTextStyle(scene, node, dmHashString64("link"));
    HTextLayout layout = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout;
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_EQ(dmHashString64("link"), GetGuiTextLayout(scene, node)->m_BaseStyleName);
    ASSERT_GT(TextLayoutGetDecorationCount(layout), 0u);
    const float         color[] = { 1.0f, 1.0f, 1.0f, 1.0f };
    TextGlyphRenderData data;
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[1], color, &data, true);
    ASSERT_EQ(1.0f, data.m_FaceColors.m_BottomLeft[0]);
    ASSERT_EQ(0.0f, data.m_FaceColors.m_BottomLeft[1]);
    dmGui::SetNodeTextStyle(scene, node, 0);
    layout = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout;
    ASSERT_EQ((dmhash_t)0, GetGuiTextLayout(scene, node)->m_BaseStyleName);
    ASSERT_EQ(0u, TextLayoutGetDecorationCount(layout));
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[1], color, &data, true);
    ASSERT_EQ(1.0f, data.m_FaceColors.m_BottomLeft[0]);
    ASSERT_EQ(0.0f, data.m_FaceColors.m_BottomLeft[1]);
    dmGui::SetNodeTextStyle(scene, node, dmHashString64("missing"));
    layout = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout;
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_EQ(0u, TextLayoutGetDecorationCount(layout));

    // A replacement font can remove a selected name, then restore it later.
    dmGui::SetNodeTextStyle(scene, node, dmHashString64("link"));
    dmGameSystem::FontResource* font = (dmGameSystem::FontResource*)dmGui::GetNodeFont(scene, node);
    dmRenderDDF::FontMap        replacement = *font->m_DDF;
    replacement.m_Styles.m_Count = 1;
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&replacement, dmRenderDDF::FontMap::m_DDFDescriptor, buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64("/gui/font_dyn_glyph_bank_test_1.fontc"), buffer.Begin(), buffer.Size()));
    layout = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout;
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_EQ(dmHashString64("link"), GetGuiTextLayout(scene, node)->m_BaseStyleName);
    ASSERT_EQ(0u, TextLayoutGetDecorationCount(layout));
    ASSERT_EQ(layout, PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/gui/font_dyn_glyph_bank_test_1.fontc", 0));
    layout = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout;
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_GT(TextLayoutGetDecorationCount(layout), 0u);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, GuiPreparedRichTextLayout)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::GuiComponent* gui_component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0, gui_component);

    dmGui::HScene scene = gui_component->m_Scene;
    dmGui::HNode  node = dmGui::GetNodeById(scene, "text");
    ASSERT_NE((dmGui::HNode)0, node);

    dmGui::SetNodeText(scene, node, "Plain <color=#ff8040>orange</color> and <size=24>large</size>.");
    GuiTextSubmitResult rich_text = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(1u, rich_text.m_TextEntryCount);
    ASSERT_NE((HTextLayout)0, rich_text.m_TextLayout);
    ASSERT_EQ(0u, rich_text.m_TextBufferSize);
    ASSERT_EQ(23u, TextLayoutGetGlyphCount(rich_text.m_TextLayout));
    ASSERT_TRUE(((TextLayout*)rich_text.m_TextLayout)->m_UseRichText);
    const TextGlyph* glyphs = TextLayoutGetGlyphs(rich_text.m_TextLayout);
    ASSERT_NE(glyphs[0].m_MarkupSpanIndex, glyphs[6].m_MarkupSpanIndex);
    ASSERT_GT(glyphs[17].m_RenderScale, glyphs[0].m_RenderScale);

    const char malformed_source[] = "<color=#ff8040>A</size>";
    dmGui::SetNodeText(scene, node, malformed_source);
    GuiTextSubmitResult malformed_text = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(1u, malformed_text.m_TextEntryCount);
    ASSERT_NE((HTextLayout)0, malformed_text.m_TextLayout);
    ASSERT_EQ(0u, malformed_text.m_TextBufferSize);
    ASSERT_EQ(sizeof(malformed_source) - 1, TextLayoutGetGlyphCount(malformed_text.m_TextLayout));
    ASSERT_TRUE(((TextLayout*)malformed_text.m_TextLayout)->m_UseRichText);
    const TextGlyph* malformed_glyphs = TextLayoutGetGlyphs(malformed_text.m_TextLayout);
    ASSERT_EQ((uint32_t)'<', malformed_glyphs[0].m_Codepoint);
    ASSERT_EQ((uint32_t)'>', malformed_glyphs[TextLayoutGetGlyphCount(malformed_text.m_TextLayout) - 1].m_Codepoint);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, GuiLayoutObjectsAreCurrentOnDemand)
{
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_layout_objects_on_demand.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    bool tests_done = false;
    // Rendering would populate the cache and hide failures in the on-demand script path.
    WaitForTestsDone(10, false, &tests_done);
    ASSERT_TRUE(tests_done);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verifies GUI sprite positions match rendering across pivots, wrapping, RTL, legacy padding, and cached pivot changes (#13397).
TEST_P(GuiLayoutObjectPivotTest, SpritePositionMatchesRender)
{
    dmGui::SetDefaultResolution(m_GuiContext, 640, 480);
    dmGui::SetPhysicalResolution(m_GuiContext, 640, 480);
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    dmGameSystem::FontResource* font_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/gui/font_valid_font.fontc", (void**)&font_resource));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(layout_object_text_cases); ++i)
    {
        lua_pushstring(L, GetParam());
        lua_setglobal(L, "layout_object_pivot");
        SetLayoutObjectTextCase(L, layout_object_text_cases[i], font_resource);
        dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/layout_object_pivot.goc", dmHashString64("/go"));
        ASSERT_NE(0, go);
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
        dmGui::HNode node = dmGui::GetNodeById(scene, "text");
        HTextLayout layout = QueueGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout;
        ASSERT_NE((HTextLayout)0, layout);
        ASSERT_GE(TextLayoutGetLineCount(layout), layout_object_text_cases[i].m_MinLineCount);
        CheckLayoutObjectRenderPosition(L, m_RenderContext, GetGuiTextLayout(scene, node), Point3(320.0f, 240.0f, 0.0f), strcmp(GetParam(), "NW") == 0);
        EndInlineCollection(m_GameSystem);

        lua_pushstring(L, strcmp(GetParam(), "NW") == 0 ? "CENTER" : "NW");
        lua_setglobal(L, "layout_object_pivot");
        dmMessage::URL url;
        dmMessage::ResetURL(&url);
        url.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
        url.m_Path = dmHashString64("/go");
        url.m_Fragment = dmHashString64("gui");
        ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(&url, &url, dmHashString64("sample"), 0, 0, 0, 0, 0, 0));
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        ASSERT_EQ(layout, QueueGuiAndGetTextLayout(m_GameSystem, m_Collection).m_TextLayout);
        CheckLayoutObjectRenderPosition(L, m_RenderContext, GetGuiTextLayout(scene, node), Point3(320.0f, 240.0f, 0.0f), strcmp(GetParam(), "NW") != 0);
        EndInlineCollection(m_GameSystem);
        DeleteInstance(m_Collection, go);
    }
    dmResource::Release(m_Factory, font_resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

INSTANTIATE_TEST_CASE_P(AllPivots, GuiLayoutObjectPivotTest, jc_test_values_in(layout_object_pivots));

TEST_F(GuiTest, GuiRichTextLinkInteraction)
{
    const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    dmGui::SetDefaultResolution(m_GuiContext, 640, 480);
    dmGui::SetPhysicalResolution(m_GuiContext, 640, 480);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::GuiComponent* gui_component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0, gui_component);
    dmGui::HNode node = dmGui::GetNodeById(gui_component->m_Scene, "text");
    ASSERT_NE((dmGui::HNode)0, node);
    dmGui::SetNodeText(gui_component->m_Scene, node, "<link id=docs src=https://www.defold.com>Link</link>");

    GuiTextSubmitResult initial = QueueGuiAndGetTextLayout(m_GameSystem, m_Collection);
    HTextLayout layout = GetGuiTextLayout(gui_component->m_Scene, node);
    CheckDrawLayout(layout, initial.m_TextLayout);
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_EQ(1u, TextLayoutGetObjectCount(layout));
    ASSERT_EQ(1u, TextLayoutGetDecorationCount(layout));

    TextGlyphRenderData before = {};
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[0], white, &before, true);

    dmGameObject::AcquireInputFocus(m_Collection, go);
    dmGameObject::InputAction input_action = {};
    input_action.m_PositionSet = 1;
    input_action.m_X = 307.0f;
    input_action.m_Y = 240.0f;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));

    TextGlyphRenderData hovered = {};
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[0], white, &hovered, true);
    ASSERT_NE(before.m_FaceColors.m_BottomLeft[0], hovered.m_FaceColors.m_BottomLeft[0]);
    ASSERT_EQ(0u, TextLayoutGetDecorationCount(layout));
    ASSERT_NEAR(0.25f, dmGui::GetNodeProperty(gui_component->m_Scene, node, dmGui::PROPERTY_COLOR).getX(), 0.0001f);

    // The queued frame still has the original underline after hovering.
    ASSERT_EQ(1u, TextLayoutGetDecorationCount(initial.m_TextLayout));
    EndInlineCollection(m_GameSystem);
    GuiTextSubmitResult next = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(0u, TextLayoutGetDecorationCount(next.m_TextLayout));

    for (float x = 307.0f; x <= 333.0f; x += 0.25f)
    {
        input_action.m_X = x;
        ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
        ASSERT_EQ(layout, gui_component->m_HoveredLayoutObject.m_Layout);
        ASSERT_EQ(0u, TextLayoutGetDecorationCount(layout));
    }

    input_action.m_X = 500.0f;
    input_action.m_Y = 400.0f;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));

    TextGlyphRenderData unhovered = {};
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[0], white, &unhovered, true);
    ASSERT_NEAR(before.m_FaceColors.m_BottomLeft[0], unhovered.m_FaceColors.m_BottomLeft[0], 0.0001f);
    ASSERT_EQ(1u, TextLayoutGetDecorationCount(layout));
    ASSERT_NEAR(0.5f, dmGui::GetNodeProperty(gui_component->m_Scene, node, dmGui::PROPERTY_COLOR).getX(), 0.0001f);

    input_action.m_X = 307.0f;
    input_action.m_Y = 240.0f;
    input_action.m_Pressed = 1;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_EQ(0u, TextLayoutGetDecorationCount(layout));
    input_action.m_Pressed = 0;
    input_action.m_Released = 1;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_STREQ("clicked", dmGui::GetNodeText(gui_component->m_Scene, node));

    const char sprite_markup[] = "<sprite id=icon src=/icon.png width=32px height=32px/>";
    dmGui::SetNodeText(gui_component->m_Scene, node, sprite_markup);
    GuiTextSubmitResult sprite = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    layout = GetGuiTextLayout(gui_component->m_Scene, node);
    CheckDrawLayout(layout, sprite.m_TextLayout);
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_EQ(1u, TextLayoutGetObjectCount(layout));
    ASSERT_EQ(dmHashString64("sprite"), TextLayoutGetObjects(layout)[0].m_Tag);

    input_action = {};
    input_action.m_PositionSet = 1;
    input_action.m_X = 320.0f;
    input_action.m_Y = 240.0f;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_NEAR(0.5f, dmGui::GetNodeProperty(gui_component->m_Scene, node, dmGui::PROPERTY_COLOR).getX(), 0.0001f);

    input_action.m_Pressed = 1;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    input_action.m_Pressed = 0;
    input_action.m_Released = 1;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_STREQ(sprite_markup, dmGui::GetNodeText(gui_component->m_Scene, node));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, GuiRichTextLinkTargetFontReload)
{
    dmGui::SetDefaultResolution(m_GuiContext, 640, 480);
    dmGui::SetPhysicalResolution(m_GuiContext, 640, 480);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::GuiComponent* gui_component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0, gui_component);
    dmGui::HNode node = dmGui::GetNodeById(gui_component->m_Scene, "text");
    ASSERT_NE((dmGui::HNode)0, node);
    dmGui::SetNodeText(gui_component->m_Scene, node, "<link id=docs src=https://www.defold.com>Link</link>");

    GuiTextSubmitResult initial = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    HTextLayout layout = GetGuiTextLayout(gui_component->m_Scene, node);
    CheckDrawLayout(layout, initial.m_TextLayout);

    dmGameSystem::FontResource* font_resource = (dmGameSystem::FontResource*)dmGui::GetNodeFont(gui_component->m_Scene, node);
    ASSERT_NE((void*)0, font_resource);
    const uint32_t font_version = dmGameSystem::ResFontGetVersion(font_resource);

    dmGameObject::AcquireInputFocus(m_Collection, go);
    dmGameObject::InputAction input_action = {};
    input_action.m_PositionSet = 1;
    input_action.m_X = 307.0f;
    input_action.m_Y = 240.0f;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_EQ(layout, gui_component->m_HoveredLayoutObject.m_Layout);
    ASSERT_EQ(font_resource, gui_component->m_HoveredLayoutObject.m_FontResource);
    ASSERT_EQ(font_version, gui_component->m_HoveredLayoutObject.m_FontVersion);

    input_action.m_Pressed = 1;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_EQ(layout, gui_component->m_PressedLayoutObject.m_Layout);
    ASSERT_EQ(font_version, gui_component->m_PressedLayoutObject.m_FontVersion);

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/gui/font_dyn_glyph_bank_test_1.fontc", 0));
    ASSERT_EQ(font_version + 1, dmGameSystem::ResFontGetVersion(font_resource));
    ASSERT_EQ(layout, gui_component->m_HoveredLayoutObject.m_Layout);
    ASSERT_EQ(layout, gui_component->m_PressedLayoutObject.m_Layout);

    input_action.m_X = 500.0f;
    input_action.m_Y = 400.0f;
    input_action.m_Pressed = 0;
    input_action.m_Released = 1;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_EQ((HTextLayout)0, gui_component->m_HoveredLayoutObject.m_Layout);
    ASSERT_EQ((HTextLayout)0, gui_component->m_PressedLayoutObject.m_Layout);
    ASSERT_NEAR(0.5f, dmGui::GetNodeProperty(gui_component->m_Scene, node, dmGui::PROPERTY_COLOR).getX(), 0.0001f);

    input_action.m_X = 307.0f;
    input_action.m_Y = 240.0f;
    input_action.m_Released = 0;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_NE((HTextLayout)0, gui_component->m_HoveredLayoutObject.m_Layout);
    ASSERT_NE(layout, gui_component->m_HoveredLayoutObject.m_Layout);
    ASSERT_EQ(font_resource, gui_component->m_HoveredLayoutObject.m_FontResource);
    ASSERT_EQ(font_version + 1, gui_component->m_HoveredLayoutObject.m_FontVersion);
    ASSERT_NEAR(0.25f, dmGui::GetNodeProperty(gui_component->m_Scene, node, dmGui::PROPERTY_COLOR).getX(), 0.0001f);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, GuiRichTextLinkInteractionUsesRenderLayerOrder)
{
    dmGui::SetDefaultResolution(m_GuiContext, 640, 480);
    dmGui::SetPhysicalResolution(m_GuiContext, 640, 480);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::GuiComponent* gui_component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0, gui_component);
    dmGui::HScene scene = gui_component->m_Scene;
    dmGui::HNode  front = dmGui::GetNodeById(scene, "text");
    ASSERT_NE((dmGui::HNode)0, front);
    const char* front_text = "<link id=docs src=https://www.defold.com role=front>Link</link>";
    const char* back_text  = "<link id=docs src=https://www.defold.com role=back>Link</link>";
    dmGui::SetNodeText(scene, front, front_text);

    dmGui::HNode back = 0;
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::CloneNode(scene, front, &back));
    ASSERT_NE((dmGui::HNode)0, back);
    dmGui::SetNodeText(scene, back, back_text);

    ASSERT_EQ(dmGui::RESULT_OK, dmGui::AddLayer(scene, "front"));
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeLayer(scene, front, "front"));
    dmGui::MoveNodeBelow(scene, front, back);
    ASSERT_GT(dmGui::GetNodeLayerIndex(scene, front), dmGui::GetNodeLayerIndex(scene, back));

    GuiTextSubmitResult prepared = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_EQ(2u, prepared.m_TextEntryCount);

    dmGameObject::AcquireInputFocus(m_Collection, go);
    dmGameObject::InputAction input_action = {};
    input_action.m_PositionSet = 1;
    input_action.m_X = 307.0f;
    input_action.m_Y = 240.0f;

    dmGui::SetNodeVisible(scene, front, false);
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_NE((HTextLayout)0, gui_component->m_HoveredLayoutObject.m_Layout);
    ASSERT_STREQ(back_text, TextLayoutGetObjectSource(gui_component->m_HoveredLayoutObject.m_Layout));

    dmGui::SetNodeVisible(scene, front, true);
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_NE((HTextLayout)0, gui_component->m_HoveredLayoutObject.m_Layout);
    ASSERT_STREQ(front_text, TextLayoutGetObjectSource(gui_component->m_HoveredLayoutObject.m_Layout));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, GuiRichTextAnimationAdvances)
{
    const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::GuiComponent* gui_component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0, gui_component);
    dmGui::HNode node = dmGui::GetNodeById(gui_component->m_Scene, "text");
    ASSERT_NE((dmGui::HNode)0, node);
    dmGui::SetNodeText(gui_component->m_Scene, node, "<wave amplitude=4 hz=1 fit=span>Wave</wave>");

    GuiTextSubmitResult initial = QueueGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_NE((HTextLayout)0, initial.m_TextLayout);
    TextGlyphRenderData before = {};
    TextLayoutGetGlyphRenderData(initial.m_TextLayout, TextLayoutGetGlyphs(initial.m_TextLayout)[0], white, &before, true);

    m_UpdateContext.m_DT = 0.25f;
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    TextGlyphRenderData after = {};
    TextLayoutGetGlyphRenderData(initial.m_TextLayout, TextLayoutGetGlyphs(initial.m_TextLayout)[0], white, &after, true);
    ASSERT_EQ(before.m_OffsetY, after.m_OffsetY);
    EndInlineCollection(m_GameSystem);

    GuiTextSubmitResult next = PrepareGuiAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_NE((HTextLayout)0, next.m_TextLayout);
    TextLayoutGetGlyphRenderData(next.m_TextLayout, TextLayoutGetGlyphs(next.m_TextLayout)[0], white, &after, true);
    ASSERT_NE(before.m_OffsetY, after.m_OffsetY);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A synchronous reload invalidates the captured font map. Skip its draw
// and let the next update animate the text with the replacement font.
TEST_F(GuiTest, ReloadFontAfterCapture)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go")));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode node = dmGui::GetNodeById(scene, "text");
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeFont(scene, node, "secondary_font"));
    dmGui::SetNodeText(scene, node, "<wave amplitude=4 hz=1>AB</wave>");
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    CaptureInlineFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT);
    dmGui::TextLayout original = {};
    dmGui::GetNodeTextLayout(scene, node, &original);
    ASSERT_NE((HTextLayout)0, original.m_Handle);

    // Two reloads can put the new map at the same address as the original.
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/gui/font_valid_font.fontc", 0));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/gui/font_valid_font.fontc", 0));
    dmGraphics::ResetDrawCount();
    ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, 0, m_UpdateContext.m_DT, 0));
    ASSERT_EQ(0u, dmRender::TestGetQueuedTextCount(m_RenderContext));
    ASSERT_TRUE(dmGameSystem::PostUpdate(m_GameSystem, m_Collection));
    dmGameSystem::EndRender(m_GameSystem);
    ASSERT_EQ(0u, dmGraphics::GetDrawCount());

    // Update must replace the stale layout before advancing its animation.
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    dmGui::TextLayout updated = {};
    dmGui::GetNodeTextLayout(scene, node, &updated);
    ASSERT_NE((HTextLayout)0, updated.m_Handle);
    ASSERT_NE(original.m_Key, updated.m_Key);
    DrawAndInspectInlineCollection(m_GameSystem, m_Collection);
    CheckDrawLayout(updated.m_Handle, GetSingleQueuedLayout(m_RenderContext));
    ASSERT_EQ(1u, dmGraphics::GetDrawCount());
    EndInlineCollection(m_GameSystem);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A hidden node can switch to animated text between draws. Its first animation
// tick must run during update even when the previous layout was static.
TEST_F(GuiTest, AnimateTextBeforeNextCapture)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go")));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode node = dmGui::GetNodeById(scene, "text");
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeFont(scene, node, "secondary_font"));
    dmGui::PrepareNodeTextLayout(scene, node);
    HTextLayout initial = GetGuiTextLayout(scene, node);
    ASSERT_NE((HTextLayout)0, initial);
    ASSERT_TRUE(initial->m_IsFrozen);

    dmGui::SetNodeVisible(scene, node, false);
    dmGui::SetNodeText(scene, node, "<wave amplitude=2 hz=1>AB</wave>");
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    HTextLayout animated = GetGuiTextLayout(scene, node);
    ASSERT_NE((HTextLayout)0, animated);
    ASSERT_TRUE(animated->m_HasAnimatedEffects);
    ASSERT_NEAR(m_UpdateContext.m_DT, animated->m_ElapsedTime, 0.000001);
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A style change must replace the node's cached layout without modifying the
// text already captured for the current frame.
TEST_F(GuiTest, ReplaceSharedTextStyleAfterCapture)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_NE((dmGameObject::HInstance)0, Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go")));
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode node = dmGui::GetNodeById(scene, "text");
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeFont(scene, node, "secondary_font"));
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    CaptureInlineFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT);

    HTextLayout captured = GetGuiTextLayout(scene, node);
    ASSERT_NE((HTextLayout)0, captured);
    ASSERT_TRUE(captured->m_IsFrozen);
    const char style[] = "<ul>";
    ASSERT_TRUE(FontCollectionSetNamedStyleMarkup(captured->m_FontCollection, dmHashString64("default"), style, sizeof(style) - 1, 0));
    dmGui::PrepareNodeTextLayout(scene, node);

    HTextLayout replacement = GetGuiTextLayout(scene, node);
    ASSERT_NE((HTextLayout)0, replacement);
    ASSERT_NE(captured, replacement);
    ASSERT_GT(TextLayoutGetDecorationCount(replacement), 0u);
    ASSERT_FALSE(TextLayoutRefreshObjectStyles(captured));
    ASSERT_EQ(0u, TextLayoutGetDecorationCount(captured));
    DrawTextFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT, captured);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, GuiPreparedTextLayoutDestroyedBeforeDraw)
{
    // Clearing the node's layout after capture must leave the draw layout alive.
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    CaptureInlineFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT);

    dmGameSystem::GuiComponent* gui_component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0, gui_component);

    dmGui::HScene scene = gui_component->m_Scene;
    dmGui::HNode node = dmGui::GetNodeById(scene, "text");
    ASSERT_NE((dmGui::HNode)0, node);

    HTextLayout layout = GetGuiTextLayout(scene, node);
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_TRUE(layout->m_IsFrozen);

    dmGui::TextLayout cleared_layout = {};
    dmGui::SetNodeTextLayout(scene, node, cleared_layout);

    DrawTextFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT, layout);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Arc controls reach the render entry, preserve explicit newlines, update wrapping, and reject invalid values.
TEST_F(LabelComponentTest, LabelArcProperties)
{
    const dmhash_t label_id = dmHashString64("label");
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/valid_label.goc", dmHashString64("/go"),
                                       0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    dmGameObject::PropertyOptions options;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, label_id, dmHashString64("text"), options,
                                                                          dmGameObject::PropertyVar("AA\nAA")));
    HTextLayout straight = PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_NE((HTextLayout)0, straight);
    ASSERT_EQ(2u, TextLayoutGetLineCount(straight));
    const char* names[] = { "arc_radius", "arc_angle" };
    const float defaults[] = { 100.0f, 0.0f };
    const float authored[] = { 200.0f, 120.0f };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(names); ++i)
    {
        const dmhash_t property = dmHashString64(names[i]);
        dmGameObject::PropertyDesc desc;
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, label_id, property, options, desc));
        ASSERT_EQ(defaults[i], desc.m_Variant.m_Number);
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, label_id, property, options,
                                                                              dmGameObject::PropertyVar(authored[i])));
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, label_id, property, options, desc));
        ASSERT_EQ(authored[i], desc.m_Variant.m_Number);
    }

    DrawAndInspectInlineCollection(m_GameSystem, m_Collection);
    ASSERT_EQ(straight, GetSingleQueuedLayout(m_RenderContext));
    const dmRender::TestTextEntry entry = dmRender::TestGetQueuedText(m_RenderContext, 0);
    ASSERT_EQ(authored[0], entry.m_ArcRadius);
    ASSERT_EQ(authored[1], entry.m_ArcAngle);
    const Matrix4 transform = entry.m_Transform;
    ASSERT_GT(entry.m_FrustumCullingRadiusSq, 200.0f * 200.0f);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE,
              dmGameObject::SetProperty(go, label_id, dmHashString64("arc_angle"), options, dmGameObject::PropertyVar(361.0f)));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE,
              dmGameObject::SetProperty(go, label_id, dmHashString64("arc_angle"), options, dmGameObject::PropertyVar(-1.0f)));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE,
              dmGameObject::SetProperty(go, label_id, dmHashString64("arc_radius"), options, dmGameObject::PropertyVar(INFINITY)));
    EndInlineCollection(m_GameSystem);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("text"), options, dmGameObject::PropertyVar("Alpha beta gamma\nDelta epsilon")));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("size"), options, dmGameObject::PropertyVar(Vector3(40.0f, 100.0f, 0.0f))));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("line_break"), options, dmGameObject::PropertyVar(true)));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("arc_radius"), options, dmGameObject::PropertyVar(30.0f)));
    HTextLayout curved = QueueLabelAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_GT(TextLayoutGetLineCount(curved), 2u);
    ASSERT_EQ(0, CompareLastQueuedTextTransform(m_RenderContext, transform));
    EndInlineCollection(m_GameSystem);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("line_break"), options, dmGameObject::PropertyVar(false)));
    ASSERT_EQ(2u, TextLayoutGetLineCount(PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection)));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("line_break"), options, dmGameObject::PropertyVar(true)));
    ASSERT_GT(TextLayoutGetLineCount(PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection)), 2u);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("arc_radius"), options, dmGameObject::PropertyVar(200.0f)));
    ASSERT_EQ(2u, TextLayoutGetLineCount(QueueLabelAndGetTextLayout(m_GameSystem, m_Collection)));
    ASSERT_EQ(0, CompareLastQueuedTextTransform(m_RenderContext, transform));
    EndInlineCollection(m_GameSystem);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("arc_radius"), options, dmGameObject::PropertyVar(-200.0f)));
    ASSERT_EQ(2u, TextLayoutGetLineCount(PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection)));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("arc_angle"), options, dmGameObject::PropertyVar(15.0f)));
    ASSERT_GT(TextLayoutGetLineCount(PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection)), 2u);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("arc_angle"), options, dmGameObject::PropertyVar(0.0f)));
    HTextLayout wrapped = PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_GT(TextLayoutGetLineCount(wrapped), 2u);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("arc_angle"), options, dmGameObject::PropertyVar(90.0f)));
    ASSERT_EQ(2u, TextLayoutGetLineCount(PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection)));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Arc angle animations clamp easing overshoot instead of freezing at the last valid value.
TEST_F(LabelComponentTest, LabelArcAngleOvershoot)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/valid_label.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    dmGameObject::PropertyOptions options;
    const dmhash_t                component = dmHashString64("label");
    const dmhash_t                property = dmHashString64("arc_angle");
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, component, property, options, dmGameObject::PropertyVar(0.0f)));
    const float     endpoints[] = { 360.0f, 0.0f };
    dmEasing::Curve easing;
    easing.type = dmEasing::TYPE_OUTBACK;
    for (uint32_t endpoint = 0; endpoint < DM_ARRAY_SIZE(endpoints); ++endpoint)
    {
        const float               from = endpoint ? endpoints[endpoint - 1] : 0.0f;
        dmGameObject::PropertyVar to(endpoints[endpoint]);
        ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
                  dmGameObject::Animate(m_Collection, go, component, property, dmGameObject::PLAYBACK_ONCE_FORWARD, to, easing, 1.0f, 0.0f, 0, 0, 0));
        m_UpdateContext.m_DT = 0.2f;
        for (uint32_t i = 0; i < 5; ++i)
        {
            ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
            dmGameObject::PropertyDesc desc;
            ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, component, property, options, desc));
            const float expected = dmMath::Clamp(from + (endpoints[endpoint] - from) * dmEasing::GetValue(easing, (i + 1) * 0.2f), 0.0f, 360.0f);
            EXPECT_NEAR(expected, desc.m_Variant.m_Number, 0.001f);
        }
    }
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_UNSUPPORTED_VALUE,
              dmGameObject::SetProperty(go, component, property, options, dmGameObject::PropertyVar(361.0f)));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Labels apply all four blend modes to their render objects, including after resource reloads.
TEST_F(LabelComponentTest, BlendModes)
{
    const char* path = "/label/valid.labelc";
    dmGameSystem::LabelResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&resource));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/link_hover.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    const dmGameSystemDDF::LabelDesc::BlendMode modes[] = { dmGameSystemDDF::LabelDesc::BLEND_MODE_ALPHA, dmGameSystemDDF::LabelDesc::BLEND_MODE_ADD, dmGameSystemDDF::LabelDesc::BLEND_MODE_MULT, dmGameSystemDDF::LabelDesc::BLEND_MODE_SCREEN };
    const dmGraphics::BlendFactor source_factors[] = { dmGraphics::BLEND_FACTOR_ONE, dmGraphics::BLEND_FACTOR_ONE, dmGraphics::BLEND_FACTOR_DST_COLOR, dmGraphics::BLEND_FACTOR_ONE_MINUS_DST_COLOR };
    const dmGraphics::BlendFactor destination_factors[] = { dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, dmGraphics::BLEND_FACTOR_ONE, dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, dmGraphics::BLEND_FACTOR_ONE };
    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(modes); ++i)
    {
        dmGameSystemDDF::LabelDesc replacement = *resource->m_DDF;
        replacement.m_BlendMode = modes[i];
        dmArray<uint8_t> buffer;
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&replacement, dmGameSystemDDF::LabelDesc::m_DDFDescriptor, buffer));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));

        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_BACK_TO_FRONT);
        ASSERT_EQ(1u, dmRender::TestGetTextRenderObjectCount(context));
        const dmRender::RenderObject& ro = dmRender::TestGetTextRenderObject(context, 0);
        ASSERT_TRUE(ro.m_SetBlendFactors);
        ASSERT_GT(ro.m_VertexCount, 0u);
        ASSERT_EQ(source_factors[i], ro.m_SourceBlendFactor);
        ASSERT_EQ(destination_factors[i], ro.m_DestinationBlendFactor);
        dmGraphics::Flip(m_GraphicsContext);
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, path, 0));
    dmResource::Release(m_Factory, resource);
}

TEST_F(LabelComponentTest, LabelTextProperty)
{
    const dmhash_t go_id = dmHashString64("/go");
    const dmhash_t label_id = dmHashString64("label");
    const dmhash_t text_id = dmHashString64("text");

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/valid_label.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameObject::PropertyOptions options;
    dmGameObject::PropertyDesc desc;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, label_id, text_id, options, desc));
    ASSERT_EQ(dmGameObject::PROPERTY_TYPE_TEXT, desc.m_Variant.m_Type);
    ASSERT_STREQ("Label", desc.m_Variant.m_Text);

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, label_id, text_id, options, dmGameObject::PropertyVar("Runtime label text")));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, label_id, text_id, options, desc));
    ASSERT_STREQ("Runtime label text", desc.m_Variant.m_Text);

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_TYPE_MISMATCH, dmGameObject::SetProperty(go, label_id, text_id, options, dmGameObject::PropertyVar(1.0f)));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, label_id, text_id, options, desc));
    ASSERT_STREQ("Runtime label text", desc.m_Variant.m_Text);

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, label_id, text_id, options, dmGameObject::PropertyVar("")));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(go, label_id, text_id, options, desc));
    ASSERT_STREQ("", desc.m_Variant.m_Text);
}

// Verifies label sprite positions match rendering across pivots, wrapping, RTL, and legacy padding, preserving working NW content (#13397).
TEST_P(LabelLayoutObjectPivotTest, SpritePositionMatchesRender)
{
    dmGameSystem::LabelResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/label/layout_object_pivot.labelc", (void**)&resource));
    dmGameSystemDDF::LabelDesc replacement = *resource->m_DDF;
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(layout_object_pivots); ++i)
    {
        if (strcmp(GetParam(), layout_object_pivots[i]) == 0)
            replacement.m_Pivot = (dmGameSystemDDF::LabelDesc::Pivot)i;
    }
    dmArray<uint8_t> buffer;
    ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&replacement, dmGameSystemDDF::LabelDesc::m_DDFDescriptor, buffer));
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64("/label/layout_object_pivot.labelc"), buffer.Begin(), buffer.Size()));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(layout_object_text_cases); ++i)
    {
        SetLayoutObjectTextCase(L, layout_object_text_cases[i], resource->m_Font);
        dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/layout_object_pivot.goc", dmHashString64("/go"));
        ASSERT_NE(0, go);
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        HTextLayout layout = QueueLabelAndGetTextLayout(m_GameSystem, m_Collection);
        ASSERT_NE((HTextLayout)0, layout);
        ASSERT_GE(TextLayoutGetLineCount(layout), layout_object_text_cases[i].m_MinLineCount);
        dmGameSystem::LabelComponent* label = GetLabelComponent(go, dmHashString64("label"));
        CheckLayoutObjectRenderPosition(L, m_RenderContext, dmGameSystem::CompLabelGetTextLayout(label), Point3(0.0f, 0.0f, 0.0f), strcmp(GetParam(), "NW") == 0);
        EndInlineCollection(m_GameSystem);
        DeleteInstance(m_Collection, go);
    }
    dmResource::Release(m_Factory, resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

INSTANTIATE_TEST_CASE_P(AllPivots, LabelLayoutObjectPivotTest, jc_test_values_in(layout_object_pivots));

// Lua layout-object coordinates follow the visible arc/3D path instead of
// returning the old textbox corner; both component APIs expose mapped Z.
TEST_F(LabelComponentTest, LabelCurvedLayoutObjectPositions)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    lua_pushstring(L, "<sprite width=32px height=32px/>");
    lua_setglobal(L, "layout_object_text");
    lua_pushnumber(L, 120);
    lua_setglobal(L, "layout_object_width");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/layout_object_pivot.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    dmGameSystem::LabelComponent* component = GetLabelComponent(go, dmHashString64("label"));
    dmGameObject::PropertyOptions options;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, dmHashString64("label"), dmHashString64("arc_radius"), options, dmGameObject::PropertyVar(200.0f)));
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, dmHashString64("label"), dmHashString64("arc_angle"), options, dmGameObject::PropertyVar(90.0f)));
    FontTextCurveKnot knots[2] = {};
    knots[0].m_Position = Vector3(0, 80, 30);
    knots[1].m_Position = Vector3(120, 80, 30);
    knots[0].m_OutHandle = Vector3(40, 0, 0);
    knots[1].m_InHandle = Vector3(-40, 0, 0);
    knots[0].m_Scale = knots[1].m_Scale = 1;
    HFontTextCurve curve = FontTextCurveCreate(knots, 2, false, Vector3(0, 1, 0));
    ASSERT_NE((HFontTextCurve)0, curve);
    dmMessage::URL url;
    dmMessage::ResetURL(&url);
    url.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    url.m_Path = dmHashString64("/go");
    url.m_Fragment = dmHashString64("script");
    for (uint32_t mode = 0; mode < 2; ++mode)
    {
        if (mode)
        {
            dmGameSystem::CompLabelSetCurve(component, curve);
        }
        ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(&url, &url, dmHashString64("sample"), 0, 0, 0, 0, 0, 0));
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        CheckScriptObjectPosition(L, mode ? Point3(0, 73.6f, 30) : Point3(-16, 193.6f, 0));
    }
    FontTextCurveRelease(curve);
    DeleteInstance(m_Collection, go);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// GUI scripts receive the same mapped coordinates on demand, before rendering
// populates the layout cache, including a curve overriding active arc settings.
TEST_F(GuiTest, GuiCurvedLayoutObjectPositions)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    lua_pushstring(L, "NW");
    lua_setglobal(L, "layout_object_pivot");
    lua_pushstring(L, "<sprite width=32px height=32px/>");
    lua_setglobal(L, "layout_object_text");
    lua_pushnumber(L, 120);
    lua_setglobal(L, "layout_object_width");
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/layout_object_pivot.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode  node = dmGui::GetNodeById(scene, "text");
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcRadius(scene, node, 200));
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::SetNodeTextArcAngle(scene, node, 90));
    FontTextCurveKnot knots[2] = {};
    knots[0].m_Position = Vector3(0, 80, 30);
    knots[1].m_Position = Vector3(120, 80, 30);
    knots[0].m_OutHandle = Vector3(40, 0, 0);
    knots[1].m_InHandle = Vector3(-40, 0, 0);
    knots[0].m_Scale = knots[1].m_Scale = 1;
    HFontTextCurve curve = FontTextCurveCreate(knots, 2, false, Vector3(0, 1, 0));
    ASSERT_NE((HFontTextCurve)0, curve);
    dmMessage::URL url;
    dmMessage::ResetURL(&url);
    url.m_Socket = dmGameObject::GetMessageSocket(m_Collection);
    url.m_Path = dmHashString64("/go");
    url.m_Fragment = dmHashString64("gui");
    for (uint32_t mode = 0; mode < 2; ++mode)
    {
        if (mode)
        {
            dmGui::SetNodeTextCurve(scene, node, curve);
        }
        ASSERT_EQ(dmMessage::RESULT_OK, dmMessage::Post(&url, &url, dmHashString64("sample"), 0, 0, 0, 0, 0, 0));
        ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
        ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
        CheckScriptObjectPosition(L, mode ? Point3(0, 73.6f, 30) : Point3(-16, 193.6f, 0));
    }
    FontTextCurveRelease(curve);
    DeleteInstance(m_Collection, go);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// Verifies a position query does not replace the captured label layout after a font version change.
TEST_F(LabelComponentTest, LabelLayoutObjectQueryUsesCapturedLayout)
{
    dmGameSystem::FontResource* font_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/label/font_valid_font.fontc", (void**)&font_resource));
    lua_State* L = dmScript::GetLuaState(m_ScriptContext);
    SetLayoutObjectTextCase(L, layout_object_text_cases[0], font_resource);
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/layout_object_pivot.goc", dmHashString64("/go"));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::LabelComponent* component = GetLabelComponent(go, dmHashString64("label"));
    HTextLayout layout = dmGameSystem::CompLabelGetTextLayout(component);
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_EQ(1u, TextLayoutGetObjectCount(layout));
    // Retain the layout so an incorrect query can be detected without dereferencing freed storage.
    TextLayoutAcquire(layout);
    const uint32_t ref_count = layout->m_RefCount;
    ++font_resource->m_Version;
    Point3 position;
    EXPECT_TRUE(dmGameSystem::CompLabelGetLayoutObjectPosition(component, layout, TextLayoutGetObjects(layout), &position));
    EXPECT_EQ(ref_count, layout->m_RefCount);
    EXPECT_NE(layout, dmGameSystem::CompLabelGetTextLayout(component));
    TextLayoutRelease(layout);

    DeleteInstance(m_Collection, go);
    dmResource::Release(m_Factory, font_resource);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(LabelComponentTest, LabelUserDataSurvivesPoolCompaction)
{
    const dmhash_t victim_go_id = dmHashString64("/victim");
    const dmhash_t target_go_id = dmHashString64("/target");
    const dmhash_t label_id = dmHashString64("label");
    const dmhash_t text_id = dmHashString64("text");
    const char* link_text = "<link id=docs>Link</link>";
    const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance victim = Spawn(m_Factory, m_Collection, "/label/valid_label.goc", victim_go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, victim);
    dmGameObject::HInstance target = Spawn(m_Factory, m_Collection, "/label/valid_label.goc", target_go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, target);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::LabelComponent* target_before = GetLabelComponent(target, label_id);
    ASSERT_NE((void*)0, target_before);

    DeleteInstance(m_Collection, victim);

    dmGameSystem::LabelComponent* target_after = GetLabelComponent(target, label_id);
    ASSERT_NE((void*)0, target_after);
    ASSERT_NE(target_before, target_after);

    dmGameObject::PropertyOptions options;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(target, label_id, text_id, options, dmGameObject::PropertyVar(link_text)));

    dmGameObject::PropertyDesc desc;
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::GetProperty(target, label_id, text_id, options, desc));
    ASSERT_EQ(dmGameObject::PROPERTY_TYPE_TEXT, desc.m_Variant.m_Type);
    ASSERT_STREQ(link_text, desc.m_Variant.m_Text);

    HTextLayout layout = dmGameSystem::CompLabelGetTextLayout(target_after);
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_EQ(1u, TextLayoutGetObjectCount(layout));
    ASSERT_EQ(1u, TextLayoutGetDecorationCount(layout));

    TextGlyphRenderData before = {};
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[0], white, &before, true);

    dmGameObject::AcquireInputFocus(m_Collection, target);
    dmGameObject::InputAction input_action = {};
    input_action.m_PositionSet = 1;
    input_action.m_X = -13.0f;
    input_action.m_Y = 82.96361f;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));

    TextGlyphRenderData hovered = {};
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[0], white, &hovered, true);
    ASSERT_NE(before.m_FaceColors.m_BottomLeft[0], hovered.m_FaceColors.m_BottomLeft[0]);

    DeleteInstance(m_Collection, target);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(LabelComponentTest, LabelSelectedBaseStyles)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/styled_labels.goc", dmHashString64("/go"));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    const char*    components[] = { "default", "plain", "notice" };
    const dmhash_t styles[] = { dmHashString64("default"), 0, dmHashString64("notice") };
    const float    white[] = { 1.0f, 1.0f, 1.0f, 1.0f };
    for (uint32_t i = 0; i < 3; ++i)
    {
        dmGameSystem::LabelComponent* component = GetLabelComponent(go, dmHashString64(components[i]));
        ASSERT_NE((void*)0, component);
        HTextLayout layout = dmGameSystem::CompLabelGetTextLayout(component);
        ASSERT_NE((HTextLayout)0, layout);
        ASSERT_EQ(styles[i], layout->m_BaseStyleName);
        ASSERT_EQ(i == 2, TextLayoutGetDecorationCount(layout) > 0);
        TextGlyphRenderData data;
        TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[1], white, &data, true);
        ASSERT_EQ(1.0f, data.m_FaceColors.m_BottomLeft[0]);
        ASSERT_EQ(0.0f, data.m_FaceColors.m_BottomLeft[1]);
        ASSERT_EQ(i == 0, (data.m_StyleFlags & TEXT_RENDER_STYLE_OUTLINE_WIDTH) != 0);
    }

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(LabelComponentTest, LabelStyleHashReload)
{
    const char*                  path = "/label/valid.labelc";
    dmGameSystem::LabelResource* resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, path, (void**)&resource));
    ASSERT_EQ(dmHashString64("default"), resource->m_DDF->m_StyleHash);

    const dmhash_t hashes[] = { dmHashString64("link"), 0 };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(hashes); ++i)
    {
        dmGameSystemDDF::LabelDesc replacement = *resource->m_DDF;
        replacement.m_StyleHash = hashes[i];
        dmArray<uint8_t> buffer;
        ASSERT_EQ(dmDDF::RESULT_OK, dmDDF::SaveMessageToArray(&replacement, dmGameSystemDDF::LabelDesc::m_DDFDescriptor, buffer));
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::SetResource(m_Factory, dmHashString64(path), buffer.Begin(), buffer.Size()));
        ASSERT_EQ(hashes[i], resource->m_DDF->m_StyleHash);
    }

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, path, 0));
    ASSERT_EQ(dmHashString64("default"), resource->m_DDF->m_StyleHash);
    dmResource::Release(m_Factory, resource);
}

TEST_F(LabelComponentTest, LabelPreparedTextLayoutInvalidation)
{
    const dmhash_t go_id = dmHashString64("/go");
    const dmhash_t label_id = dmHashString64("label");

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/valid_label.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::LabelComponent* label_component = GetLabelComponent(go, label_id);
    ASSERT_NE((void*)0, label_component);

    dmRender::TextMetrics initial_metrics = {};
    dmGameSystem::CompLabelGetTextMetrics(label_component, initial_metrics);
    ASSERT_GT(initial_metrics.m_Width, 0.0f);
    ASSERT_NE((HTextLayout)0, RenderLabelAndGetTextLayout(m_GameSystem, m_Collection));

    dmGameObject::PropertyOptions options;
    const char malformed_text[] = "<color=#ff8040>A</size>";
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, label_id, dmHashString64("text"), options, dmGameObject::PropertyVar(malformed_text)));
    HTextLayout malformed_layout = dmGameSystem::CompLabelGetTextLayout(label_component);
    ASSERT_NE((HTextLayout)0, malformed_layout);
    ASSERT_EQ(sizeof(malformed_text) - 1, TextLayoutGetGlyphCount(malformed_layout));
    ASSERT_TRUE(((TextLayout*)malformed_layout)->m_UseRichText);

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, label_id, dmHashString64("text"), options, dmGameObject::PropertyVar("Label Label Label")));

    dmRender::TextMetrics text_metrics = {};
    dmGameSystem::CompLabelGetTextMetrics(label_component, text_metrics);
    ASSERT_GT(text_metrics.m_Width, initial_metrics.m_Width);
    ASSERT_NE((HTextLayout)0, RenderLabelAndGetTextLayout(m_GameSystem, m_Collection));

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, label_id, dmHashString64("tracking"), options, dmGameObject::PropertyVar(1.0f)));

    dmRender::TextMetrics tracking_metrics = {};
    dmGameSystem::CompLabelGetTextMetrics(label_component, tracking_metrics);
    ASSERT_GT(tracking_metrics.m_Width, text_metrics.m_Width);
    ASSERT_NE((HTextLayout)0, RenderLabelAndGetTextLayout(m_GameSystem, m_Collection));

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, label_id, dmHashString64("line_break"), options, dmGameObject::PropertyVar(true)));

    dmRender::TextMetrics wrapped_metrics = {};
    dmGameSystem::CompLabelGetTextMetrics(label_component, wrapped_metrics);
    ASSERT_GT(wrapped_metrics.m_LineCount, 1u);
    ASSERT_GT(wrapped_metrics.m_Height, tracking_metrics.m_Height);
    ASSERT_NE((HTextLayout)0, RenderLabelAndGetTextLayout(m_GameSystem, m_Collection));

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, label_id, dmHashString64("leading"), options, dmGameObject::PropertyVar(2.0f)));

    dmRender::TextMetrics leading_metrics = {};
    dmGameSystem::CompLabelGetTextMetrics(label_component, leading_metrics);
    ASSERT_GT(leading_metrics.m_Height, wrapped_metrics.m_Height);
    ASSERT_NE((HTextLayout)0, RenderLabelAndGetTextLayout(m_GameSystem, m_Collection));

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, dmGameObject::SetProperty(go, label_id, dmHashString64("size"), options, dmGameObject::PropertyVar(Vector3(1000.0f, 1.0f, 1.0f))));

    dmRender::TextMetrics resized_metrics = {};
    dmGameSystem::CompLabelGetTextMetrics(label_component, resized_metrics);
    ASSERT_LT(resized_metrics.m_Height, leading_metrics.m_Height);
    ASSERT_NE((HTextLayout)0, RenderLabelAndGetTextLayout(m_GameSystem, m_Collection));

    dmGameSystem::FontResource* dynamic_font_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_glyph_bank_test_1.fontc", (void**) &dynamic_font_resource));
    ASSERT_NE((void*)0, dynamic_font_resource);

    const dmhash_t dynamic_font = dmHashString64("/font/dyn_glyph_bank_test_1.fontc");
    const dmhash_t default_dynamic_ttf = dmHashString64("/font/valid.ttf");
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(go, label_id, dmHashString64("font"), dynamic_font));

    dmRender::TextMetrics dynamic_font_metrics = {};
    dmGameSystem::CompLabelGetTextMetrics(label_component, dynamic_font_metrics);
    ASSERT_GT(dynamic_font_metrics.m_Width, 0.0f);

    HTextLayout dynamic_font_layout = PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_NE((HTextLayout)0, dynamic_font_layout);
    ASSERT_EQ(default_dynamic_ttf, GetTextLayoutGlyphFontPathHash(dynamic_font_resource, dynamic_font_layout));

    uint32_t dynamic_font_version = dmGameSystem::ResFontGetVersion(dynamic_font_resource);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/font/dyn_glyph_bank_test_1.fontc", 0));
    ASSERT_EQ(dynamic_font_version + 1, dmGameSystem::ResFontGetVersion(dynamic_font_resource));

    dmRender::TextMetrics reloaded_dynamic_font_metrics = {};
    dmGameSystem::CompLabelGetTextMetrics(label_component, reloaded_dynamic_font_metrics);
    ASSERT_GT(reloaded_dynamic_font_metrics.m_Width, 0.0f);

    HTextLayout reloaded_dynamic_font_layout = PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_NE((HTextLayout)0, reloaded_dynamic_font_layout);
    ASSERT_EQ(default_dynamic_ttf, GetTextLayoutGlyphFontPathHash(dynamic_font_resource, reloaded_dynamic_font_layout));

    DeleteInstance(m_Collection, go);
    dmResource::Release(m_Factory, dynamic_font_resource);

    const dmhash_t font_go_id = dmHashString64("/font_go");
    dmGameObject::HInstance font_go = Spawn(m_Factory, m_Collection, "/resource/res_getset_prop.goc", font_go_id);
    ASSERT_NE(0, font_go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::LabelComponent* font_label_component = GetLabelComponent(font_go, label_id);
    ASSERT_NE((void*)0, font_label_component);

    void* replacement_font_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/resource/font.fontc", &replacement_font_resource));

    const dmhash_t replacement_font = dmHashString64("/resource/font.fontc");
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(font_go, label_id, dmHashString64("font"), replacement_font));

    dmhash_t font_hash = 0;
    GetResourceProperty(font_go, label_id, dmHashString64("font"), &font_hash);
    ASSERT_EQ(replacement_font, font_hash);

    dmRender::TextMetrics font_metrics = {};
    dmGameSystem::CompLabelGetTextMetrics(font_label_component, font_metrics);
    ASSERT_GT(font_metrics.m_Width, 0.0f);
    ASSERT_NE((HTextLayout)0, RenderLabelAndGetTextLayout(m_GameSystem, m_Collection));

    dmResource::Release(m_Factory, replacement_font_resource);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(LabelComponentTest, LabelRichTextAnimationAdvances)
{
    const dmhash_t go_id = dmHashString64("/go");
    const dmhash_t label_id = dmHashString64("label");
    const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/valid_label.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    PostLabelSetText(m_Collection, go_id, label_id, "<wave amplitude=4 hz=1 fit=span>Wave</wave>", (uintptr_t)go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::LabelComponent* label_component = GetLabelComponent(go, label_id);
    ASSERT_NE((void*)0, label_component);

    HTextLayout layout = dmGameSystem::CompLabelGetTextLayout(label_component);
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_GT(TextLayoutGetGlyphCount(layout), 0u);

    TextGlyphRenderData before = {};
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[0], white, &before, true);

    m_UpdateContext.m_DT = 0.25f;
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    TextGlyphRenderData after = {};
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[0], white, &after, true);
    ASSERT_NE(before.m_OffsetY, after.m_OffsetY);

    DeleteInstance(m_Collection, go);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(LabelComponentTest, LabelRichTextLinkHover)
{
    const dmhash_t go_id = dmHashString64("/go");
    const dmhash_t label_id = dmHashString64("label");
    const float    white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/valid_label.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    PostLabelSetText(m_Collection, go_id, label_id, "<link id=docs>Link</link>", (uintptr_t)go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::LabelComponent* label_component = GetLabelComponent(go, label_id);
    ASSERT_NE((void*)0, label_component);
    HTextLayout layout = dmGameSystem::CompLabelGetTextLayout(label_component);
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_EQ(1u, TextLayoutGetObjectCount(layout));
    ASSERT_EQ(1u, TextLayoutGetDecorationCount(layout));

    TextGlyphRenderData before = {};
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[0], white, &before, true);

    dmGameObject::AcquireInputFocus(m_Collection, go);
    dmGameObject::InputAction input_action = {};
    input_action.m_PositionSet = 1;
    input_action.m_X = -13.0f;
    input_action.m_Y = 82.96361f;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));

    TextGlyphRenderData hovered = {};
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[0], white, &hovered, true);
    ASSERT_NE(before.m_FaceColors.m_BottomLeft[0], hovered.m_FaceColors.m_BottomLeft[0]);
    ASSERT_EQ(0u, TextLayoutGetDecorationCount(layout));

    for (float x = -13.0f; x <= 13.0f; x += 0.25f)
    {
        input_action.m_X = x;
        ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
        ASSERT_EQ(0u, TextLayoutGetDecorationCount(layout));
    }

    input_action.m_X = 500.0f;
    input_action.m_Y = 400.0f;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));

    TextGlyphRenderData unhovered = {};
    TextLayoutGetGlyphRenderData(layout, TextLayoutGetGlyphs(layout)[0], white, &unhovered, true);
    ASSERT_NEAR(before.m_FaceColors.m_BottomLeft[0], unhovered.m_FaceColors.m_BottomLeft[0], 0.0001f);
    ASSERT_EQ(1u, TextLayoutGetDecorationCount(layout));

    input_action.m_X = -13.0f;
    input_action.m_Y = 82.96361f;
    input_action.m_Pressed = 1;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_EQ(0u, TextLayoutGetDecorationCount(layout));

    // Projected input also reaches the visible link after the label moves into 3D.
    FontTextCurveKnot knots[2] = {};
    knots[0].m_OutHandle = Vector3(60, 0, 60);
    knots[1].m_Position = Vector3(180, 0, 180);
    knots[1].m_InHandle = Vector3(-60, 0, -60);
    knots[0].m_Scale = knots[1].m_Scale = 1;
    HFontTextCurve curve = FontTextCurveCreate(knots, 2, false, Vector3(0, 1, 0));
    ASSERT_NE((HFontTextCurve)0, curve);
    dmGameSystem::CompLabelSetCurve(label_component, curve);
    FontTextCurveRelease(curve);
    layout = QueueLabelAndGetTextLayout(m_GameSystem, m_Collection);
    const dmRender::TestTextEntry entry = dmRender::TestGetQueuedText(m_RenderContext, dmRender::TestGetQueuedTextCount(m_RenderContext) - 1);
    const TextLine&            line = TextLayoutGetLines(layout)[0];
    const TextGlyph&           glyph = TextLayoutGetGlyphs(layout)[line.m_Index];
    float                      layout_width, layout_height;
    TextLayoutGetBounds(layout, &layout_width, &layout_height);
    const float   pivot = (entry.m_Width - line.m_Width) * 0.5f + glyph.m_X + glyph.m_Width * 0.5f - TextLayoutGetLineOriginX(layout, 0);
    const float   baseline = (entry.m_Height - layout_height) * 0.5f + line.m_Baseline;
    const Vector4 point = entry.m_Transform * FontTextCurveGetTransform(curve, pivot, baseline) * Point3(pivot, baseline + 2, 0);
    input_action.m_Pressed = 0;
    input_action.m_X = point.getX();
    input_action.m_Y = point.getY();
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    ASSERT_EQ(0u, TextLayoutGetDecorationCount(dmGameSystem::CompLabelGetTextLayout(label_component)));
    EndInlineCollection(m_GameSystem);

    DeleteInstance(m_Collection, go);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(LabelComponentTest, LegacyRichTextLinkWrappedSpriteInteraction)
{
    const dmhash_t go_id = dmHashString64("/go");
    const dmhash_t label_id = dmHashString64("label");

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/link_hover.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    PostLabelSetText(m_Collection, go_id, label_id, "<link id=icon src=/icon.png><sprite width=32px height=32px/></link>", (uintptr_t)go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::LabelComponent* label_component = GetLabelComponent(go, label_id);
    ASSERT_NE((void*)0, label_component);
    HTextLayout layout = dmGameSystem::CompLabelGetTextLayout(label_component);
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_EQ(TEXT_LAYOUT_TYPE_LEGACY, FontCollectionGetLayoutType(layout->m_FontCollection));
    ASSERT_EQ(2u, TextLayoutGetObjectCount(layout));
    ASSERT_EQ(dmHashString64("link"), TextLayoutGetObjects(layout)[0].m_Tag);
    ASSERT_EQ(dmHashString64("sprite"), TextLayoutGetObjects(layout)[1].m_Tag);

    float layout_width;
    float layout_height;
    TextLayoutGetBounds(layout, &layout_width, &layout_height);
    const TextLine& line = TextLayoutGetLines(layout)[0];

    dmGameObject::AcquireInputFocus(m_Collection, go);
    dmGameObject::InputAction input_action = {};
    input_action.m_PositionSet = 1;
    const TextLayoutObject& sprite = TextLayoutGetObjects(layout)[1];
    input_action.m_X = 0.5f - line.m_Width * 0.5f + sprite.m_Width * 0.5f;
    input_action.m_Y = (1.0f - layout_height) * 0.5f + line.m_Baseline + sprite.m_Height * 0.3f;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));

    input_action.m_Pressed = 1;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));
    input_action.m_Pressed = 0;
    input_action.m_Released = 1;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));

    input_action.m_Released = 0;
    input_action.m_X = 500.0f;
    input_action.m_Y = 400.0f;
    ASSERT_EQ(dmGameObject::UPDATE_RESULT_OK, dmGameObject::DispatchInput(m_Collection, &input_action, 1));

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));
    ASSERT_NEAR(123.0f, dmGameObject::GetPosition(go).getX(), 0.0001f);

    DeleteInstance(m_Collection, go);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A style can introduce animation after a label has shared its static layout.
// The old frame must still draw the original glyphs without the effect.
TEST_F(LabelComponentTest, ReplaceSharedTextStyleAfterCapture)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/valid_label.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    dmGameSystem::LabelComponent* label = GetLabelComponent(go, dmHashString64("label"));
    HTextLayout captured = dmGameSystem::CompLabelGetTextLayout(label);
    ASSERT_NE((HTextLayout)0, captured);
    ASSERT_TRUE(captured->m_IsFrozen);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    CaptureInlineFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT);

    const char style[] = "<wave amplitude=2 hz=1>";
    ASSERT_TRUE(FontCollectionSetNamedStyleMarkup(captured->m_FontCollection, dmHashString64("default"), style, sizeof(style) - 1, 0));

    HTextLayout replacement = dmGameSystem::CompLabelGetTextLayout(label);
    ASSERT_NE((HTextLayout)0, replacement);
    ASSERT_NE(captured, replacement);
    ASSERT_TRUE(replacement->m_HasAnimatedEffects);
    ASSERT_FALSE(replacement->m_IsFrozen);
    ASSERT_NEAR(m_UpdateContext.m_DT, replacement->m_ElapsedTime, 0.000001);
    ASSERT_FALSE(TextLayoutRefreshObjectStyles(captured));
    ASSERT_TRUE(captured->m_Effects.Empty());
    DrawTextFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT, captured);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(LabelComponentTest, LabelPreparedTextLayoutDestroyedBeforeDraw)
{
    const dmhash_t go_id = dmHashString64("/go");
    const dmhash_t label_id = dmHashString64("label");

    // Labels hit the same lifetime issue as GUI text: mutating the component
    // after queueing must not free the prepared layout out from under render.
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/valid_label.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    CaptureInlineFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT);
    HTextLayout layout = dmGameSystem::CompLabelGetTextLayout(GetLabelComponent(go, label_id));
    ASSERT_NE((HTextLayout)0, layout);
    ASSERT_TRUE(layout->m_IsFrozen);

    dmGameObject::PropertyOptions options = {};
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK,
              dmGameObject::SetProperty(go, label_id, dmHashString64("tracking"), options, dmGameObject::PropertyVar(1.0f)));

    DrawTextFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT, layout);

    DeleteInstance(m_Collection, go);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

// A reloaded fallback invalidates its captured layout, while a removed fallback stays drawable until retirement.
TEST_F(LabelComponentTest, LabelPreparedTextLayoutFallbackMutation)
{
    const dmhash_t go_id = dmHashString64("/go");
    const dmhash_t label_id = dmHashString64("label");
    const dmhash_t dynamic_font = dmHashString64("/font/dyn_glyph_bank_test_1.fontc");
    const char* extra_ttf_path = "/font/NotoSansArabic-Regular.ttf";
    const dmhash_t extra_ttf_hash = dmHashString64(extra_ttf_path);
    const dmhash_t default_ttf_hash = dmHashString64("/font/valid.ttf");

    uint32_t extra_ttf_size = 0;
    uint8_t* extra_ttf_data = dmTestUtil::ReadHostFile("src/gamesys/test/font/NotoSansArabic-Regular.ttf", &extra_ttf_size);
    ASSERT_NE((void*)0, extra_ttf_data);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::AddFile(m_Factory, extra_ttf_path, extra_ttf_size, extra_ttf_data));

    dmGameSystem::FontResource* dynamic_font_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/font/dyn_glyph_bank_test_1.fontc", (void**) &dynamic_font_resource));
    ASSERT_NE((void*)0, dynamic_font_resource);

    dmGameSystem::TTFResource* extra_ttf_resource = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::GetWithExt(m_Factory, extra_ttf_path, "ttf", (void**) &extra_ttf_resource));
    ASSERT_NE((void*)0, extra_ttf_resource);

    HFontCollection font_collection = dmRender::GetFontCollection(dmGameSystem::ResFontGetHandle(dynamic_font_resource));
    HFont default_font = FontCollectionGetFont(font_collection, 0);
    HFont extra_font = dmGameSystem::GetFont(extra_ttf_resource);

    uint32_t fallback_codepoint = 0;
    ASSERT_TRUE(FindFallbackCodepoint(default_font, extra_font, 0x0600, 0x06ff, &fallback_codepoint));

    char fallback_text[8] = {0};
    uint32_t fallback_text_len = dmUtf8::ToUtf8((uint16_t)fallback_codepoint, fallback_text);
    ASSERT_GT(fallback_text_len, 0u);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/label/valid_label.goc", go_id, 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, SetResourceProperty(go, label_id, dmHashString64("font"), dynamic_font));

    PostLabelSetText(m_Collection, go_id, label_id, fallback_text, (uintptr_t)go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    HTextLayout initial_layout = PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_NE((HTextLayout)0, initial_layout);
    ASSERT_EQ(default_ttf_hash, GetTextLayoutGlyphFontPathHash(dynamic_font_resource, initial_layout));

    lua_State* L = m_Scriptlibcontext.m_LuaState;
    ASSERT_TRUE(RunString(L, "font.add_font(hash(\"/font/dyn_glyph_bank_test_1.fontc\"), \"/font/NotoSansArabic-Regular.ttf\")"));

    HTextLayout added_layout = PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_NE((HTextLayout)0, added_layout);
    dmhash_t added_font_hash = GetTextLayoutGlyphFontPathHash(dynamic_font_resource, added_layout);
#if defined(FONT_USE_HARFBUZZ) && defined(FONT_USE_SKRIBIDI)
    ASSERT_EQ(extra_ttf_hash, added_font_hash);
#else
    ASSERT_EQ(default_ttf_hash, added_font_hash);
#endif

    // Reload just the fallback between capture and submission. No .fontc reload follows it.
    const uint32_t generation = dmGameSystem::ResFontGetMapGeneration(dynamic_font_resource);
    CaptureInlineFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, extra_ttf_path, 0));
    HFont reloaded = dmGameSystem::GetFont(extra_ttf_resource);
    ASSERT_NE(extra_font, reloaded);
    ASSERT_EQ(reloaded, FontCollectionGetFont(font_collection, 1));
    ASSERT_GT(dmGameSystem::ResFontGetMapGeneration(dynamic_font_resource), generation);
    ASSERT_TRUE(dmGameSystem::SubmitRender(m_GameSystem, 0, m_UpdateContext.m_DT, 0));
    ASSERT_EQ(0u, dmRender::TestGetQueuedTextCount(m_RenderContext));
    ASSERT_TRUE(dmGameSystem::PostUpdate(m_GameSystem, m_Collection));
    dmGameSystem::EndRender(m_GameSystem);

    // Let glyph jobs release their references so only the captured frame can keep the removed face alive.
    ASSERT_NE((HTextLayout)0, PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection));
    ASSERT_TRUE(FinishPendingFontJobs(dynamic_font_resource, m_JobContext));
    const uint32_t primary_refs = dmResource::GetRefCount(m_Factory, default_ttf_hash);
    const uint32_t before = dmResource::GetRefCount(m_Factory, extra_ttf_hash);
    dmGameSystem::TTFFace* captured_face = extra_ttf_resource->m_Face;
    ASSERT_EQ(1u, captured_face->m_RefCount);
    CaptureInlineFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT);
    ASSERT_EQ(primary_refs, dmResource::GetRefCount(m_Factory, default_ttf_hash));
    const uint32_t captured = dmResource::GetRefCount(m_Factory, extra_ttf_hash);
    ASSERT_EQ(before + 1, captured);
    ASSERT_EQ(2u, captured_face->m_RefCount);
    HTextLayout reloaded_layout = dmGameSystem::CompLabelGetTextLayout(GetLabelComponent(go, label_id));
    ASSERT_NE((HTextLayout)0, reloaded_layout);
    ASSERT_EQ(added_font_hash, GetTextLayoutGlyphFontPathHash(dynamic_font_resource, reloaded_layout));
#if defined(FONT_USE_HARFBUZZ) && defined(FONT_USE_SKRIBIDI)
    ASSERT_EQ(reloaded, TextLayoutGetGlyphs(reloaded_layout)[0].m_Font);
#endif

    ASSERT_TRUE(RunString(L, "font.remove_font(hash(\"/font/dyn_glyph_bank_test_1.fontc\"), \"/font/NotoSansArabic-Regular.ttf\")"));
    ASSERT_EQ(captured - 1, dmResource::GetRefCount(m_Factory, extra_ttf_hash));

    // The collection no longer observes the resource. The frame must hold the exact face it captured.
    const uint32_t removed_generation = dmGameSystem::ResFontGetMapGeneration(dynamic_font_resource);
    const uint32_t glyph_index = FontGetGlyphIndex(reloaded, fallback_codepoint);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, extra_ttf_path, 0));
    ASSERT_NE(reloaded, dmGameSystem::GetFont(extra_ttf_resource));
    ASSERT_EQ(1u, captured_face->m_RefCount);
    ASSERT_EQ(glyph_index, FontGetGlyphIndex(reloaded, fallback_codepoint));
    ASSERT_EQ(removed_generation, dmGameSystem::ResFontGetMapGeneration(dynamic_font_resource));
    ASSERT_EQ(captured - 1, dmResource::GetRefCount(m_Factory, extra_ttf_hash));

    // A glyph missing from this retired face cannot be queued for a later frame.
    FontGlyph* missing = 0;
    ASSERT_EQ(FONT_RESULT_ERROR, GetGlyph(dynamic_font_resource->m_FontMap, reloaded, 0x0628, &missing));
    ASSERT_TRUE(dynamic_font_resource->m_PendingJobs.Empty());
    DrawTextFrame(m_GameSystem, m_Collection, m_UpdateContext.m_DT, reloaded_layout);
    ASSERT_EQ(captured - 2, dmResource::GetRefCount(m_Factory, extra_ttf_hash));

    HTextLayout removed_layout = PrepareLabelAndGetTextLayout(m_GameSystem, m_Collection);
    ASSERT_NE((HTextLayout)0, removed_layout);
    ASSERT_EQ(default_ttf_hash, GetTextLayoutGlyphFontPathHash(dynamic_font_resource, removed_layout));

    DeleteInstance(m_Collection, go);
    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmResource::Release(m_Factory, dynamic_font_resource);
    dmResource::Release(m_Factory, extra_ttf_resource);
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::RemoveFile(m_Factory, extra_ttf_path));
    AlignedFree(extra_ttf_data);
}

// GUI text honors each blend mode, keeps mixed modes in separate batches, and updates
// retained render objects when modes change between frames (regression for #6508).
TEST_F(GuiTest, TextBlendModes)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_layout_cache.goc", dmHashString64("/go"));
    ASSERT_NE((dmGameObject::HInstance)0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGui::HScene scene = GetGuiComponent(m_Collection)->m_Scene;
    dmGui::HNode nodes[4];
    nodes[0] = dmGui::GetNodeById(scene, "text");
    ASSERT_NE((dmGui::HNode)0, nodes[0]);
    for (uint32_t i = 1; i < DM_ARRAY_SIZE(nodes); ++i)
    {
        ASSERT_EQ(dmGui::RESULT_OK, dmGui::CloneNode(scene, nodes[0], &nodes[i]));
    }

    const dmGui::BlendMode modes[] = { dmGui::BLEND_MODE_ALPHA, dmGui::BLEND_MODE_ADD, dmGui::BLEND_MODE_MULT, dmGui::BLEND_MODE_SCREEN };
    const dmGraphics::BlendFactor source_factors[] = { dmGraphics::BLEND_FACTOR_ONE, dmGraphics::BLEND_FACTOR_ONE, dmGraphics::BLEND_FACTOR_DST_COLOR, dmGraphics::BLEND_FACTOR_ONE_MINUS_DST_COLOR };
    const dmGraphics::BlendFactor destination_factors[] = { dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, dmGraphics::BLEND_FACTOR_ONE, dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, dmGraphics::BLEND_FACTOR_ONE };
    const uint32_t frame_modes[][4] = { { 0, 1, 2, 3 }, { 2, 2, 2, 2 }, { 3, 2, 1, 0 }, { 0, 0, 0, 0 } };
    dmRender::HRenderContext context = (dmRender::HRenderContext)m_RenderContext;

    for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(frame_modes); ++frame)
    {
        for (uint32_t i = 0; i < DM_ARRAY_SIZE(nodes); ++i)
        {
            dmGui::SetNodeBlendMode(scene, nodes[i], modes[frame_modes[frame][i]]);
        }

        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_BACK_TO_FRONT);

        uint32_t expected_batches = frame % 2 == 0 ? 4 : 1;
        ASSERT_EQ(expected_batches, dmRender::TestGetTextRenderObjectCount(context));
        uint32_t mode_counts[4] = {};
        for (uint32_t i = 0; i < expected_batches; ++i)
        {
            const dmRender::RenderObject& ro = dmRender::TestGetTextRenderObject(context, i);
            ASSERT_TRUE(ro.m_SetBlendFactors);
            ASSERT_GT(ro.m_VertexCount, 0u);
            for (uint32_t mode = 0; mode < DM_ARRAY_SIZE(modes); ++mode)
            {
                if (ro.m_SourceBlendFactor == source_factors[mode] && ro.m_DestinationBlendFactor == destination_factors[mode])
                {
                    ++mode_counts[mode];
                }
            }
        }
        for (uint32_t mode = 0; mode < DM_ARRAY_SIZE(modes); ++mode)
        {
            uint32_t expected_count = expected_batches == 4 || mode == frame_modes[frame][0] ? 1 : 0;
            ASSERT_EQ(expected_count, mode_counts[mode]);
        }
        dmGraphics::Flip(m_GraphicsContext);
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

/* GUI Box Render */

// Upload all scenes' geometry once, preserve their buffer ranges, and avoid uploads or
// stale box draws on disabled and text-only frames. Text must still be submitted.
TEST_F(GuiTest, SharedVertexBufferUpload)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    const uint32_t scene_count = 4;
    for (uint32_t i = 0; i < scene_count; ++i)
    {
        dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/gui_text_flush_test.goc", dmHashBuffer64(&i, sizeof(i)));
        ASSERT_NE((dmGameObject::HInstance)0, go);
    }
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));
    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGameSystem::GuiWorld* world = GetGuiComponent(m_Collection)->m_World;
    ASSERT_EQ(scene_count, world->m_Components.Size());
    dmGameSystem::GuiRenderState* state = 0;
    dmRender::HRenderContext render_context = (dmRender::HRenderContext)m_RenderContext;
    const char* box_ids[] = {"box1", "box2", "box3", "box4"};
    const uint32_t enabled_scenes[] = {4, 2, 0, 4, 4};

    for (uint32_t frame = 0; frame < DM_ARRAY_SIZE(enabled_scenes); ++frame)
    {
        bool boxes_visible = frame != 3;
        for (uint32_t i = 0; i < scene_count; ++i)
        {
            dmGameSystem::GuiComponent* component = world->m_Components[i];
            component->m_Enabled = i < enabled_scenes[frame];
            for (uint32_t box = 0; box < DM_ARRAY_SIZE(box_ids); ++box)
            {
                dmGui::HNode node = dmGui::GetNodeById(component->m_Scene, box_ids[box]);
                ASSERT_NE((dmGui::HNode)0, node);
                dmGui::SetNodeVisible(component->m_Scene, node, boxes_visible);
                // Different positions each frame catch stale uploads after shrinking or empty frames.
                dmGui::SetNodePosition(component->m_Scene, node, Point3(i * 100 + frame, box * 20, 0));
            }
        }

        uint32_t expected_boxes = boxes_visible ? enabled_scenes[frame] * 4 : 0;
        uint32_t expected_vertices = expected_boxes * 6;
        uint32_t expected_bytes = expected_vertices * sizeof(dmGameSystem::BoxVertex);
        uint32_t uploads_before = state ? dmGraphics::TestGetVertexBufferUploads(state->m_VertexBuffer).m_DataSetCount : 0;
        uint64_t bytes_before = state ? dmGraphics::TestGetVertexBufferUploads(state->m_VertexBuffer).m_DataSetBytes : 0;

        // Both passes must share the same upload.
        dmGraphics::ResetDrawCount();
        DrawInlineCollection(m_GameSystem, m_Collection, 0, 2, dmRender::SORT_BACK_TO_FRONT);

        // Only frames with box geometry submit the GUI dispatch.
        if (expected_vertices)
        {
            state = GetGuiRenderState(m_RenderContext);
        }

        ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
        dmGraphics::HVertexBuffer buffer = state->m_VertexBuffer;

        EXPECT_EQ(expected_vertices ? 1U : 0U, dmGraphics::TestGetVertexBufferUploads(buffer).m_DataSetCount - uploads_before);
        EXPECT_EQ((uint64_t)expected_bytes, dmGraphics::TestGetVertexBufferUploads(buffer).m_DataSetBytes - bytes_before);
        ASSERT_EQ(expected_vertices, state->m_ClientVertexBuffer.Size());
        ASSERT_EQ(expected_boxes, state->m_GuiRenderObjects.Size());
        if (expected_vertices)
        {
            ASSERT_EQ(expected_bytes, dmGraphics::GetVertexBufferSize(state->m_VertexBuffer));
            ASSERT_EQ(0, memcmp(dmGraphics::TestGetVertexBufferData(buffer), state->m_ClientVertexBuffer.Begin(), expected_bytes));
        }

        for (uint32_t i = 0; i < expected_boxes; ++i)
        {
            const dmRender::RenderObject& ro = state->m_GuiRenderObjects[i].m_RenderObject;
            ASSERT_EQ(state->m_VertexBuffer, ro.m_VertexBuffer);
            ASSERT_EQ(i * 6, ro.m_VertexStart);
            ASSERT_EQ(6U, ro.m_VertexCount);
            if (i > 0)
            {
                ASSERT_LT(state->m_GuiRenderObjects[i - 1].m_SortOrder, state->m_GuiRenderObjects[i].m_SortOrder);
            }
        }

        // Retained slots survive disabled frames. Count only the entries selected for this draw.
        ASSERT_EQ(expected_boxes + enabled_scenes[frame] * 5, dmRender::TestGetSortedRenderListCount(render_context));
        if (enabled_scenes[frame])
        {
            ASSERT_GT(dmGraphics::GetDrawCount(), 0U);
        }
        else
        {
            ASSERT_EQ(0U, dmGraphics::GetDrawCount());
        }

        dmGraphics::Flip(m_GraphicsContext);
    }
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

void AssertVertexEqual(const dmGameSystem::BoxVertex& lhs, const dmGameSystem::BoxVertex& rhs)
{
    EXPECT_NEAR(lhs.m_Position[0], rhs.m_Position[0], EPSILON);
    EXPECT_NEAR(lhs.m_Position[1], rhs.m_Position[1], EPSILON);
    EXPECT_NEAR(lhs.m_UV[0], rhs.m_UV[0], EPSILON);
    EXPECT_NEAR(lhs.m_UV[1], rhs.m_UV[1], EPSILON);
    EXPECT_NEAR(lhs.m_PageIndex, rhs.m_PageIndex, EPSILON);
}

// Verifies GUI slice-9 applies image pivots to coordinates, preserves fractional size,
// and keeps asymmetric geometry and UV borders aligned for every animation flip.
TEST_F(GuiTest, Slice9PivotSizeAndFlips)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/render_box_test1.goc", dmHashString64("/go"));
    ASSERT_NE(0, go);
    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    dmGameSystem::GuiComponent* component = GetGuiComponent(m_Collection);
    dmGui::HScene scene = component->m_Scene;
    dmGui::HNode node = dmGui::GetNodeById(scene, "box");
    ASSERT_NE(0, node);
    dmGui::SetSceneAdjustReference(scene, dmGui::ADJUST_REFERENCE_DISABLED);
    dmGui::SetNodeSizeMode(scene, node, dmGui::SIZE_MODE_MANUAL);
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_SIZE, Vector4(32.5f, 24.25f, 0, 0));
    dmGui::SetNodeProperty(scene, node, dmGui::PROPERTY_SLICE9, Vector4(2, 3, 4, 5));

    dmGui::TextureSetAnimDesc* animation = dmGui::GetNodeTextureSet(scene, node);
    dmGui::NodeTextureType texture_type;
    dmGameSystem::TextureSetResource* resource = (dmGameSystem::TextureSetResource*)dmGui::GetNodeTexture(scene, node, &texture_type);
    dmGameSystemDDF::TextureSet* texture_set = resource->m_TextureSet;
    const uint32_t frame = texture_set->m_FrameIndices[dmGui::GetNodeAnimationFrame(scene, node)];
    dmGameSystemDDF::SpriteGeometry& geometry = texture_set->m_Geometries[frame];
    const float old_pivot_x = geometry.m_PivotX;
    const float old_pivot_y = geometry.m_PivotY;
    geometry.m_PivotX = 0.25f;
    geometry.m_PivotY = -0.25f;

    const float expected_x[2][4] = {
        {-24.375f, -22.375f, 4.125f, 8.125f},
        {-24.375f, -20.375f, 6.125f, 8.125f}
    };
    const float expected_y[2][4] = {
        {-6.0625f, -1.0625f, 15.1875f, 18.1875f},
        {-6.0625f, -3.0625f, 13.1875f, 18.1875f}
    };
    const float expected_u[4] = {0, 0.03125f, 0.4375f, 0.5f};
    const float expected_v[4] = {0.5f, 0.578125f, 0.953125f, 1};
    for (uint32_t flip = 0; flip < 4; ++flip)
    {
        animation->m_FlipHorizontal = (flip & 1) != 0;
        animation->m_FlipVertical = (flip & 2) != 0;
        DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_BACK_TO_FRONT);
        dmGameSystem::GuiRenderState* state = GetGuiRenderState(m_RenderContext);
        ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
        ASSERT_EQ(dmGameSystem::SLICE9_INDEX_COUNT, state->m_ClientVertexBuffer.Size());
        const uint16_t* indices = dmGameSystem::GetSlice9Indices();
        for (uint32_t i = 0; i < dmGameSystem::SLICE9_INDEX_COUNT; ++i)
        {
            const uint32_t x = indices[i] % 4;
            const uint32_t y = indices[i] / 4;
            const dmGameSystem::BoxVertex& vertex = state->m_ClientVertexBuffer[i];
            ASSERT_NEAR(expected_x[(flip & 1) != 0][x], vertex.m_Position[0], EPSILON);
            ASSERT_NEAR(expected_y[(flip & 2) != 0][y], vertex.m_Position[1], EPSILON);
            ASSERT_NEAR(expected_u[(flip & 1) ? 3 - x : x], vertex.m_UV[0], EPSILON);
            ASSERT_NEAR(expected_v[(flip & 2) ? 3 - y : y], vertex.m_UV[1], EPSILON);
        }
    }

    geometry.m_PivotX = old_pivot_x;
    geometry.m_PivotY = old_pivot_y;
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_P(BoxRenderTest, BoxRender)
{
    const BoxRenderParams& p = GetParam();
    const char* go_path = p.m_GOPath;

    dmGameSystem::ScriptLibContext scriptlibcontext;
    scriptlibcontext.m_Factory         = m_Factory;
    scriptlibcontext.m_Register        = m_Register;
    scriptlibcontext.m_LuaState        = dmScript::GetLuaState(m_ScriptContext);
    scriptlibcontext.m_GraphicsContext = m_GraphicsContext;
    scriptlibcontext.m_ScriptContext   = m_ScriptContext;

    dmGameSystem::InitializeScriptLibs(scriptlibcontext);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    // Spawn the game object with the script we want to call
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, go_path, dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    ASSERT_TRUE(dmGameObject::Update(m_Collection, &m_UpdateContext));

    dmGui::SetSceneAdjustReference(GetGuiComponent(m_Collection)->m_Scene, dmGui::ADJUST_REFERENCE_DISABLED);
    DrawInlineCollection(m_GameSystem, m_Collection, 0, 1, dmRender::SORT_BACK_TO_FRONT);
    dmGameSystem::GuiRenderState* state = GetGuiRenderState(m_RenderContext);
    ASSERT_NE((dmGameSystem::GuiRenderState*)0, state);
    ASSERT_EQ(state->m_ClientVertexBuffer.Size(), (uint32_t)p.m_ExpectedVerticesCount);

    for (int i = 0; i < p.m_ExpectedVerticesCount; i++)
    {
        AssertVertexEqual(state->m_ClientVertexBuffer[i], p.m_ExpectedVertices[p.m_ExpectedIndices[i]]);
    }

    ASSERT_TRUE(dmGameObject::PostUpdate(m_Collection));

    dmGraphics::Flip(m_GraphicsContext);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmGameSystem::FinalizeScriptLibs(scriptlibcontext);
}

/* Label */

void AssertPointEquals(const Vector4& p, float x, float y)
{
    EXPECT_NEAR(p.getX(), x, EPSILON);
    EXPECT_NEAR(p.getY(), y, EPSILON);
}

TEST_F(LabelTest, LabelMovesWhenSwitchingPivot)
{
    // pivot = center
    Matrix4 mat = dmGameSystem::CompLabelLocalTransform(m_Position, Quat::identity(), m_Scale, m_Size, 0);

    AssertPointEquals(mat * m_BottomLeft, -1.0, -1.0);
    AssertPointEquals(mat * m_TopLeft, -1.0, 1.0);
    AssertPointEquals(mat * m_TopRight, 1.0, 1.0);
    AssertPointEquals(mat * m_BottomRight, 1.0, -1.0);

    // pivot = north east
    mat = dmGameSystem::CompLabelLocalTransform(m_Position, Quat::identity(), m_Scale, m_Size, 2);

    AssertPointEquals(mat * m_BottomLeft, -2.0, -2.0);
    AssertPointEquals(mat * m_TopLeft, -2.0, 0.0);
    AssertPointEquals(mat * m_TopRight, 0.0, 0.0);
    AssertPointEquals(mat * m_BottomRight, 0.0, -2.0);

    // pivot = west
    mat = dmGameSystem::CompLabelLocalTransform(m_Position, Quat::identity(), m_Scale, m_Size, 7);

    AssertPointEquals(mat * m_BottomLeft, 0.0, -1.0);
    AssertPointEquals(mat * m_TopLeft, 0.0, 1.0);
    AssertPointEquals(mat * m_TopRight, 2.0, 1.0);
    AssertPointEquals(mat * m_BottomRight, 2.0, -1.0);
}

TEST_F(LabelTest, LabelMovesWhenChangingPosition) {
    // pivot = center
    Matrix4 mat = dmGameSystem::CompLabelLocalTransform(Point3(1.0, 1.0, 1.0), Quat::identity(), m_Scale, m_Size, 0);

    AssertPointEquals(mat * m_BottomLeft, 0.0, 0.0);
    AssertPointEquals(mat * m_TopLeft, 0.0, 2.0);
    AssertPointEquals(mat * m_TopRight, 2.0, 2.0);
    AssertPointEquals(mat * m_BottomRight, 2.0, 0.0);
}

TEST_F(LabelTest, LabelRotatesAroundPivot) {
    // pivot = center, rotation = -180
    Matrix4 mat = dmGameSystem::CompLabelLocalTransform(Point3(1.0, 1.0, 1.0), m_Rotation, m_Scale, m_Size, 0);

    AssertPointEquals(mat * m_BottomLeft, 2.0, 2.0);
    AssertPointEquals(mat * m_TopLeft, 2.0, 0.0);
    AssertPointEquals(mat * m_TopRight, 0.0, 0.0);
    AssertPointEquals(mat * m_BottomRight, 0.0, 2.0);

    // pivot = north west, rotation = -180
    mat = dmGameSystem::CompLabelLocalTransform(Point3(-1.0, -2.0, 0.0), m_Rotation, m_Scale, m_Size, 8);

    AssertPointEquals(mat * m_BottomLeft, -1.0, 0.0);
    AssertPointEquals(mat * m_TopLeft, -1.0, -2.0);
    AssertPointEquals(mat * m_TopRight, -3.0, -2.0);
    AssertPointEquals(mat * m_BottomRight, -3.0, 0.0);
}

const char* valid_label_resources[] = {"/label/valid.labelc"};
INSTANTIATE_TEST_CASE_P(Label, ResourceTest, jc_test_values_in(valid_label_resources));

const char* valid_label_gos[] = {"/label/valid_label.goc"};
INSTANTIATE_TEST_CASE_P(Label, ComponentTest, jc_test_values_in(valid_label_gos));

const char* invalid_label_gos[] = {"/label/invalid_label.goc"};
INSTANTIATE_TEST_CASE_P(Label, ComponentFailTest, jc_test_values_in(invalid_label_gos));

/* Validate gui box rendering for different GOs. */

BoxRenderParams box_render_params[] =
{
    // 9-slice params: on | Use geometries: 8 | Flip uv: off | Texture: tilesource animation
    {
        "/gui/render_box_test1.goc",
        {
            dmGameSystem::BoxVertex(Vector4(-16.000000, -16.000000, 0.0, 0.0), 0.000000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-14.000000, -16.000000, 0.0, 0.0), 0.031250, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-14.000000, -14.000000, 0.0, 0.0), 0.031250, 0.531250, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, -14.000000, 0.0, 0.0), 0.000000, 0.531250, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(14.000000, -16.000000, 0.0, 0.0), 0.468750, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(14.000000, -14.000000, 0.0, 0.0), 0.468750, 0.531250, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, -16.000000, 0.0, 0.0), 0.500000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, -14.000000, 0.0, 0.0), 0.500000, 0.531250, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-14.000000, 14.000000, 0.0, 0.0), 0.031250, 0.968750, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, 14.000000, 0.0, 0.0), 0.000000, 0.968750, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(14.000000, 14.000000, 0.0, 0.0), 0.468750, 0.968750, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, 14.000000, 0.0, 0.0), 0.500000, 0.968750, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-14.000000, 16.000000, 0.0, 0.0), 0.031250, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, 16.000000, 0.0, 0.0), 0.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(14.000000, 16.000000, 0.0, 0.0), 0.468750, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, 16.000000, 0.0, 0.0), 0.500000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0)
        },
        54,
        {0, 1, 2, 0, 2, 3, 1, 4, 5, 1, 5, 2, 4, 6, 7, 4, 7, 5, 3, 2, 8, 3, 8, 9, 2, 5, 10, 2, 10, 8, 5, 7, 11, 5, 11, 10, 9, 8, 12, 9, 12, 13, 8, 10, 14, 8, 14, 12, 10, 11, 15, 10, 15, 14}
    },
    // 9-slice params: off | Use geometries: 8 | Flip uv: off | Texture: tilesource animation
    {
        "/gui/render_box_test2.goc",
        {
            dmGameSystem::BoxVertex(Vector4(16.000000, -16.000000, 0.0, 0.0), 0.500000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, -16.000000, 0.0, 0.0), 0.000000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, 16.000000, 0.0, 0.0), 0.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, 16.000000, 0.0, 0.0), 0.500000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0)
        },
        18,
        {0, 2, 1, 0, 2, 2, 0, 3, 2, 0, 3, 3, 0, 3, 3, 0, 3, 3}
    },
    // 9-slice params: off | Use geometries: off | Flip uv: off | Texture: tilesource animation
    {
        "/gui/render_box_test3.goc",
        {
            dmGameSystem::BoxVertex(Vector4(-16.000000, -16.000000, 0.0, 0.0), 0.000000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, 16.000000, 0.0, 0.0), 0.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, 16.000000, 0.0, 0.0), 0.500000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, -16.000000, 0.0, 0.0), 0.500000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0)
        },
        6,
        {0, 2, 1, 0, 3, 2}
    },
    // 9-slice params: off | Use geometries: off | Flip uv: u | Texture: tilesource animation
    {
        "/gui/render_box_test4.goc",
        {
            dmGameSystem::BoxVertex(Vector4(-16.000000, -16.000000, 0.0, 0.0), 0.500000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, 16.000000, 0.0, 0.0), 0.500000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, 16.000000, 0.0, 0.0), 0.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, -16.000000, 0.0, 0.0), 0.000000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0)
        },
        6,
        {0, 2, 1, 0, 3, 2}
    },
    // 9-slice params: off | Use geometries: off | Flip uv: uv | Texture: tilesource animation
    {
        "/gui/render_box_test5.goc",
        {
            dmGameSystem::BoxVertex(Vector4(16.000000, 16.000000, 0.0, 0.0), 0.000000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, -16.000000, 0.0, 0.0), 0.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, -16.000000, 0.0, 0.0), 0.500000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, 16.000000, 0.0, 0.0), 0.500000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0)
        },
        6,
        {0, 2, 1, 0, 3, 2}
    },
    // 9-slice params: asymmetric | Use geometries: 8 | Flip uv: uv | Texture: tilesource animation
    {
        "/gui/render_box_test6.goc",
        {
            dmGameSystem::BoxVertex(Vector4(-16.000000, -16.000000, 0.0, 0.0), 0.500000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-12.000000, -16.000000, 0.0, 0.0), 0.437500, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-12.000000, -13.000000, 0.0, 0.0), 0.437500, 0.953125, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, -13.000000, 0.0, 0.0), 0.500000, 0.953125, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(14.000000, -16.000000, 0.0, 0.0), 0.031250, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(14.000000, -13.000000, 0.0, 0.0), 0.031250, 0.953125, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, -16.000000, 0.0, 0.0), 0.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, -13.000000, 0.0, 0.0), 0.000000, 0.953125, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-12.000000, 11.000000, 0.0, 0.0), 0.437500, 0.578125, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, 11.000000, 0.0, 0.0), 0.500000, 0.578125, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(14.000000, 11.000000, 0.0, 0.0), 0.031250, 0.578125, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, 11.000000, 0.0, 0.0), 0.000000, 0.578125, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-12.000000, 16.000000, 0.0, 0.0), 0.437500, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-16.000000, 16.000000, 0.0, 0.0), 0.500000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(14.000000, 16.000000, 0.0, 0.0), 0.031250, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(16.000000, 16.000000, 0.0, 0.0), 0.000000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 0)
        },
        54,
        {0, 1, 2, 0, 2, 3, 1, 4, 5, 1, 5, 2, 4, 6, 7, 4, 7, 5, 3, 2, 8, 3, 8, 9, 2, 5, 10, 2, 10, 8, 5, 7, 11, 5, 11, 10, 9, 8, 12, 9, 12, 13, 8, 10, 14, 8, 14, 12, 10, 11, 15, 10, 15, 14}
    },
    // 9-slice params: on | Use geometries: na | Flip uv: na | Texture: none
    {
        "/gui/render_box_test7.goc",
        {
            dmGameSystem::BoxVertex(Vector4(-1.000000, -1.000000, 0.0, 0.0), 0.000000, 0.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(1.000000, -1.000000, 0.0, 0.0), 1.000000, 0.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-1.000000, 1.000000, 0.0, 0.0), 0.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(1.000000, 1.000000, 0.0, 0.0), 1.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0)
        },
        6,
        {0, 1, 3, 0, 3, 2}
    },
    // 9-slice params: off | Use geometries: na | Flip uv: na | Texture: script
    {
        "/gui/render_box_test8.goc",
        {
            dmGameSystem::BoxVertex(Vector4(68.000000, 68.000000, 0.0, 0.0), 0.000000, 0.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(132.000000, 68.000000, 0.0, 0.0), 1.000000, 0.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(68.000000, 132.000000, 0.0, 0.0), 0.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(132.000000, 132.000000, 0.0, 0.0), 1.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0)
        },
        6,
        {0, 1, 3, 0, 3, 2}
    },
    // 9-slice params: on | Use geometries: na | Flip uv: na | Texture: script
    {
        "/gui/render_box_test9.goc",
        {
            dmGameSystem::BoxVertex(Vector4(68.000000, 68.000000, 0.0, 0.0), 0.000000, 0.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(70.000000, 68.000000, 0.0, 0.0), 0.031250, 0.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(70.000000, 70.000000, 0.0, 0.0), 0.031250, 0.031250, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(68.000000, 70.000000, 0.0, 0.0), 0.000000, 0.031250, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(130.000000, 68.000000, 0.0, 0.0), 0.968750, 0.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(130.000000, 70.000000, 0.0, 0.0), 0.968750, 0.031250, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(132.000000, 68.000000, 0.0, 0.0), 1.000000, 0.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(132.000000, 70.000000, 0.0, 0.0), 1.000000, 0.031250, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(70.000000, 130.000000, 0.0, 0.0), 0.031250, 0.968750, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(68.000000, 130.000000, 0.0, 0.0), 0.000000, 0.968750, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(130.000000, 130.000000, 0.0, 0.0), 0.968750, 0.968750, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(132.000000, 130.000000, 0.0, 0.0), 1.000000, 0.968750, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(70.000000, 132.000000, 0.0, 0.0), 0.031250, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(68.000000, 132.000000, 0.0, 0.0), 0.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(130.000000, 132.000000, 0.0, 0.0), 0.968750, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(132.000000, 132.000000, 0.0, 0.0), 1.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0)
        },
        54,
        {0, 1, 2, 0, 2, 3, 1, 4, 5, 1, 5, 2, 4, 6, 7, 4, 7, 5, 3, 2, 8, 3, 8, 9, 2, 5, 10, 2, 10, 8, 5, 7, 11, 5, 11, 10, 9, 8, 12, 9, 12, 13, 8, 10, 14, 8, 14, 12, 10, 11, 15, 10, 15, 14}
    },
    // 9-slice params: off | Use geometries: na | Flip uv: na | Texture: none
    {
        "/gui/render_box_test10.goc",
        {
            dmGameSystem::BoxVertex(Vector4(-1.000000, -1.000000, 0.0, 0.0), 0.000000, 0.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(1.000000, -1.000000, 0.0, 0.0), 1.000000, 0.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(-1.000000, 1.000000, 0.0, 0.0), 0.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0),
            dmGameSystem::BoxVertex(Vector4(1.000000, 1.000000, 0.0, 0.0), 1.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0), 0)
        },
        6,
        {0, 1, 3, 0, 3, 2}
    },
    // 9-slice params: off | Use geometries: 4 | Flip uv: na | Texture: paged atlas (64x64 texture)
    {
        "/gui/render_box_test11.goc",
        {
            dmGameSystem::BoxVertex(Vector4(-32.000000, -32.000000, 0.0, 0.0), 0.000000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0), 1),
            dmGameSystem::BoxVertex(Vector4(-32.000000, 32.000000, 0.0, 0.0), 0.000000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0),  1),
            dmGameSystem::BoxVertex(Vector4(32.000000, 32.000000, 0.0, 0.0), 0.500000, 1.000000, Vector4(1.0, 1.0, 1.0, 1.0),   1),
            dmGameSystem::BoxVertex(Vector4(32.000000, -32.000000, 0.0, 0.0), 0.500000, 0.500000, Vector4(1.0, 1.0, 1.0, 1.0),  1)
        },
        6,
        {0, 2, 1, 0, 3, 2}
    }
};
INSTANTIATE_TEST_CASE_P(BoxRender, BoxRenderTest, jc_test_values_in(box_render_params));

/* Sprite cursor property */
#define F1T3 1.0f/3.0f
#define F2T3 2.0f/3.0f
const CursorTestParams cursor_properties[] = {

    // Playback none should apply the initial cursor and keep it unchanged,
    // regardless of the animation frame rate.
    {"anim_none_0",     0.5f, 1.0f, {0.5f, 0.5f}, 2},
    {"anim_none_60",    0.5f, 1.0f, {0.5f, 0.5f}, 2},

    // Forward & backward
    {"anim_once",       0.0f, 1.0f, {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}, 5},
    {"anim_once",      -1.0f, 1.0f, {0.0f, 0.25f, 0.5f, 0.75f, 1.0f}, 5}, // Same as above, but cursor should be clamped
    {"anim_once",       1.0f, 1.0f, {1.0f, 1.0f}, 2},                     // Again, clamped, but will also be at end of anim.
    {"anim_once_back",  0.0f, 1.0f, {1.0f, 0.75f, 0.5f, 0.25f, 0.0f}, 5},
    {"anim_loop",       0.0f, 1.0f, {0.0f, 0.25f, 0.5f, 0.75f, 0.0f, 0.25f, 0.5f, 0.75f}, 8},
    {"anim_loop_back",  0.0f, 1.0f, {1.0f, 0.75f, 0.5f, 0.25f, 1.0f, 0.75f, 0.5f, 0.25f}, 8},

    // Ping-pong goes up to the "early end" and skip duplicate of "last" frame, this equals:
    // duration = orig_frame_count*2 - 2
    // In our test animation this equals; 4*2-2 = 6
    // However, the cursor will go from 0 -> 1 and back again during the whole ping pong animation.
    // This means the cursor will go in these steps: 0/3 -> 1/3 -> 2/3 -> 3/3 -> 2/3 -> 1/3
    {"anim_once_pingpong", 0.0f, 1.0f, {0.0f, F1T3, F2T3, 1.0f, F2T3, F1T3, 0.0f, 0.0f}, 8},
    {"anim_loop_pingpong", 0.0f, 1.0f, {0.0f, F1T3, F2T3, 1.0f, F2T3, F1T3, 0.0f, F1T3}, 8},

    // Cursor start
    {"anim_once",          0.5f, 1.0f, {0.5f, 0.75f, 1.0f, 1.0f}, 4},
    {"anim_once_back",    0.25f, 1.0f, {0.75f, 0.5f, 0.25f, 0.0f, 0.0f}, 5},
    {"anim_once_back",     0.5f, 1.0f, {0.5f, 0.25f, 0.0f, 0.0f}, 4},
    {"anim_loop",          0.5f, 1.0f, {0.5f, 0.75f, 0.0f, 0.25f, 0.5f, 0.75f, 0.0f}, 7},
    {"anim_loop_back",     0.5f, 1.0f, {0.5f, 0.25f, 1.0f, 0.75f, 0.5f, 0.25f, 1.0f}, 7},
    {"anim_once_pingpong", F1T3, 1.0f, {F1T3, F2T3, 1.0f, F2T3, F1T3, 0.0f, 0.0f}, 7},
    {"anim_loop_pingpong", F1T3, 1.0f, {F1T3, F2T3, 1.0f, F2T3, F1T3, 0.0f, F1T3}, 7},

    // Playback rate, x2 speed
    {"anim_once",          0.0f, 2.0f, {0.0f, 0.5f, 1.0f, 1.0f}, 4},
    {"anim_once_back",     0.0f, 2.0f, {1.0f, 0.5f, 0.0f, 0.0f}, 4},
    {"anim_loop",          0.0f, 2.0f, {0.0f, 0.5f, 0.0f, 0.5f, 0.0f}, 5},
    {"anim_loop_back",     0.0f, 2.0f, {1.0f, 0.5f, 1.0f, 0.5f, 1.0f}, 5},
    {"anim_once_pingpong", 0.0f, 2.0f, {0.0f, F2T3, F2T3, 0.0f, 0.0f}, 5},
    {"anim_loop_pingpong", 0.0f, 2.0f, {0.0f, F2T3, F2T3, 0.0f, F2T3, F2T3, 0.0f}, 7},

    // Playback rate, x0 speed
    {"anim_once",          0.0f, 0.0f, {0.0f, 0.0f, 0.0f}, 3},
    {"anim_once_back",     0.0f, 0.0f, {1.0f, 1.0f, 1.0f}, 3},
    {"anim_loop",          0.0f, 0.0f, {0.0f, 0.0f, 0.0f}, 3},
    {"anim_loop_back",     0.0f, 0.0f, {1.0f, 1.0f, 1.0f}, 3},
    {"anim_once_pingpong", 0.0f, 0.0f, {0.0f, 0.0f, 0.0f}, 3},
    {"anim_loop_pingpong", 0.0f, 0.0f, {0.0f, 0.0f, 0.0f}, 3},

    // Playback rate, -x2 speed
    {"anim_once",          0.0f, -2.0f, {0.0f, 0.0f, 0.0f}, 3},
    {"anim_once_back",     0.0f, -2.0f, {1.0f, 1.0f, 1.0f}, 3},
    {"anim_loop",          0.0f, -2.0f, {0.0f, 0.0f, 0.0f}, 3},
    {"anim_loop_back",     0.0f, -2.0f, {1.0f, 1.0f, 1.0f}, 3},
    {"anim_once_pingpong", 0.0f, -2.0f, {0.0f, 0.0f, 0.0f}, 3},
    {"anim_loop_pingpong", 0.0f, -2.0f, {0.0f, 0.0f, 0.0f}, 3},

};
INSTANTIATE_TEST_CASE_P(Cursor, CursorTest, jc_test_values_in(cursor_properties));
#undef F1T3
#undef F2T3

// Mock per-property handlers for testing
static dmHashTable64<dmhash_t> g_MockPerPropertyValues;

static dmGameObject::PropertyResult MockSpineSceneSetProperty(dmGui::HScene scene, const dmGameObject::ComponentSetPropertyParams& params)
{
    dmhash_t key;
    if (GetPropertyOptionsKey(params.m_Options, 0, &key) != dmGameObject::PROPERTY_RESULT_OK)
    {
        return dmGameObject::PROPERTY_RESULT_INVALID_KEY;
    }
    g_MockPerPropertyValues.Put(key, params.m_Value.m_Hash);
    return dmGameObject::PROPERTY_RESULT_OK;
}

static dmGameObject::PropertyResult MockSpineSceneGetProperty(dmGui::HScene scene, const dmGameObject::ComponentGetPropertyParams& params, dmGameObject::PropertyDesc& out_value)
{
    dmhash_t key;
    if (GetPropertyOptionsKey(params.m_Options, 0, &key) != dmGameObject::PROPERTY_RESULT_OK)
    {
        return dmGameObject::PROPERTY_RESULT_INVALID_KEY;
    }
    dmhash_t* value = g_MockPerPropertyValues.Get(key);
    if (!value)
    {
        return dmGameObject::PROPERTY_RESULT_NOT_FOUND;
    }
    out_value.m_Variant.m_Hash = *value;
    out_value.m_ValueType = dmGameObject::PROP_VALUE_HASHTABLE;
    return dmGameObject::PROPERTY_RESULT_OK;
}

TEST_F(GuiTest, PerPropertyRegistration)
{
    g_MockPerPropertyValues.Clear();
    g_MockPerPropertyValues.SetCapacity(8, 16);

    dmhash_t spine_scene_hash = dmHashString64("spine_scene");

    // Test registering per-property setter and getter
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompGuiRegisterSetPropertyFn(spine_scene_hash, MockSpineSceneSetProperty));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompGuiRegisterGetPropertyFn(spine_scene_hash, MockSpineSceneGetProperty));

    // Create a GUI component
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/valid_gui.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    // Test setting per-property with key
    dmGameObject::PropertyOptions options;
    dmGameObject::AddPropertyOptionsKey(&options, dmHashString64("test_node"));

    dmGameObject::PropertyVar value(dmHashString64("test_spine_scene"));
    dmGameObject::PropertyResult result = dmGameObject::SetProperty(go, dmHashString64("gui"), spine_scene_hash, options, value);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, result);

    // Test getting per-property
    dmGameObject::PropertyDesc desc;
    result = dmGameObject::GetProperty(go, dmHashString64("gui"), spine_scene_hash, options, desc);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, result);
    ASSERT_EQ(dmHashString64("test_spine_scene"), desc.m_Variant.m_Hash);

    // Test unregistering setter
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompGuiUnregisterSetPropertyFn(spine_scene_hash));

    // Verify setter no longer works
    dmGameObject::PropertyVar newValue(dmHashString64("new_spine_scene"));
    result = dmGameObject::SetProperty(go, dmHashString64("gui"), spine_scene_hash, options, newValue);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_NOT_FOUND, result);

    // But getter should still work
    result = dmGameObject::GetProperty(go, dmHashString64("gui"), spine_scene_hash, options, desc);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, result);
    ASSERT_EQ(dmHashString64("test_spine_scene"), desc.m_Variant.m_Hash);

    // Test unregistering getter
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompGuiUnregisterGetPropertyFn(spine_scene_hash));

    // Verify getter no longer works
    result = dmGameObject::GetProperty(go, dmHashString64("gui"), spine_scene_hash, options, desc);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_NOT_FOUND, result);

    // Test unregistering non-existent handler
    ASSERT_EQ(dmGameObject::RESULT_ALREADY_REGISTERED, dmGameSystem::CompGuiUnregisterSetPropertyFn(spine_scene_hash));
    ASSERT_EQ(dmGameObject::RESULT_INVALID_OPERATION, dmGameSystem::CompGuiUnregisterGetPropertyFn(spine_scene_hash));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, PerPropertyPrecedence)
{
    g_MockPerPropertyValues.Clear();
    g_MockPerPropertyValues.SetCapacity(8, 16);

    dmhash_t test_prop_hash = dmHashString64("test_prop");

    // Register per-property handlers first
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompGuiRegisterSetPropertyFn(test_prop_hash, MockSpineSceneSetProperty));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompGuiRegisterGetPropertyFn(test_prop_hash, MockSpineSceneGetProperty));

    // Create a GUI component
    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/valid_gui.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    dmGameObject::PropertyOptions options;
    dmGameObject::AddPropertyOptionsKey(&options, dmHashString64("test_node"));

    // Test that per-property handler is called (not extension handlers)
    dmGameObject::PropertyVar value(dmHashString64("per_property_value"));
    dmGameObject::PropertyResult result = dmGameObject::SetProperty(go, dmHashString64("gui"), test_prop_hash, options, value);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, result);

    dmGameObject::PropertyDesc desc;
    result = dmGameObject::GetProperty(go, dmHashString64("gui"), test_prop_hash, options, desc);
    ASSERT_EQ(dmGameObject::PROPERTY_RESULT_OK, result);
    ASSERT_EQ(dmHashString64("per_property_value"), desc.m_Variant.m_Hash);

    // Clean up
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompGuiUnregisterSetPropertyFn(test_prop_hash));
    ASSERT_EQ(dmGameObject::RESULT_OK, dmGameSystem::CompGuiUnregisterGetPropertyFn(test_prop_hash));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

class GuiLayoutChangedTest : public GuiTest
{
public:
    void SetUp() override
    {
        GuiTest::SetUp();
        m_L = m_Scriptlibcontext.m_LuaState;
        m_DisplayProfiles = 0;
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/gui/layout_changed.display_profilesc", (void**)&m_DisplayProfiles));
        dmGui::SetDisplayProfiles(m_GuiContext, m_DisplayProfiles);
        dmGui::SetPhysicalResolution(m_GuiContext, 640, 480);

        // Loading a proxy also creates its GUI components before initializing them.
        dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/gui/layout_changed.goc");
        ASSERT_NE((dmGameObject::HInstance)0, go);
        m_Scene = GetGuiComponent(m_Collection)->m_Scene;
        ASSERT_EQ(dmHashString64("Landscape"), dmGui::GetLayout(m_Scene));
    }

    void TearDown() override
    {
        dmGameObject::Final(m_Collection);
        dmGui::SetDisplayProfiles(m_GuiContext, 0);
        dmResource::Release(m_Factory, m_DisplayProfiles);
        GuiTest::TearDown();
    }

    lua_State* m_L;
    dmGui::HScene m_Scene;
    dmRender::HDisplayProfiles m_DisplayProfiles;
};

// Initial layout selection must not generate a notification when no layout change is pending.
TEST_F(GuiLayoutChangedTest, InitialLayoutWithoutResize)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(RunString(m_L, "assert(layout_changed_test.layout_at_init == hash('Landscape'))"));
    ASSERT_TRUE(RunString(m_L, "assert(#layout_changed_test.messages == 0)"));
}

// Layout callbacks must dispatch the correct payload using aligned message storage under UBSan.
TEST_F(GuiLayoutChangedTest, LayoutCallbackAfterInit)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    dmGui::TestApplyLayoutCallback(m_Scene, dmHashString64("Square"));
    ASSERT_TRUE(RunString(m_L,
        "assert(#layout_changed_test.messages == 1)\n"
        "local message = layout_changed_test.messages[1]\n"
        "assert(message.initialized)\n"
        "assert(message.previous_id == hash('Landscape'))\n"
        "assert(message.id == hash('Square'))\n"
        "assert(message.position == 40)"));
}

// Coalesce pre-init resizes without calling Lua early or overwriting init's node changes (#8250).
TEST_F(GuiLayoutChangedTest, ResizeBeforeInit)
{
    dmGui::SetPhysicalResolution(m_GuiContext, 480, 640);
    dmGui::SetPhysicalResolution(m_GuiContext, 480, 480);
    ASSERT_TRUE(RunString(m_L, "assert(#layout_changed_test.messages == 0)"));
    ASSERT_EQ(dmHashString64("Square"), dmGui::GetLayout(m_Scene));

    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(RunString(m_L,
        "assert(layout_changed_test.layout_at_init == hash('Square'))\n"
        "assert(layout_changed_test.position_at_init == 40)\n"
        "assert(#layout_changed_test.messages == 1)\n"
        "local message = layout_changed_test.messages[1]\n"
        "assert(message.initialized)\n"
        "assert(message.previous_id == hash('Landscape'))\n"
        "assert(message.id == hash('Square'))\n"
        "assert(message.position == 99)"));

    dmGui::SetPhysicalResolution(m_GuiContext, 480, 480);
    ASSERT_TRUE(RunString(m_L, "assert(#layout_changed_test.messages == 1)"));
    dmGui::SetPhysicalResolution(m_GuiContext, 480, 640);
    ASSERT_TRUE(RunString(m_L,
        "assert(#layout_changed_test.messages == 2)\n"
        "local message = layout_changed_test.messages[2]\n"
        "assert(message.initialized)\n"
        "assert(message.previous_id == hash('Square'))\n"
        "assert(message.id == hash('Portrait'))\n"
        "assert(message.position == 30)"));
}

// Returning to the initial layout before init must not emit a net-zero layout change.
TEST_F(GuiLayoutChangedTest, ResizeBackBeforeInit)
{
    dmGui::SetPhysicalResolution(m_GuiContext, 480, 640);
    dmGui::SetPhysicalResolution(m_GuiContext, 640, 480);
    ASSERT_TRUE(RunString(m_L, "assert(#layout_changed_test.messages == 0)"));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(RunString(m_L,
        "assert(layout_changed_test.layout_at_init == hash('Landscape'))\n"
        "assert(#layout_changed_test.messages == 0)"));
}

// gui.set_layout() during init must notify only after the script finishes initializing.
TEST_F(GuiLayoutChangedTest, SetLayoutInInit)
{
    ASSERT_TRUE(RunString(m_L, "layout_changed_test.layout_in_init = 'Square'"));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(RunString(m_L,
        "assert(#layout_changed_test.messages == 1)\n"
        "local message = layout_changed_test.messages[1]\n"
        "assert(message.initialized)\n"
        "assert(message.previous_id == hash('Landscape'))\n"
        "assert(message.id == hash('Square'))\n"
        "assert(message.position == 99)"));
}

// An explicit layout selected in init must replace the pending resize notification's current layout.
TEST_F(GuiLayoutChangedTest, InitOverridesPendingLayout)
{
    dmGui::SetPhysicalResolution(m_GuiContext, 480, 640);
    ASSERT_TRUE(RunString(m_L, "layout_changed_test.layout_in_init = 'Square'"));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(RunString(m_L,
        "assert(layout_changed_test.layout_at_init == hash('Portrait'))\n"
        "assert(#layout_changed_test.messages == 1)\n"
        "local message = layout_changed_test.messages[1]\n"
        "assert(message.initialized)\n"
        "assert(message.previous_id == hash('Landscape'))\n"
        "assert(message.id == hash('Square'))"));
}

// Restoring the original layout in init must cancel the pending resize notification.
TEST_F(GuiLayoutChangedTest, InitRestoresOriginalLayout)
{
    dmGui::SetPhysicalResolution(m_GuiContext, 480, 640);
    ASSERT_TRUE(RunString(m_L, "layout_changed_test.layout_in_init = 'Landscape'"));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(RunString(m_L, "assert(#layout_changed_test.messages == 0)"));
}

// A failed init must leave layout notifications deferred rather than calling an uninitialized script.
TEST_F(GuiLayoutChangedTest, InitFailureDoesNotNotify)
{
    dmGui::SetPhysicalResolution(m_GuiContext, 480, 640);
    ASSERT_TRUE(RunString(m_L, "layout_changed_test.fail_init = true"));
    ASSERT_FALSE(dmGameObject::Init(m_Collection));
    dmGui::SetPhysicalResolution(m_GuiContext, 480, 480);
    ASSERT_TRUE(RunString(m_L, "assert(#layout_changed_test.messages == 0)"));
}

// Finalization must discard pending changes, and reload must flush only after the new init succeeds.
TEST_F(GuiLayoutChangedTest, FinalAndReload)
{
    ASSERT_TRUE(RunString(m_L, "layout_changed_test.layout_in_init = 'Square'"));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(RunString(m_L,
        "layout_changed_test.messages = {}\n"
        "layout_changed_test.layout_in_final = 'Portrait'"));

    ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/gui/layout_changed.guic", 0));
    ASSERT_TRUE(RunString(m_L,
        "assert(layout_changed_test.init_count == 2)\n"
        "assert(layout_changed_test.final_count == 1)\n"
        "assert(#layout_changed_test.messages == 1)\n"
        "local message = layout_changed_test.messages[1]\n"
        "assert(message.initialized)\n"
        "assert(message.previous_id == hash('Landscape'))\n"
        "assert(message.id == hash('Square'))\n"
        "assert(message.position == 99)"));

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    ASSERT_TRUE(RunString(m_L,
        "assert(layout_changed_test.final_count == 2)\n"
        "assert(#layout_changed_test.messages == 1)"));
}

// Shared GUI resources must keep old layout descriptors alive through every final() on repeated reloads.
TEST_F(GuiLayoutChangedTest, ReloadSharedSceneKeepsFinalLayoutsAlive)
{
    dmGameObject::HInstance go = dmGameObject::New(m_Collection, "/gui/layout_changed.goc");
    ASSERT_NE((dmGameObject::HInstance)0, go);
    ASSERT_TRUE(RunString(m_L, "layout_changed_test.layout_in_init = 'Square'"));
    ASSERT_TRUE(dmGameObject::Init(m_Collection));
    ASSERT_TRUE(RunString(m_L,
        "assert(layout_changed_test.init_count == 2)\n"
        "layout_changed_test.messages = {}\n"
        "layout_changed_test.layout_in_final = 'Portrait'"));

    for (uint32_t i = 0; i < 2; ++i)
        ASSERT_EQ(dmResource::RESULT_OK, dmResource::ReloadResource(m_Factory, "/gui/layout_changed.guic", 0));

    ASSERT_TRUE(RunString(m_L,
        "assert(layout_changed_test.init_count == 6)\n"
        "assert(layout_changed_test.final_count == 4)\n"
        "assert(#layout_changed_test.messages == 4)\n"
        "for _, message in ipairs(layout_changed_test.messages) do\n"
        "    assert(message.initialized)\n"
        "    assert(message.id == hash('Square'))\n"
        "    assert(message.position == 99)\n"
        "end"));
    ASSERT_TRUE(dmGameObject::Final(m_Collection));
    ASSERT_TRUE(RunString(m_L, "assert(layout_changed_test.final_count == 6)"));
}

TEST_F(GuiTest, GuiCustomPropertiesFromDDF)
{
    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/valid_gui.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    dmGameSystem::GuiComponent* gui_component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0x0, gui_component);

    dmGui::HNode node = dmGui::GetNodeById(gui_component->m_Scene, "custom_props");
    ASSERT_NE(dmGui::INVALID_HANDLE, node);

    dmGui::CustomProperty property = {};
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_string"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_STRING, property.m_Type);
    ASSERT_STREQ("component", property.m_String);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));
}

TEST_F(GuiTest, GuiCustomPropertiesFromLayoutDDF)
{
    dmRender::HDisplayProfiles display_profiles = 0;
    ASSERT_EQ(dmResource::RESULT_OK, dmResource::Get(m_Factory, "/display_profiles/gui_layout_no_auto.display_profilesc", (void**)&display_profiles));
    dmGui::SetDisplayProfiles(m_GuiContext, display_profiles);

    ASSERT_TRUE(dmGameObject::Init(m_Collection));

    dmGameObject::HInstance go = Spawn(m_Factory, m_Collection, "/gui/custom_properties_layout.goc", dmHashString64("/go"), 0, Point3(0, 0, 0), Quat(0, 0, 0, 1), Vector3(1, 1, 1));
    ASSERT_NE(0, go);

    dmGameSystem::GuiComponent* gui_component = GetGuiComponent(m_Collection);
    ASSERT_NE((void*)0x0, gui_component);

    dmGui::HNode node = dmGui::GetNodeById(gui_component->m_Scene, "custom_props_layout");
    ASSERT_NE(dmGui::INVALID_HANDLE, node);

    dmGui::CustomProperty property = {};
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_string"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_STRING, property.m_Type);
    ASSERT_STREQ("default", property.m_String);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_number"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_NUMBER, property.m_Type);
    ASSERT_NEAR(1.0f, property.m_Number, EPSILON);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_boolean"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_BOOLEAN, property.m_Type);
    ASSERT_TRUE(property.m_Boolean);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_vector3"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_VECTOR3, property.m_Type);
    ASSERT_VEC3(Vector3(1.0f, 2.0f, 3.0f), property.m_Vector3);

    dmGui::TestApplyLayoutCallback(gui_component->m_Scene, dmHashString64("Landscape"));

    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_string"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_STRING, property.m_Type);
    ASSERT_STREQ("landscape", property.m_String);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_number"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_NUMBER, property.m_Type);
    ASSERT_NEAR(2.0f, property.m_Number, EPSILON);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_boolean"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_BOOLEAN, property.m_Type);
    ASSERT_FALSE(property.m_Boolean);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_vector3"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_VECTOR3, property.m_Type);
    ASSERT_VEC3(Vector3(4.0f, 5.0f, 6.0f), property.m_Vector3);

    dmGui::TestApplyLayoutCallback(gui_component->m_Scene, dmHashString64("Portrait"));

    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_string"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_STRING, property.m_Type);
    ASSERT_STREQ("default", property.m_String);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_number"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_NUMBER, property.m_Type);
    ASSERT_NEAR(1.0f, property.m_Number, EPSILON);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_boolean"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_BOOLEAN, property.m_Type);
    ASSERT_TRUE(property.m_Boolean);
    ASSERT_EQ(dmGui::RESULT_OK, dmGui::GetNodeCustomProperty(gui_component->m_Scene, node, dmHashString64("test_custom_vector3"), &property));
    ASSERT_EQ(dmGui::CUSTOM_PROPERTY_TYPE_VECTOR3, property.m_Type);
    ASSERT_VEC3(Vector3(1.0f, 2.0f, 3.0f), property.m_Vector3);

    ASSERT_TRUE(dmGameObject::Final(m_Collection));

    dmGui::SetDisplayProfiles(m_GuiContext, 0);
    dmResource::Release(m_Factory, display_profiles);
}
