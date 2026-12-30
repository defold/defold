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

#ifndef DM_GAMESYS_COMP_SPRITE_RENDER_H
#define DM_GAMESYS_COMP_SPRITE_RENDER_H

#include <dmsdk/dlib/vmath.h>
#include <dmsdk/gamesys/resources/res_sprite.h>

#include "../gamesys_private.h"

namespace dmGameSystem
{
    struct ComponentRenderCallbacks;

    enum SpriteTableType
    {
        SPRITE_TABLE_TRANSFORMS,
        SPRITE_TABLE_DRAWS,
        SPRITE_TABLE_TEXTURES,
        SPRITE_TABLE_ATTRIBUTES,
    };

    // Sprites can share draw data even when their size, pose or flips differ.
    struct SpriteRenderTransform
    {
        dmVMath::Matrix4 m_World;
        float            m_Width;
        float            m_Height;
        uint32_t         m_RenderOrder;
        uint8_t          m_FlipHorizontal : 1;
        uint8_t          m_FlipVertical : 1;
    };

    // Consecutive sprites with matching draw inputs share one record. Each
    // consumes its own transform from the first table, in capture order.
    // Overrides, attributes and constants are frame-owned copies.
    struct SpriteRenderData
    {
        dmVMath::Vector4                        m_Slice9;
        DynamicAttributeInfo                    m_Attributes;
        const SpriteResource*                   m_Resource;
        const SpriteTexture*                    m_TextureOverrides;
        const MaterialResource*                 m_MaterialOverride;
        dmRender::HNamedConstantBuffer          m_Constants;
        dmhash_t                                m_CurrentAnimation;
        uint32_t                                m_Count;
        uint32_t                                m_CurrentAnimationFrame;
        uint32_t                                m_MixedHash;
        uint32_t                                m_AnimationDataHash;
        uint8_t                                 m_NumTextureOverrides;
        uint8_t                                 m_UseSlice9 : 1;
    };

    /** Set the callbacks that own sprite rendering from first use through world destruction. */
    void GetSpriteRenderCallbacks(ComponentRenderCallbacks* callbacks);
}

#endif // DM_GAMESYS_COMP_SPRITE_RENDER_H
