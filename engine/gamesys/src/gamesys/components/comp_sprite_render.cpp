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

#include "comp_sprite_render.h"

#include <string.h>

#include <dlib/memprofile.h>
#include <dlib/profile.h>
#include <dmsdk/gamesys/resources/res_material.h>
#include <dmsdk/gamesys/resources/res_textureset.h>
#include <dmsdk/gamesys/resources/res_texture.h>
#include <graphics/graphics.h>
#include <render/render.h>

#include "../geometry.h"
#include "../component_render.h"

DM_PROPERTY_EXTERN(rmtp_Components);
DM_PROPERTY_U32(rmtp_Sprite, 0, PROFILE_PROPERTY_FRAME_RESET, "# components", &rmtp_Components);
DM_PROPERTY_U32(rmtp_SpriteVertexCount, 0, PROFILE_PROPERTY_FRAME_RESET, "# vertices", &rmtp_Sprite);
DM_PROPERTY_U32(rmtp_SpriteVertexSize, 0, PROFILE_PROPERTY_FRAME_RESET, "size of vertices in bytes", &rmtp_Sprite);
DM_PROPERTY_U32(rmtp_SpriteIndexSize, 0, PROFILE_PROPERTY_FRAME_RESET, "size of indices in bytes", &rmtp_Sprite);

namespace dmGameSystem
{
    using namespace dmVMath;

    // Untrimmed sprites use two triangles per quad.
    static const uint8_t QUAD_VERTEX_COUNT = 4;
    static const uint8_t QUAD_INDEX_COUNT  = 6;

    // Resolved geometry, UVs and texture transforms for one animation frame.
    struct AnimationData
    {
        const dmGameSystemDDF::TextureSetAnimation* m_Animations[dmRender::RenderObject::MAX_TEXTURE_COUNT];
        const dmGameSystemDDF::SpriteGeometry*      m_Geometries[dmRender::RenderObject::MAX_TEXTURE_COUNT];
        uint32_t                                    m_Frames[dmRender::RenderObject::MAX_TEXTURE_COUNT];
        uint32_t                                    m_VertexCount;
        uint32_t                                    m_IndicesCount;
        float                                       m_PageIndices[dmRender::RenderObject::MAX_TEXTURE_COUNT];
        // Packed column-major transforms from the unit square to atlas coordinates.
        float                                       m_TextureTransformsPacked[dmRender::RenderObject::MAX_TEXTURE_COUNT][9];
        uint8_t                                     m_CanUseQuads : 1;
    };

    // Reusable scratch space and GPU buffers, allocated on the first non-empty frame.
    struct SpriteDrawBuffers
    {
        dmArray<dmGraphics::VertexAttributeInfo> m_AttributeScratch;
        dmArray<dmRender::RenderObject*>         m_RenderObjects;
        dmArray<Vector4>                         m_ScratchPositionWorld;
        dmArray<Vector4>                         m_ScratchPositionLocal;
        dmArray<float>                           m_ScratchUVs[dmRender::RenderObject::MAX_TEXTURE_COUNT];
        dmRender::HBufferedRenderBuffer          m_VertexBuffer;
        dmRender::HBufferedRenderBuffer          m_IndexBuffer;
        uint8_t*                                 m_VertexBufferData;
        uint8_t*                                 m_VertexBufferWritePtr;
        uint8_t*                                 m_IndexBufferData;
        uint8_t*                                 m_IndexBufferWritePtr;
        size_t                                   m_IndexMemorySize;
        dmRender::HRenderItemDispatch            m_RenderDispatch;
        uint32_t                                 m_RenderObjectsInUse;
        uint32_t                                 m_VertexMemorySize;
        uint32_t                                 m_VertexCount;
        uint32_t                                 m_DispatchCount;
        uint8_t                                  m_Supports32BitIndices : 1;
        uint8_t                                  m_UseLocalIndices : 1;
        uint8_t                                  m_Is16BitIndex : 1;
    };

    struct SpriteRenderItem
    {
        Vector4                      m_SizeAndPivot;
        dmRender::HRenderItem        m_Item;
        const SpriteRenderTransform* m_Transform;
        const SpriteRenderData*      m_Input;
        uint32_t                     m_AnimationIndex;
        uint16_t                     m_VertexCount;
    };

    // The dispatch uses stable indices into this array. Each capture appends
    // its own inputs, even if a collection is visited twice in the same frame.
    struct SpriteRenderState
    {
        dmHashTable32<uint32_t>      m_AnimationIndices;
        dmArray<AnimationData>       m_Animations;
        dmArray<SpriteRenderItem>    m_Items;
        SpriteDrawBuffers*           m_Buffers;
        uint32_t                     m_ActiveCount;
        uint32_t                     m_PreviousCount;
        uint32_t                     m_NextOrder;
        uint32_t                     m_VertexBytes;
        uint32_t                     m_MinVertexStride;
        uint32_t                     m_MaxVertexStride;
        uint32_t                     m_MinStrideCount;
        uint32_t                     m_IndexCount;
    };

    static inline dmRender::HMaterial GetSpriteMaterial(const SpriteRenderData* input)
    {
        const MaterialResource* material = input->m_MaterialOverride ? input->m_MaterialOverride : input->m_Resource->m_Material;
        return material->m_Material;
    }

    static inline TextureSetResource* GetTextureSetByIndex(const SpriteRenderData* input, uint32_t index)
    {
        if (index < input->m_NumTextureOverrides && input->m_TextureOverrides[index].m_TextureSet)
        {
            return input->m_TextureOverrides[index].m_TextureSet;
        }

        return input->m_Resource->m_Textures[index].m_TextureSet;
    }

    static const SpriteRenderData* GetSprite(SpriteRenderState* state, uint32_t index)
    {
        return state->m_Items[index].m_Input;
    }

    static AnimationData* GetSpriteAnimation(SpriteRenderState* state, uint32_t index)
    {
        return &state->m_Animations[state->m_Items[index].m_AnimationIndex];
    }

    static void DeleteSpriteBuffers(dmRender::HRenderContext context, SpriteDrawBuffers* renderer)
    {
        if (renderer->m_RenderDispatch)
        {
            dmRender::UnregisterRenderListDispatch(context, renderer->m_RenderDispatch);
        }

        for (uint32_t i = 0; i < renderer->m_RenderObjects.Size(); ++i)
        {
            delete renderer->m_RenderObjects[i];
        }

        dmRender::DeleteBufferedRenderBuffer(context, renderer->m_VertexBuffer);
        dmRender::DeleteBufferedRenderBuffer(context, renderer->m_IndexBuffer);
        free(renderer->m_VertexBufferData);
        free(renderer->m_IndexBufferData);
        delete renderer;
    }

    static inline dmRender::HMaterial GetRenderMaterial(dmRender::HRenderContext render_context, const SpriteRenderData* input)
    {
        dmRender::HMaterial context_material = dmRender::GetContextMaterial(render_context);
        return context_material ? context_material : GetSpriteMaterial(input);
    }

    static inline void FillWriteVertexAttributeParams(dmGraphics::WriteAttributeParams* params,
                                                      const dmGraphics::VertexAttributeInfos* attribute_infos,
                                                      const float** world_matrix,
                                                      const float** positions_world_space,
                                                      const float** positions_local_space,
                                                      const float** uv_channels, uint8_t uv_channels_count,
                                                      const float** pi_channels, uint8_t pi_channels_count,
                                                      const float** tt_channels, uint8_t tt_channels_count)
    {
        memset(params, 0, sizeof(dmGraphics::WriteAttributeParams));
        params->m_VertexAttributeInfos = attribute_infos;
        params->m_StepFunction         = dmGraphics::VERTEX_STEP_FUNCTION_VERTEX;

        // Per vertex channels
        dmGraphics::SetWriteAttributeStreamDesc(&params->m_PositionsWorldSpace, positions_world_space, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4, 1, false);
        dmGraphics::SetWriteAttributeStreamDesc(&params->m_PositionsLocalSpace, positions_local_space, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4, 1, false);
        dmGraphics::SetWriteAttributeStreamDesc(&params->m_TexCoords, uv_channels, dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2, uv_channels_count, false);

        // Global channels (data repeated per vertex)
        dmGraphics::SetWriteAttributeStreamDesc(&params->m_WorldMatrix, world_matrix, dmGraphics::VertexAttribute::VECTOR_TYPE_MAT4, 1, true);
        dmGraphics::SetWriteAttributeStreamDesc(&params->m_PageIndices, pi_channels, dmGraphics::VertexAttribute::VECTOR_TYPE_SCALAR, pi_channels_count, true);
        dmGraphics::SetWriteAttributeStreamDesc(&params->m_TextureTransform2D, tt_channels, dmGraphics::VertexAttribute::VECTOR_TYPE_MAT3, tt_channels_count, true);
    }

    static inline void GetPivot(const AnimationData* animation_data, float* out_x_pivot, float* out_y_pivot)
    {
        // We always use the first geometry for the vertices
        *out_x_pivot = 0.f;
        *out_y_pivot = 0.f;
        const dmGameSystemDDF::SpriteGeometry* geometry = animation_data->m_Geometries[0]; // textures_num == 0 then all elements in the array should 0x0
        if (geometry)
        {
            *out_x_pivot = geometry->m_PivotX;
            *out_y_pivot = geometry->m_PivotY;
        }
    }

    // The input flips mirror the pivot, so flipping matches a negative scale on the unflipped sprite.
    static inline void GetFlippedPivot(const SpriteRenderTransform& transform, const AnimationData* data, float* out_x_pivot, float* out_y_pivot)
    {
        GetPivot(data, out_x_pivot, out_y_pivot);
        if (transform.m_FlipHorizontal)
        {
            *out_x_pivot = -*out_x_pivot;
        }

        if (transform.m_FlipVertical)
        {
            *out_y_pivot = -*out_y_pivot;
        }
    }

    static void GetSpriteCounts(const AnimationData* data, bool slice9, uint16_t* vertices, uint16_t* indices)
    {
        if (data->m_CanUseQuads)
        {
            *vertices = slice9 ? SLICE9_VERTEX_COUNT : QUAD_VERTEX_COUNT;
            *indices = slice9 ? SLICE9_INDEX_COUNT : QUAD_INDEX_COUNT;
        }
        else
        {
            *vertices = data->m_VertexCount;
            *indices = data->m_IndicesCount;
        }
    }

    static void CreateVertexDataSlice9(
        const SpriteRenderData* input,
        uint8_t* vertices,
        uint8_t* indices,
        bool is_indices_16_bit,
        bool has_world_position_attribute,
        bool has_local_position_attribute,
        const SpriteRenderTransform& transform,
        uint32_t vertex_offset,
        AnimationData* anim_data,
        dmArray<float>* scratch_uvs,
        float* scratch_uv_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT],
        float* scratch_pi_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT],
        float* scratch_tt_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT],
        dmArray<dmVMath::Vector4>* scratch_positions_world,
        dmArray<dmVMath::Vector4>* scratch_positions_local,
        dmGraphics::VertexAttributeInfos* sprite_infos)
    {
        const Matrix4& world_matrix = transform.m_World;
        const Vector4 slice9 = input->m_Slice9;
        const uint8_t texture_num = input->m_Resource->m_NumTextures;
        float pivot_x, pivot_y;
        GetFlippedPivot(transform, anim_data, &pivot_x, &pivot_y);
        Slice9Params slice9_params = {};
        slice9_params.m_Width = transform.m_Width;
        slice9_params.m_Height = transform.m_Height;
        slice9_params.m_Slice9[0] = slice9.getX();
        slice9_params.m_Slice9[1] = slice9.getY();
        slice9_params.m_Slice9[2] = slice9.getZ();
        slice9_params.m_Slice9[3] = slice9.getW();
        slice9_params.m_PivotX = 0.5f + pivot_x;
        slice9_params.m_PivotY = 0.5f + pivot_y;
        slice9_params.m_FlipHorizontal = transform.m_FlipHorizontal != 0;
        slice9_params.m_FlipVertical = transform.m_FlipVertical != 0;

        // The driving animation determines the geometry, including flipped borders.
        if (texture_num != 0 && anim_data->m_Animations[0])
        {
            slice9_params.m_FlipHorizontal ^= anim_data->m_Animations[0]->m_FlipHorizontal != 0;
            slice9_params.m_FlipVertical ^= anim_data->m_Animations[0]->m_FlipVertical != 0;
        }

        const uint8_t uv_channels_count = texture_num != 0 ? texture_num : 1;
        for (uint8_t i = 0; i < uv_channels_count; ++i)
        {
            dmArray<float>& uvs = scratch_uvs[i];
            uvs.EnsureSize(SLICE9_VERTEX_COUNT * 2);
            scratch_uv_ptrs[i] = uvs.Begin();
            scratch_pi_ptrs[i] = &anim_data->m_PageIndices[i];
            scratch_tt_ptrs[i] = &anim_data->m_TextureTransformsPacked[i][0];

            if (texture_num == 0)
            {
                const float tc[8] = { 0, 0, 0, 1, 1, 1, 1, 0 };
                GenerateSlice9TexCoords(slice9_params, transform.m_Width, transform.m_Height, tc, uvs.Begin());
                continue;
            }

            const uint32_t frame_index = anim_data->m_Frames[i];
            const dmGameSystemDDF::TextureSetAnimation* animation = anim_data->m_Animations[i];
            if (frame_index == 0xFFFFFFFF || !animation)
            {
                // Keep missing texture channels in their original slots.
                memset(uvs.Begin(), 0, uvs.Size() * sizeof(float));
                continue;
            }

            const TextureSetResource* texture_set_resource = GetTextureSetByIndex(input, i);
            const dmGameSystemDDF::TextureSet* texture_set_ddf = texture_set_resource->m_TextureSet;
            const float* tc = (const float*) texture_set_ddf->m_TexCoords.m_Data + frame_index * 8;
            Slice9Params uv_params = slice9_params;
            uv_params.m_FlipHorizontal = (transform.m_FlipHorizontal != 0) ^ (animation->m_FlipHorizontal != 0);
            uv_params.m_FlipVertical = (transform.m_FlipVertical != 0) ^ (animation->m_FlipVertical != 0);
            GenerateSlice9TexCoords(uv_params, texture_set_ddf->m_Width, texture_set_ddf->m_Height, tc, uvs.Begin());
        }

        if (has_world_position_attribute)
        {
            scratch_positions_world->EnsureSize(SLICE9_VERTEX_COUNT);
        }

        if (has_local_position_attribute)
        {
            scratch_positions_local->EnsureSize(SLICE9_VERTEX_COUNT);
        }

        const float* world_matrix_channels[] = { (float*) &world_matrix };
        const float* local_position_channels[] = { (float*) scratch_positions_local->Begin() };
        const float* world_position_channels[] = { (float*) scratch_positions_world->Begin() };

        dmGraphics::WriteAttributeParams params = {};
        FillWriteVertexAttributeParams(&params,
                                       sprite_infos,
                                       world_matrix_channels,
                                       world_position_channels,
                                       local_position_channels,
                                       (const float**) scratch_uv_ptrs,
                                       uv_channels_count,
                                       (const float**) scratch_pi_ptrs,
                                       uv_channels_count,
                                       (const float**) scratch_tt_ptrs,
                                       uv_channels_count);

        float positions[SLICE9_VERTEX_COUNT * 2];
        if (has_local_position_attribute || has_world_position_attribute)
        {
            GenerateSlice9Positions(slice9_params, positions);
        }

        for (uint32_t vertex_index = 0; vertex_index < SLICE9_VERTEX_COUNT; ++vertex_index)
        {
            if (has_local_position_attribute || has_world_position_attribute)
            {
                // Local space includes size; the world matrix supplies the input transform.
                const Vector4 local_pos(positions[vertex_index * 2] * transform.m_Width,
                                        positions[vertex_index * 2 + 1] * transform.m_Height, 0.0f, 1.0f);
                if (has_local_position_attribute)
                {
                    (*scratch_positions_local)[vertex_index] = local_pos;
                }

                if (has_world_position_attribute)
                {
                    (*scratch_positions_world)[vertex_index] = world_matrix * local_pos;
                }
            }

            vertices = dmGraphics::WriteAttributes(vertices, vertex_index, 1, params);
        }

        const uint16_t* slice9_indices = GetSlice9Indices();
        if (is_indices_16_bit)
        {
            for (uint32_t i = 0; i < SLICE9_INDEX_COUNT; ++i)
            {
                ((uint16_t*) indices)[i] = vertex_offset + slice9_indices[i];
            }
        }
        else
        {
            for (uint32_t i = 0; i < SLICE9_INDEX_COUNT; ++i)
            {
                ((uint32_t*) indices)[i] = vertex_offset + slice9_indices[i];
            }
        }
    }

    static void ResolveAnimationData(const SpriteRenderData* input, AnimationData* data)
    {
        dmhash_t anim_id = input->m_CurrentAnimation;
        uint32_t current_anim_frame_index = input->m_CurrentAnimationFrame;

        // For the first texture set, we figure out the actual frame index,
        // and from that index we figure out the name of that single frame animation.
        // We can then use that frame animation name to lookup an animation with same name in another atlas
        dmhash_t frame_anim_id = 0xFFFFFFFFFFFFFFFF;

        bool uses_geometries = false;

        uint8_t texture_num = input->m_Resource->m_NumTextures;
        for (uint8_t i = 0; i < texture_num; ++i)
        {
            TextureSetResource* resource = GetTextureSetByIndex(input, i);

            const dmGameSystemDDF::TextureSet* texture_set_ddf = resource->m_TextureSet;
            const uint32_t* frame_indices = texture_set_ddf->m_FrameIndices.m_Data;
            const uint32_t* page_indices = texture_set_ddf->m_PageIndices.m_Data;
            const dmGameSystemDDF::SpriteGeometry* geometries = texture_set_ddf->m_Geometries.m_Data;

            uint32_t* anim_index = resource->m_AnimationIds.Get(anim_id);
            if (anim_index)
            {
                data->m_Animations[i] = &texture_set_ddf->m_Animations[*anim_index];
            }
            else
            {
                data->m_Animations[i] = &texture_set_ddf->m_Animations[0]; // If the animation doesn't exist in the atlas, then fallback to the first animation (old behavior)

            }

            uint32_t frame_index = 0xFFFFFFFF;
            if (frame_anim_id == 0xFFFFFFFFFFFFFFFF)
            {
                // An inline reload can shorten the animation between capture and drawing.
                const dmGameSystemDDF::TextureSetAnimation* animation = data->m_Animations[i];
                uint32_t anim_frame_index = animation->m_Start + current_anim_frame_index;
                if (anim_frame_index >= animation->m_End)
                {
                    anim_frame_index = animation->m_Start;
                }

                frame_index = frame_indices[anim_frame_index];

                // The name hash of the current single frame animation
                if (frame_index < texture_set_ddf->m_ImageNameHashes.m_Count)
                {
                    frame_anim_id = texture_set_ddf->m_ImageNameHashes[frame_index];
                }
            }
            else
            {
                // Use the name hash of the current single frame animation from the driving atlas
                // to lookup the frame number in this atlas
                uint32_t* resource_frame_index = resource->m_FrameIds.Get(frame_anim_id);
                if (!resource_frame_index)
                {
                    // Missing image in this atlas, we need to skip this texture slot
                    data->m_Frames[i] = 0xFFFFFFFF;
                    continue;
                }

                frame_index = *resource_frame_index;
            }

            data->m_Frames[i]       = frame_index;
            data->m_PageIndices[i]  = (float) page_indices[frame_index];
            data->m_Geometries[i]   = &geometries[frame_index];

            const float* tex_coords = (const float*) texture_set_ddf->m_TexCoords.m_Data;
            const float* tc         = &tex_coords[frame_index * 4 * 2];

            // Full 2D affine from unit square (s,t) to atlas: p = mat * vec3(s,t,1). GLSL mat3 columns are
            // [0]=∂p/∂s, [1]=∂p/∂t, [2]=translation (BL). Corner order from TextureSetGenerator.putRect:
            // unrotated: BL, TL, TR, BR; rotated 90° CW in atlas: TL, TR, BR, BL.
            // Same uv_rotated test as slice-9 in this file (geometry->m_Rotated is not needed here — particles can match).
            const bool uv_rotated = (tc[0] != tc[2]) && (tc[3] != tc[5]);
            float* tt_packed = data->m_TextureTransformsPacked[i];
            if (uv_rotated)
            {
                tt_packed[0] = tc[4] - tc[6];
                tt_packed[1] = tc[5] - tc[7];
                tt_packed[2] = 0.0f;
                tt_packed[3] = tc[0] - tc[6];
                tt_packed[4] = tc[1] - tc[7];
                tt_packed[5] = 0.0f;
                tt_packed[6] = tc[6];
                tt_packed[7] = tc[7];
                tt_packed[8] = 1.0f;
            }
            else
            {
                tt_packed[0] = tc[6] - tc[0];
                tt_packed[1] = tc[7] - tc[1];
                tt_packed[2] = 0.0f;
                tt_packed[3] = tc[2] - tc[0];
                tt_packed[4] = tc[3] - tc[1];
                tt_packed[5] = 0.0f;
                tt_packed[6] = tc[0];
                tt_packed[7] = tc[1];
                tt_packed[8] = 1.0f;
            }

            uses_geometries |= data->m_Geometries[i]->m_TrimMode != dmGameSystemDDF::SPRITE_TRIM_MODE_OFF;
        }

        data->m_CanUseQuads = !uses_geometries || data->m_Geometries[0]->m_TrimMode == dmGameSystemDDF::SPRITE_TRIM_MODE_OFF;

        if (!data->m_CanUseQuads)
        {
            const dmGameSystemDDF::SpriteGeometry* geometry = data->m_Geometries[0];
            data->m_VertexCount = geometry->m_Vertices.m_Count / 2;
            data->m_IndicesCount = geometry->m_Indices.m_Count;
        }
    }

    static void ResolveUVDataFromQuads(
        const SpriteRenderData* input,
        const SpriteRenderTransform& transform,
        AnimationData* data,
        dmArray<float>* scratch_uvs,
        float* scratch_uv_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT],
        float* scratch_pi_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT],
        float* tex_transform_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT])
    {
        static int tex_coord_order[] = {
            0, 1, 2, 2, 3, 0,    // no flip
            3, 2, 1, 1, 0, 3,    // flip h
            1, 0, 3, 3, 2, 1,    // flip v
            2, 3, 0, 0, 1, 2     // flip hv
        };
        uint16_t flip_horizontal = transform.m_FlipHorizontal;
        uint16_t flip_vertical = transform.m_FlipVertical;
        uint8_t texture_num = input->m_Resource->m_NumTextures;

        for (uint8_t i = 0; i < texture_num; ++i)
        {
            dmArray<float>& uvs = scratch_uvs[i];

            uint32_t frame_index = data->m_Frames[i];
            const dmGameSystemDDF::TextureSetAnimation* animation_ddf = data->m_Animations[i];
            if (frame_index == 0xFFFFFFFF || !animation_ddf)
            {
                // A missing frame in a secondary atlas must not reuse the previous sprite's UVs.
                uvs.EnsureSize(4 * 2);
                memset(uvs.Begin(), 0, sizeof(float) * uvs.Size());
                scratch_uv_ptrs[i] = uvs.Begin();
                scratch_pi_ptrs[i] = &data->m_PageIndices[i];
                tex_transform_ptrs[i] = data->m_TextureTransformsPacked[i];
                continue;
            }

            const TextureSetResource* texture_set_resource = GetTextureSetByIndex(input, i);
            const dmGameSystemDDF::TextureSet* texture_set_ddf = texture_set_resource->m_TextureSet;
            const float* tex_coords     = (const float*) texture_set_ddf->m_TexCoords.m_Data;
            const float* tc             = &tex_coords[frame_index * 4 * 2];
            uint32_t flip_flag          = 0;

            // ddf values are guaranteed to be 0 or 1 when saved by the editor
            // input values are guaranteed to be 0 or 1
            if (animation_ddf->m_FlipHorizontal ^ flip_horizontal)
            {
                flip_flag = 1;
            }

            if (animation_ddf->m_FlipVertical ^ flip_vertical)
            {
                flip_flag |= 2;
            }

            if (i == 0 && flip_flag == 0)
            {
                // The driving atlas always resolves a frame. Its UVs already have quad order
                // and can be read directly until this sprite's vertices have been written.
                scratch_uv_ptrs[i] = (float*) tc;
            }
            else
            {
                uvs.EnsureSize(4 * 2);
                const int* tex_lookup = &tex_coord_order[flip_flag * 6];
                uvs[0] = tc[tex_lookup[0] * 2 + 0];
                uvs[1] = tc[tex_lookup[0] * 2 + 1];
                uvs[2] = tc[tex_lookup[1] * 2 + 0];
                uvs[3] = tc[tex_lookup[1] * 2 + 1];
                uvs[4] = tc[tex_lookup[2] * 2 + 0];
                uvs[5] = tc[tex_lookup[2] * 2 + 1];
                uvs[6] = tc[tex_lookup[4] * 2 + 0];
                uvs[7] = tc[tex_lookup[4] * 2 + 1];
                scratch_uv_ptrs[i] = uvs.Begin();
            }

            scratch_pi_ptrs[i] = &data->m_PageIndices[i];
            tex_transform_ptrs[i] = (float*) &data->m_TextureTransformsPacked[i][0];
        }

        if (texture_num == 0)
        {
            dmArray<float>& uvs = scratch_uvs[0];
            uvs.EnsureSize(4 * 2);

            // top left
            uvs[0] = 0.0f;
            uvs[1] = 0.0f;

            // bottom left
            uvs[2] = 0.0f;
            uvs[3] = 1.0f;

            // bottom right
            uvs[4] = 1.0f;
            uvs[5] = 1.0f;

            // top right
            uvs[6] = 1.0f;
            uvs[7] = 0.0f;

            scratch_uv_ptrs[0] = uvs.Begin();
            scratch_pi_ptrs[0] = &data->m_PageIndices[0];
        }
    }

    // Since each texture set may have different trimming, the geometry for each image may not map 1:1.
    // We therefore use the geometry of the first texture set as vertices.
    // Then, for each texture set, we map local vertex ([-0.5,0.5]) into a final UV for each image
    // It of course has some caveats:
    //   * The geometry may not map 1:1, and for polygon packed atlases, it may result in texture bleeding
    static void ResolvePositionAndUVDataFromGeometry(const SpriteRenderData* input,
                                                     AnimationData* anim_data,
                                                     dmArray<Vector4>& scratch_pos,
                                                     dmArray<float>* scratch_uvs,
                                                     float* scratch_uv_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT],
                                                     float* scratch_pi_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT],
                                                     float* scratch_tt_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT],
                                                     float scale_x, float scale_y, int reverse)
    {
        uint32_t num_vertices = anim_data->m_Geometries[0]->m_Vertices.m_Count / 2;
        float* orig_vertices = anim_data->m_Geometries[0]->m_Vertices.m_Data;
        int step = reverse ? -2 : 2;

        scratch_pos.EnsureSize(num_vertices);

        uint8_t textures_num = input->m_Resource->m_NumTextures;
        for (uint8_t i = 0; i < textures_num; ++i)
        {
            dmArray<float>& uvs = scratch_uvs[i];
            uvs.EnsureSize(num_vertices * 2);

            scratch_uv_ptrs[i] = uvs.Begin();
            scratch_pi_ptrs[i] = &anim_data->m_PageIndices[i];
            scratch_tt_ptrs[i] = (float*) &anim_data->m_TextureTransformsPacked[i][0];

            TextureSetResource* texture_set_resource = GetTextureSetByIndex(input, i);
            dmGameSystemDDF::TextureSet* texture_set = texture_set_resource->m_TextureSet;
            uint32_t width = texture_set->m_Width;
            uint32_t height = texture_set->m_Height;

            const dmGameSystemDDF::SpriteGeometry* geometry = anim_data->m_Geometries[i];
            if (!geometry)
            {
                memset(uvs.Begin(), 0, sizeof(float) * uvs.Size());
                continue;
            }

            bool rotated = geometry->m_Rotated; // if true, rotate 90 deg (CCW)
            // width/height are not rotated
            float image_width = geometry->m_Width;
            float image_height = geometry->m_Height;
            if (rotated)
            {
                float t = image_width;
                image_width = image_height;
                image_height = t;
            }

            // center X/Y may be rotated, if the image is stored rotated
            float center_x = geometry->m_CenterX;
            float center_y = geometry->m_CenterY;

            const float* vertices = reverse ? orig_vertices + num_vertices * 2 - 2 : orig_vertices;

            for (uint32_t j = 0; j < num_vertices; ++j, vertices += step)
            {
                // local coordinates in range [-0.5, 0.5]
                // No need to rotate these, instead we transform these vertices into correct uv space for each image
                float px = vertices[0];
                float py = vertices[1];

                // local coordinates in range ([-image_width, image_width], [-image_height, image_height])
                float ix = px;
                float iy = py;

                // A rotated image is stored with a 90 deg CW rotation
                // so we need to convert the vertices into the uv space of that image
                if (rotated) // rotate 90 degrees CW
                {
                    float t = iy;
                    iy = -ix;
                    ix = t;
                }

                float u = (center_x + ix * image_width) / width;
                float v = (center_y + -iy * image_height) / height;

                uvs[j * 2 + 0] = u;
                uvs[j * 2 + 1] = 1.0f - v;

                // We grab the geometry as positions from the first texture
                if (i == 0)
                {
                    float vx = px - anim_data->m_Geometries[0]->m_PivotX;
                    float vy = py - anim_data->m_Geometries[0]->m_PivotY;
                    scratch_pos[j] = Vector4(vx * scale_x, vy * scale_y, 0.0f, 1.0f);
                }
            }
        }
    }

    static bool HasDefaultQuadVertexFormat(const dmGraphics::VertexAttributeInfos& infos)
    {
        if (infos.m_NumInfos != 2 || infos.m_VertexStride != 6 * sizeof(float))
        {
            return false;
        }

        const dmGraphics::VertexAttributeInfo& position = infos.m_Infos[0];
        const dmGraphics::VertexAttributeInfo& uv = infos.m_Infos[1];
        return position.m_SemanticType == dmGraphics::VertexAttribute::SEMANTIC_TYPE_POSITION &&
               position.m_CoordinateSpace == dmGraphics::COORDINATE_SPACE_WORLD &&
               position.m_VectorType == dmGraphics::VertexAttribute::VECTOR_TYPE_VEC4 &&
               position.m_DataType == dmGraphics::VertexAttribute::TYPE_FLOAT &&
               position.m_StepFunction == dmGraphics::VERTEX_STEP_FUNCTION_VERTEX &&
               position.m_ElementCount == 4 && !position.m_Normalize &&
               uv.m_SemanticType == dmGraphics::VertexAttribute::SEMANTIC_TYPE_TEXCOORD &&
               uv.m_VectorType == dmGraphics::VertexAttribute::VECTOR_TYPE_VEC2 &&
               uv.m_DataType == dmGraphics::VertexAttribute::TYPE_FLOAT &&
               uv.m_StepFunction == dmGraphics::VERTEX_STEP_FUNCTION_VERTEX &&
               uv.m_ElementCount == 2 && !uv.m_Normalize;
    }

    static inline uint8_t* WriteDefaultQuadVertex(uint8_t* vertices, const Matrix4& world_matrix, float x, float y, const float* uv)
    {
        const Vector4 position = world_matrix * Vector4(x, y, 0.0f, 1.0f);
        memcpy(vertices, &position, 4 * sizeof(float));
        memcpy(vertices + 4 * sizeof(float), uv, 2 * sizeof(float));
        return vertices + 6 * sizeof(float);
    }

    static void CreateVertexData(SpriteRenderState* state, dmGraphics::VertexAttributeInfos* material_attribute_info, uint32_t vertex_offset,
                                 dmRender::RenderListEntry* buf, uint32_t* begin, uint32_t* end)
    {
        DM_PROFILE("CreateVertexData");
        SpriteDrawBuffers* renderer = state->m_Buffers;
        uint32_t vertex_stride = material_attribute_info->m_VertexStride;
        uint8_t* vertices = renderer->m_VertexBufferData + vertex_offset * vertex_stride;
        uint8_t* indices = renderer->m_IndexBufferWritePtr;
        uint32_t index_type_size = renderer->m_Is16BitIndex ? sizeof(uint16_t) : sizeof(uint32_t);

        // The render object supplies the byte offset when indices start at this batch.
        if (renderer->m_UseLocalIndices)
        {
            vertex_offset = 0;
        }

        // The list of pointers to the scratch uvs and page indices
        float* scratch_uv_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT] = {};
        float* scratch_pi_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT] = {};
        float* scratch_tt_ptrs[dmRender::RenderObject::MAX_TEXTURE_COUNT] = {};

        renderer->m_AttributeScratch.EnsureSize(material_attribute_info->m_NumInfos);
        dmGraphics::VertexAttributeInfos scratch;
        scratch.m_Infos = renderer->m_AttributeScratch.Begin();
        dmGraphics::VertexAttributeInfos* scratch_attribute_infos = &scratch;
        dmGraphics::WriteAttributeParams write_params = {};
        CopyAttributeInfos(scratch_attribute_infos, material_attribute_info, dmGraphics::COORDINATE_SPACE_WORLD);
        // Attribute overrides change values, not semantics or coordinate spaces.
        const dmGraphics::VertexAttributeInfoMetadata attribute_infos_meta = dmGraphics::GetVertexAttributeInfosMetaData(*scratch_attribute_infos);
        const bool has_local_position_attribute = attribute_infos_meta.m_HasAttributeLocalPosition;
        const bool has_world_position_attribute = attribute_infos_meta.m_HasAttributeWorldPosition;
        const bool has_default_quad_vertex_format = HasDefaultQuadVertexFormat(*scratch_attribute_infos);
        bool has_default_attribute_infos = true;

        const SpriteRenderData* previous_quad = 0;
        const SpriteRenderTransform* previous_transform = 0;
        float pivot_x = 0.0f;
        float pivot_y = 0.0f;

        for (uint32_t* i = begin; i != end; ++i)
        {
            uint32_t item_index         = (uint32_t)buf[*i].m_UserData;
            const SpriteRenderData* input = GetSprite(state, item_index);
            const SpriteRenderTransform& transform = *state->m_Items[item_index].m_Transform;
            const Matrix4& world_matrix = transform.m_World;

            float sp_width  = transform.m_Width;
            float sp_height = transform.m_Height;
            uint8_t textures_num = input->m_Resource->m_NumTextures;
            AnimationData* animations = GetSpriteAnimation(state, item_index);

            // Fill in the custom sprite attributes (if specified), otherwise fallback to use the material attributes
            const DynamicAttributeInfo* attributes = input->m_Attributes.m_NumInfos ? &input->m_Attributes : 0;
            if (input->m_Resource->m_DDF->m_Attributes.m_Count > 0 || attributes)
            {
                FillAttributeInfos(attributes,
                                   input->m_Resource->m_DDF->m_Attributes.m_Data,
                                   input->m_Resource->m_DDF->m_Attributes.m_Count,
                                   material_attribute_info,
                                   scratch_attribute_infos,
                                   dmGraphics::COORDINATE_SPACE_WORLD);
                has_default_attribute_infos = false;
            }
            else if (!has_default_attribute_infos)
            {
                CopyAttributeInfos(scratch_attribute_infos, material_attribute_info, dmGraphics::COORDINATE_SPACE_WORLD);
                has_default_attribute_infos = true;
            }

            // if textures_num == 0, then we don't have a texture set to get any vertex/uv coordinates from
            if (textures_num != 0 && !animations->m_CanUseQuads)
            {
                previous_quad = 0;
                const dmGameSystemDDF::TextureSetAnimation* animation_ddf = animations->m_Animations[0];

                int flipx = animation_ddf->m_FlipHorizontal ^ transform.m_FlipHorizontal;
                int flipy = animation_ddf->m_FlipVertical ^ transform.m_FlipVertical;
                float scaleX = flipx ? -1 : 1;
                float scaleY = flipy ? -1 : 1;

                // Depending on the sprite is flipped or not, we loop the vertices forward or backward
                // to respect face winding (and backface culling)
                int reverse = flipx ^ flipy;

                ResolvePositionAndUVDataFromGeometry(input, animations, renderer->m_ScratchPositionWorld, renderer->m_ScratchUVs, scratch_uv_ptrs, scratch_pi_ptrs, scratch_tt_ptrs, scaleX, scaleY, reverse);

                if (has_local_position_attribute)
                {
                    renderer->m_ScratchPositionLocal.EnsureSize(renderer->m_ScratchPositionWorld.Size());
                }

                const float* world_matrix_channel[]    = { (float*) &world_matrix };
                const float* world_position_channels[] = { (float*) renderer->m_ScratchPositionWorld.Begin() };
                const float* local_position_channels[] = { (float*) renderer->m_ScratchPositionLocal.Begin() };

                FillWriteVertexAttributeParams(&write_params, scratch_attribute_infos,
                                               world_matrix_channel,
                                               world_position_channels,
                                               local_position_channels,
                                               (const float**) scratch_uv_ptrs,
                                               textures_num,
                                               (const float**) scratch_pi_ptrs,
                                               textures_num,
                                               (const float**) scratch_tt_ptrs,
                                               textures_num);

                uint32_t num_vertices = renderer->m_ScratchPositionWorld.Size();
                for (uint32_t vertex_index = 0; vertex_index < num_vertices; ++vertex_index)
                {
                    if (has_local_position_attribute || has_world_position_attribute)
                    {
                        // Local space has size applied; world = mtx_world * local (mtx_world has no scale)
                        Vector4 local_pos(
                            renderer->m_ScratchPositionWorld[vertex_index].getX() * sp_width,
                            renderer->m_ScratchPositionWorld[vertex_index].getY() * sp_height,
                            0.0f, 1.0f);
                        if (has_local_position_attribute)
                        {
                            renderer->m_ScratchPositionLocal[vertex_index] = local_pos;
                        }

                        if (has_world_position_attribute)
                        {
                            renderer->m_ScratchPositionWorld[vertex_index] = world_matrix * local_pos;
                        }
                    }

                    vertices = dmGraphics::WriteAttributes(vertices, vertex_index, 1, write_params);
                }

                const dmGameSystemDDF::SpriteGeometry* geometry = animations->m_Geometries[0];
                uint32_t index_count = geometry->m_Indices.m_Count;
                uint32_t* geom_indices = geometry->m_Indices.m_Data;
                if (renderer->m_Is16BitIndex)
                {
                    for (uint32_t index = 0; index < index_count; ++index)
                    {
                        ((uint16_t*)indices)[index] = vertex_offset + geom_indices[index];
                    }
                }
                else
                {
                    for (uint32_t index = 0; index < index_count; ++index)
                    {
                        ((uint32_t*)indices)[index] = vertex_offset + geom_indices[index];
                    }
                }

                indices       += index_type_size * geometry->m_Indices.m_Count;
                vertex_offset += num_vertices;
            }
            else
            {
                // Output vertices in either a single quad format or slice-9 format
                // ****************************************************************************
                // Note regarding how we decide how the vertices should be generated:
                //      Currently in the code below, we only support generating slice-9
                //      quads when any components of the slice-9 property are set
                //      and the size mode is set to manual. The reason why we only allow
                //      slice-9 together with SIZE_MODE_MANUAL is more from a performance standpoint
                //      than a functionality standpoint. The slice-9 limits are specified in pixel
                //      coordinates and not in UV coordinates (or any other coordinate space),
                //      so a sprite with the same size as the source texture will yield a
                //      1:1 mapping between any area of the slice-9 quads and the texture.
                //      Meaning, the result of using slice-9 will look exactly the same
                //      as outputting a single quad since the density of the texture coordinates
                //      are the same everywhere across the surface, and we would just be
                //      submitting more vertices than needed.
                if (input->m_UseSlice9)
                {
                    previous_quad = 0;
                    CreateVertexDataSlice9(
                        input,
                        vertices,
                        indices,
                        renderer->m_Is16BitIndex,
                        has_world_position_attribute,
                        has_local_position_attribute,
                        transform,
                        vertex_offset,
                        animations,
                        renderer->m_ScratchUVs,
                        scratch_uv_ptrs,
                        scratch_pi_ptrs,
                        scratch_tt_ptrs,
                        &renderer->m_ScratchPositionWorld,
                        &renderer->m_ScratchPositionLocal,
                        scratch_attribute_infos);

                    indices       += index_type_size * SLICE9_INDEX_COUNT;
                    vertices      += SLICE9_VERTEX_COUNT * vertex_stride;
                    vertex_offset += SLICE9_VERTEX_COUNT;
                }
                else
                {
                    // Adjacent quads share UVs and pivot when the captured draw data
                    // and flips match. Other geometry overwrites the scratch UVs.
                    if (input != previous_quad ||
                        transform.m_FlipHorizontal != previous_transform->m_FlipHorizontal ||
                        transform.m_FlipVertical != previous_transform->m_FlipVertical)
                    {
                        ResolveUVDataFromQuads(input, transform, animations, renderer->m_ScratchUVs, scratch_uv_ptrs, scratch_pi_ptrs, scratch_tt_ptrs);
                        GetFlippedPivot(transform, animations, &pivot_x, &pivot_y);
                        previous_quad = input;
                        previous_transform = &transform;
                    }

                    float x0 = -0.5f - pivot_x;
                    float x1 =  0.5f - pivot_x;
                    float y0 = -0.5f - pivot_y;
                    float y1 =  0.5f - pivot_y;

                    if (has_default_quad_vertex_format && has_default_attribute_infos)
                    {
                        vertices = WriteDefaultQuadVertex(vertices, world_matrix, x0 * sp_width, y0 * sp_height, scratch_uv_ptrs[0]);
                        vertices = WriteDefaultQuadVertex(vertices, world_matrix, x0 * sp_width, y1 * sp_height, scratch_uv_ptrs[0] + 2);
                        vertices = WriteDefaultQuadVertex(vertices, world_matrix, x1 * sp_width, y1 * sp_height, scratch_uv_ptrs[0] + 4);
                        vertices = WriteDefaultQuadVertex(vertices, world_matrix, x1 * sp_width, y0 * sp_height, scratch_uv_ptrs[0] + 6);
                    }
                    else
                    {
                        Vector4 positions_local[4];
                        Vector4 positions_world[4];

                        if (has_local_position_attribute || has_world_position_attribute)
                        {
                            positions_local[0] = Vector4(x0 * sp_width, y0 * sp_height, 0.0f, 1.0f);
                            positions_local[1] = Vector4(x0 * sp_width, y1 * sp_height, 0.0f, 1.0f);
                            positions_local[2] = Vector4(x1 * sp_width, y1 * sp_height, 0.0f, 1.0f);
                            positions_local[3] = Vector4(x1 * sp_width, y0 * sp_height, 0.0f, 1.0f);

                            if (has_world_position_attribute)
                            {
                                positions_world[0] = world_matrix * positions_local[0];
                                positions_world[1] = world_matrix * positions_local[1];
                                positions_world[2] = world_matrix * positions_local[2];
                                positions_world[3] = world_matrix * positions_local[3];
                            }
                        }

                        const float* world_matrix_channel[]    = { (float*) &world_matrix };
                        const float* local_position_channels[] = { (float*) &positions_local };
                        const float* world_position_channels[] = { (float*) &positions_world };
                        const uint8_t uv_channels_count = textures_num != 0 ? textures_num : 1;

                        FillWriteVertexAttributeParams(&write_params,
                                                       scratch_attribute_infos,
                                                       world_matrix_channel,
                                                       world_position_channels,
                                                       local_position_channels,
                                                       (const float**) scratch_uv_ptrs,
                                                       uv_channels_count,
                                                       (const float**) scratch_pi_ptrs,
                                                       uv_channels_count,
                                                       (const float**) scratch_tt_ptrs,
                                                       uv_channels_count);
                        vertices = dmGraphics::WriteAttributes(vertices, 0, 4, write_params);
                    }

                #if 0
                    for (int f = 0; f < 4; ++f)
                    {
                        printf("  %u: %.2f, %.2f\t%.2f, %.2f\n", f, vertices[f].x, vertices[f].y, vertices[f].u, vertices[f].v);
                    }

                #endif

                    // CCW winding order (OpenGL front-face default)
                    // Vertices: [0]=BL, [1]=TL, [2]=TR, [3]=BR
                    if (renderer->m_Is16BitIndex)
                    {
                        uint16_t* indices_16 = (uint16_t*) indices;
                        indices_16[0] = vertex_offset + 0;
                        indices_16[1] = vertex_offset + 3;
                        indices_16[2] = vertex_offset + 2;
                        indices_16[3] = vertex_offset + 0;
                        indices_16[4] = vertex_offset + 2;
                        indices_16[5] = vertex_offset + 1;
                    }
                    else
                    {
                        uint32_t* indices_32 = (uint32_t*) indices;
                        indices_32[0] = vertex_offset + 0;
                        indices_32[1] = vertex_offset + 3;
                        indices_32[2] = vertex_offset + 2;
                        indices_32[3] = vertex_offset + 0;
                        indices_32[4] = vertex_offset + 2;
                        indices_32[5] = vertex_offset + 1;
                    }

                    indices       += QUAD_INDEX_COUNT * index_type_size;
                    vertex_offset += QUAD_VERTEX_COUNT;
                }
            }
        }

        renderer->m_VertexBufferWritePtr = vertices;
        renderer->m_IndexBufferWritePtr = indices;
    }

    static uint32_t PrepareVertexBuffer(SpriteRenderState* state, uint32_t vertex_stride, dmRender::RenderListEntry* buf, uint32_t* begin, uint32_t* end)
    {
        SpriteDrawBuffers* renderer = state->m_Buffers;
        uint32_t write_offset = renderer->m_VertexBufferWritePtr - renderer->m_VertexBufferData;

        // Only the first vertex needs padding when the previous batch used a different stride.
        uint32_t vertex_offset = write_offset / vertex_stride;
        if (write_offset % vertex_stride)
        {
            ++vertex_offset;
        }

        // The world count includes all batches and culled sprites. If they all
        // fit at this stride, we can skip counting the vertices in this batch.
        if ((uint64_t)vertex_offset + renderer->m_VertexCount <= renderer->m_VertexMemorySize / vertex_stride)
        {
            return vertex_offset;
        }

        // Padding or a material override can exceed the original buffer size.
        // Grow only by what this batch actually needs.
        uint32_t vertex_count = 0;
        for (uint32_t* i = begin; i != end; ++i)
        {
            uint32_t item_index = (uint32_t)buf[*i].m_UserData;
            vertex_count += state->m_Items[item_index].m_VertexCount;
        }

        uint32_t required_size = (vertex_offset + vertex_count) * vertex_stride;
        if (required_size > renderer->m_VertexMemorySize)
        {
            renderer->m_VertexBufferData = (uint8_t*)realloc(renderer->m_VertexBufferData, required_size);
            renderer->m_VertexMemorySize = required_size;
        }

        return vertex_offset;
    }

    static void RenderBatch(SpriteRenderState* state, dmRender::HRenderContext render_context, dmRender::RenderListEntry* buf, uint32_t* begin, uint32_t* end)
    {
        SpriteDrawBuffers* renderer = state->m_Buffers;
        DM_PROFILE("SpriteRenderBatch");

        uint32_t item_index = (uint32_t)buf[*begin].m_UserData;
        const SpriteRenderData* first = GetSprite(state, item_index);
        const SpriteResource* resource = first->m_Resource;

        // Although we generally like to preallocate it, we cannot since we
        // 1) don't want to preallocate max_sprite number of render objects and
        // 2) We cannot keep the render object in a (small) fixed array and then reallocate it, since we pass the pointer to the render engine
        if (renderer->m_RenderObjectsInUse == renderer->m_RenderObjects.Capacity())
        {
            DM_MEMORY_SCOPE("Render/SpriteObjects");
            renderer->m_RenderObjects.OffsetCapacity(1);
            dmRender::RenderObject* ro = new dmRender::RenderObject;
            renderer->m_RenderObjects.Push(ro);
        }

        dmRender::RenderObject& ro = *renderer->m_RenderObjects[renderer->m_RenderObjectsInUse++];
        dmRender::HMaterial material           = GetRenderMaterial(render_context, first);
        dmGraphics::HVertexDeclaration vx_decl = dmRender::GetVertexDeclaration(material);

        dmGraphics::VertexAttributeInfos material_attribute_info;
        // Same default coordinate space as the editor
        FillMaterialAttributeInfos(material, vx_decl, &material_attribute_info);

        uint32_t vertex_offset = PrepareVertexBuffer(state, material_attribute_info.m_VertexStride, buf, begin, end);
        uint8_t* ib_begin = renderer->m_IndexBufferWritePtr;
        CreateVertexData(state, &material_attribute_info, vertex_offset, buf, begin, end);

        if (dmRender::GetBufferIndex(render_context, renderer->m_VertexBuffer) < renderer->m_DispatchCount)
        {
            dmRender::AddRenderBuffer(render_context, renderer->m_VertexBuffer);
        }

        if (dmRender::GetBufferIndex(render_context, renderer->m_IndexBuffer) < renderer->m_DispatchCount)
        {
            dmRender::AddRenderBuffer(render_context, renderer->m_IndexBuffer);
        }

        ro.Init();
        ro.m_VertexDeclaration = vx_decl;
        if (renderer->m_UseLocalIndices)
        {
            ro.m_VertexBufferOffsets[0] = vertex_offset * material_attribute_info.m_VertexStride;
        }

        ro.m_VertexBuffer = (dmGraphics::HVertexBuffer) dmRender::GetBuffer(render_context, renderer->m_VertexBuffer);
        ro.m_IndexBuffer = (dmGraphics::HIndexBuffer) dmRender::GetBuffer(render_context, renderer->m_IndexBuffer);
        ro.m_Material = GetSpriteMaterial(first);
        for (uint32_t i = 0; i < resource->m_NumTextures; ++i)
        {
            ro.m_Textures[i] = GetTextureSetByIndex(first, i)->m_Texture->m_Texture;
        }

        ro.m_PrimitiveType = dmGraphics::PRIMITIVE_TRIANGLES;
        ro.m_IndexType = renderer->m_Is16BitIndex ? dmGraphics::TYPE_UNSIGNED_SHORT : dmGraphics::TYPE_UNSIGNED_INT;

        // offset in bytes into element buffer
        uint32_t index_offset = ib_begin - renderer->m_IndexBufferData;

        // num elements = Number of bytes / sizeof(index_type)
        uint32_t index_type_size = renderer->m_Is16BitIndex ? sizeof(uint16_t) : sizeof(uint32_t);
        uint32_t num_elements = ((uint8_t*)renderer->m_IndexBufferWritePtr - (uint8_t*)ib_begin) / index_type_size;

        // These should be named "element" or "index" (as opposed to vertex)
        ro.m_VertexStart = index_offset;
        ro.m_VertexCount = num_elements;

        ro.m_ConstantBuffer = first->m_Constants;

        dmGameSystemDDF::SpriteDesc::BlendMode blend_mode = resource->m_DDF->m_BlendMode;
        switch (blend_mode)
        {
            case dmGameSystemDDF::SpriteDesc::BLEND_MODE_ALPHA:
            {
                ro.m_SourceBlendFactor = dmGraphics::BLEND_FACTOR_ONE;
                ro.m_DestinationBlendFactor = dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                break;
            }

            case dmGameSystemDDF::SpriteDesc::BLEND_MODE_ADD:
            case dmGameSystemDDF::SpriteDesc::BLEND_MODE_ADD_ALPHA:
            {
                ro.m_SourceBlendFactor = dmGraphics::BLEND_FACTOR_ONE;
                ro.m_DestinationBlendFactor = dmGraphics::BLEND_FACTOR_ONE;
                break;
            }

            case dmGameSystemDDF::SpriteDesc::BLEND_MODE_MULT:
            {
                ro.m_SourceBlendFactor = dmGraphics::BLEND_FACTOR_DST_COLOR;
                ro.m_DestinationBlendFactor = dmGraphics::BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
                break;
            }

            case dmGameSystemDDF::SpriteDesc::BLEND_MODE_SCREEN:
            {
                ro.m_SourceBlendFactor = dmGraphics::BLEND_FACTOR_ONE_MINUS_DST_COLOR;
                ro.m_DestinationBlendFactor = dmGraphics::BLEND_FACTOR_ONE;
                break;
            }

            default:
            {
                dmLogError("Unknown blend mode: %d\n", blend_mode);
                assert(0);
                break;
            }
        }

        ro.m_SetBlendFactors = 1;

        dmRender::AddToRender(render_context, &ro);
    }

    static void ResetSpriteBuffers(SpriteDrawBuffers* renderer, dmRender::HRenderContext context)
    {
        dmRender::TrimBuffer(context, renderer->m_VertexBuffer);
        dmRender::RewindBuffer(context, renderer->m_VertexBuffer);
        dmRender::TrimBuffer(context, renderer->m_IndexBuffer);
        dmRender::RewindBuffer(context, renderer->m_IndexBuffer);
        renderer->m_DispatchCount = 0;
    }

    static void SetSpriteBounds(dmRender::HRenderContext context, dmRender::HRenderItem item, const Matrix4& world,
                                const Vector4& size_and_pivot)
    {
        // The world matrix already includes the input scale.
        float width = size_and_pivot.getX();
        float height = size_and_pivot.getY();
        Vector3 half_diagonal = (world.getCol(0).getXYZ() * width + world.getCol(1).getXYZ() * height) * 0.5f;
        Point3 pivot_scaled(-size_and_pivot.getZ() * width, -size_and_pivot.getW() * height, 0.f);
        Vector3 world_pos = (world * pivot_scaled).getXYZ();
        dmRender::SetBoundingSphere(context, item, Point3(world_pos), dmVMath::Length(half_diagonal));
    }

    static void RenderListDispatch(const dmRender::RenderListDispatchParams& params)
    {
        SpriteRenderState* state = (SpriteRenderState*)params.m_UserData;
        SpriteDrawBuffers* renderer = state->m_Buffers;

        switch (params.m_Operation)
        {
            case dmRender::RENDER_LIST_OPERATION_BEGIN:
            {
                renderer->m_VertexBufferWritePtr = renderer->m_VertexBufferData;
                renderer->m_IndexBufferWritePtr = renderer->m_IndexBufferData;
                renderer->m_RenderObjectsInUse = 0;
                break;
            }
            case dmRender::RENDER_LIST_OPERATION_END:
            {
                uint32_t vertex_data_size = renderer->m_VertexBufferWritePtr - renderer->m_VertexBufferData;
                uint32_t index_data_size  = renderer->m_IndexBufferWritePtr - renderer->m_IndexBufferData;

                dmRender::SetBufferData(params.m_Context, renderer->m_VertexBuffer, vertex_data_size, renderer->m_VertexBufferData, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);
                dmRender::SetBufferData(params.m_Context, renderer->m_IndexBuffer, index_data_size, renderer->m_IndexBufferData, dmGraphics::BUFFER_USAGE_DYNAMIC_DRAW);

                DM_PROPERTY_ADD_U32(rmtp_SpriteVertexCount, renderer->m_VertexCount);
                DM_PROPERTY_ADD_U32(rmtp_SpriteVertexSize, vertex_data_size);
                DM_PROPERTY_ADD_U32(rmtp_SpriteIndexSize, index_data_size);

                renderer->m_DispatchCount++;
                break;
            }
            default:
            {
                assert(params.m_Operation == dmRender::RENDER_LIST_OPERATION_BATCH);

                // On devices with only 16-bit indices, each draw can address
                // 65,536 vertices. Split larger batches between whole sprites.
                uint32_t* begin = params.m_Begin;
                const uint32_t max_vertices = UINT16_MAX + 1u;
                if (renderer->m_UseLocalIndices && renderer->m_VertexCount > max_vertices)
                {
                    uint32_t vertices = 0;
                    for (uint32_t* i = begin; i != params.m_End; ++i)
                    {
                        uint32_t item_index = (uint32_t)params.m_Buf[*i].m_UserData;
                        uint32_t count = state->m_Items[item_index].m_VertexCount;
                        if (vertices + count > max_vertices)
                        {
                            RenderBatch(state, params.m_Context, params.m_Buf, begin, i);
                            begin = i;
                            vertices = 0;
                        }

                        vertices += count;
                    }
                }

                RenderBatch(state, params.m_Context, params.m_Buf, begin, params.m_End);
            }
        }
    }


    static dmRender::RenderFrameResult InitializeSpriteRenderer(void*, const void*, uint32_t, void** state)
    {
        *state = new SpriteRenderState();
        return dmRender::RENDER_FRAME_OK;
    }

    static bool SameAnimationFrame(const SpriteRenderData* a, const SpriteRenderData* b)
    {
        if (a->m_CurrentAnimation != b->m_CurrentAnimation || a->m_CurrentAnimationFrame != b->m_CurrentAnimationFrame ||
            a->m_Resource->m_NumTextures != b->m_Resource->m_NumTextures)
        {
            return false;
        }

        for (uint32_t i = 0; i < a->m_Resource->m_NumTextures; ++i)
        {
            if (GetTextureSetByIndex(a, i) != GetTextureSetByIndex(b, i))
            {
                return false;
            }
        }

        return true;
    }

    // Resolve shared atlas data once per frame. Indices survive array growth
    // and no cached pointers into a reloaded atlas are used on the next frame.
    static uint32_t ResolveSpriteAnimation(SpriteRenderState* state, uint32_t index)
    {
        const SpriteRenderData* input = GetSprite(state, index);
        uint32_t* match = state->m_AnimationIndices.Get(input->m_AnimationDataHash);
        if (match && SameAnimationFrame(input, GetSprite(state, *match)))
        {
            return state->m_Items[*match].m_AnimationIndex;
        }

        if (state->m_Animations.Full())
        {
            uint32_t capacity = dmMath::Max(4u, state->m_Animations.Size() * 2);
            state->m_Animations.SetCapacity(capacity);
            state->m_AnimationIndices.SetCapacity(capacity);
        }

        uint32_t animation_index = state->m_Animations.Size();
        state->m_Animations.SetSize(animation_index + 1);
        AnimationData* animation = &state->m_Animations[animation_index];
        memset(animation, 0, sizeof(*animation));
        ResolveAnimationData(input, animation);
        state->m_AnimationIndices.Put(input->m_AnimationDataHash, index);
        return animation_index;
    }

    // Resolve shared inputs once, then apply each sprite's own transform.
    static void PrepareSpriteItems(dmRender::HRenderContext context, SpriteRenderState* state,
                                   const SpriteRenderData* input, const SpriteRenderTransform* transforms, uint32_t order_base)
    {
        uint32_t first = state->m_ActiveCount;
        uint32_t end = first + input->m_Count;
        state->m_ActiveCount = end;

        // The animation lookup uses the first item to verify hash matches,
        // including animations that produce no drawable geometry.
        state->m_Items[first].m_Input = input;
        uint32_t animation_index = ResolveSpriteAnimation(state, first);
        state->m_Items[first].m_AnimationIndex = animation_index;
        const AnimationData* animation = &state->m_Animations[animation_index];
        uint16_t vertices, indices;
        GetSpriteCounts(animation, input->m_UseSlice9, &vertices, &indices);
        if (!vertices || !indices)
        {
            for (uint32_t i = first; i < end; ++i)
            {
                dmRender::Enable(context, state->m_Items[i].m_Item, false);
            }

            return;
        }

        // Atlas flips mirror the pivot only when the sprite uses polygon geometry.
        float pivot_x, pivot_y;
        GetPivot(animation, &pivot_x, &pivot_y);
        if (!animation->m_CanUseQuads)
        {
            if (animation->m_Animations[0]->m_FlipHorizontal)
            {
                pivot_x = -pivot_x;
            }

            if (animation->m_Animations[0]->m_FlipVertical)
            {
                pivot_y = -pivot_y;
            }
        }

        dmRender::HMaterial material = GetSpriteMaterial(input);
        uint32_t tag_list_key = dmRender::GetMaterialTagListKey(material);
        for (uint32_t i = first; i < end; ++i)
        {
            SpriteRenderItem& item = state->m_Items[i];
            const SpriteRenderTransform& transform = transforms[i - first];
            item.m_Input = input;
            item.m_Transform = &transform;
            item.m_AnimationIndex = animation_index;
            item.m_VertexCount = vertices;

            // Slots can change owners after deletion or disabling. Compare the
            // actual bounds inputs, including pivots from the current atlas.
            Vector4 size_and_pivot(transform.m_Width, transform.m_Height,
                                   transform.m_FlipHorizontal ? -pivot_x : pivot_x,
                                   transform.m_FlipVertical ? -pivot_y : pivot_y);

            // Store the sprite's logical order in the high bits. The low
            // bits still index the dense item array used to generate vertices.
            uint32_t order = order_base + transform.m_RenderOrder;
            state->m_NextOrder = dmMath::Max(state->m_NextOrder, order + 1);
            uint64_t user_data = ((uint64_t)order << 32) | i;
            bool moved = dmRender::UpdateRenderItem(context, item.m_Item, transform.m_World, tag_list_key, input->m_MixedHash, user_data);
            if (moved || memcmp(&item.m_SizeAndPivot, &size_and_pivot, sizeof(Vector4)) != 0)
            {
                SetSpriteBounds(context, item.m_Item, transform.m_World, size_and_pivot);
                item.m_SizeAndPivot = size_and_pivot;
            }
        }

        uint32_t stride = dmGraphics::GetVertexDeclarationStride(dmRender::GetVertexDeclaration(material));
        if (stride < state->m_MinVertexStride)
        {
            state->m_MinVertexStride = stride;
            state->m_MinStrideCount = 0;
        }

        if (stride == state->m_MinVertexStride)
        {
            state->m_MinStrideCount += input->m_Count;
        }

        state->m_MaxVertexStride = dmMath::Max(state->m_MaxVertexStride, stride);
        state->m_VertexBytes += input->m_Count * vertices * stride;
        state->m_IndexCount += input->m_Count * indices;
        state->m_Buffers->m_VertexCount += input->m_Count * vertices;
    }

    static bool CanUse16BitIndices(const SpriteRenderState* state)
    {
        // WebGL 2 reserves index 0xffff for primitive restart.
        const uint32_t vertex_limit = UINT16_MAX;

        // A single stride needs no padding. A pass material override also
        // gives every batch the same stride.
        if (state->m_MinVertexStride >= state->m_MaxVertexStride)
        {
            return state->m_Buffers->m_VertexCount <= vertex_limit;
        }

        // Only a stride change can add padding. Each change touches at least
        // one wider sprite, which can have at most two neighbours in any sort order.
        uint32_t wider_sprites = state->m_ActiveCount - state->m_MinStrideCount;
        uint32_t max_changes = dmMath::Min(state->m_ActiveCount - 1, 2 * wider_sprites);
        uint64_t max_padding = (uint64_t)max_changes * (state->m_MaxVertexStride - 1);

        // PrepareVertexBuffer indexes from byte zero in units of the batch stride.
        return state->m_VertexBytes + max_padding <= (uint64_t)vertex_limit * state->m_MinVertexStride;
    }

    static dmRender::RenderFrameResult ConsumeSprites(void* render_context, void* renderer_state, const ComponentRenderFrame& frame)
    {
        dmRender::HRenderContext context = (dmRender::HRenderContext)render_context;
        SpriteRenderState* state = (SpriteRenderState*)renderer_state;
        const dmRender::RenderFrameTable* table = frame.m_TableCount ? &frame.m_Frame->m_Tables[frame.m_FirstTable] : 0;
        uint32_t count = table ? table->m_Count : 0;
        uint32_t end = state->m_ActiveCount + count;

        // Empty collections don't need a dispatch or any GPU buffers.
        if (count && !state->m_Buffers)
        {
            dmRender::HRenderItemDispatch dispatch = dmRender::RegisterRenderListDispatch(context, RenderListDispatch, 0, state);
            if (!dispatch)
            {
                return dmRender::RENDER_FRAME_CAPACITY_EXCEEDED;
            }

            state->m_Buffers = new SpriteDrawBuffers();
            state->m_Buffers->m_RenderDispatch = dispatch;
            state->m_Buffers->m_VertexBuffer = dmRender::NewBufferedRenderBuffer(context, dmRender::RENDER_BUFFER_TYPE_VERTEX_BUFFER);
            state->m_Buffers->m_IndexBuffer = dmRender::NewBufferedRenderBuffer(context, dmRender::RENDER_BUFFER_TYPE_INDEX_BUFFER);

            dmGraphics::HContext graphics = dmRender::GetGraphicsContext(context);
            state->m_Buffers->m_Supports32BitIndices = dmGraphics::IsIndexBufferFormatSupported(graphics, dmGraphics::INDEXBUFFER_FORMAT_32);
        }

        // A shorter capture must not draw leftover items from the previous frame.
        for (uint32_t i = end; i < state->m_PreviousCount; ++i)
        {
            dmRender::Enable(context, state->m_Items[i].m_Item, false);
        }

        state->m_PreviousCount = end;
        if (!count)
        {
            return dmRender::RENDER_FRAME_OK;
        }

        SpriteDrawBuffers* renderer = state->m_Buffers;
        if (!state->m_ActiveCount)
        {
            ResetSpriteBuffers(renderer, context);
            renderer->m_VertexCount = 0;
            state->m_VertexBytes = 0;
            state->m_MinVertexStride = UINT32_MAX;
            state->m_MaxVertexStride = 0;
            state->m_IndexCount = 0;
        }

        // Reuse handles by slot. A second capture of this world appends items
        // so the first capture remains drawable in every pass.
        if (state->m_Items.Capacity() < end)
        {
            state->m_Items.SetCapacity(dmMath::Max(end, state->m_Items.Capacity() * 2));
        }

        while (state->m_Items.Size() < end)
        {
            uint32_t index = state->m_Items.Size();
            state->m_Items.SetSize(index + 1);
            state->m_Items[index].m_Item = dmRender::NewRenderItem(context, renderer->m_RenderDispatch, index);
        }

        // A second capture of this world follows the first one at equal depth.
        uint32_t order_base = state->m_NextOrder;

        // The first table contains every transform. Draw tables can be
        // interleaved with copied texture, constant and attribute data.
        const SpriteRenderTransform* transforms = (const SpriteRenderTransform*)table->m_Data;
        for (uint32_t i = 1; i < frame.m_TableCount; ++i)
        {
            const dmRender::RenderFrameTable& draws = table[i];
            if (draws.m_Type != SPRITE_TABLE_DRAWS)
            {
                continue;
            }

            const SpriteRenderData* inputs = (const SpriteRenderData*)draws.m_Data;
            for (uint32_t j = 0; j < draws.m_Count; ++j)
            {
                PrepareSpriteItems(context, state, &inputs[j], transforms, order_base);
                transforms += inputs[j].m_Count;
            }
        }

        // Choose the width for this frame independently of the storage retained
        // from previous frames. A smaller upload can reuse a larger allocation.
        bool fits_16_bit = CanUse16BitIndices(state);
        renderer->m_UseLocalIndices = !fits_16_bit && !renderer->m_Supports32BitIndices;
        renderer->m_Is16BitIndex = fits_16_bit || renderer->m_UseLocalIndices;
        size_t index_bytes = state->m_IndexCount * (renderer->m_Is16BitIndex ? sizeof(uint16_t) : sizeof(uint32_t));
        if (index_bytes > renderer->m_IndexMemorySize)
        {
            renderer->m_IndexBufferData = (uint8_t*)realloc(renderer->m_IndexBufferData, index_bytes);
            renderer->m_IndexMemorySize = index_bytes;
        }

        if (state->m_VertexBytes > renderer->m_VertexMemorySize)
        {
            renderer->m_VertexBufferData = (uint8_t*)realloc(renderer->m_VertexBufferData, state->m_VertexBytes);
            renderer->m_VertexMemorySize = state->m_VertexBytes;
        }

        dmRender::SubmitRenderListDispatchWithOrder(context, renderer->m_RenderDispatch, frame.m_ReservedDispatch, true);
        DM_PROPERTY_ADD_U32(rmtp_Sprite, count);
        return dmRender::RENDER_FRAME_OK;
    }

    static void EndSpriteFrame(void*, void* renderer_state, const ComponentRenderFrame&)
    {
        SpriteRenderState* state = (SpriteRenderState*)renderer_state;
        for (uint32_t i = 0; i < state->m_ActiveCount; ++i)
        {
            state->m_Items[i].m_Input = 0;
            state->m_Items[i].m_Transform = 0;
        }

        // A render object can outlive the frame that supplied its constants.
        // Earlier passes may have used more objects than the last one.
        SpriteDrawBuffers* renderer = state->m_Buffers;
        if (renderer && state->m_ActiveCount)
        {
            for (uint32_t i = 0; i < renderer->m_RenderObjects.Size(); ++i)
            {
                renderer->m_RenderObjects[i]->m_ConstantBuffer = 0;
            }

            renderer->m_AttributeScratch.SetSize(0);
        }

        state->m_Animations.SetSize(0);
        state->m_AnimationIndices.Clear();
        state->m_ActiveCount = 0;
        state->m_NextOrder = 0;
    }

    static void DestroySpriteRenderer(void* render_context, void* renderer_state)
    {
        dmRender::HRenderContext context = (dmRender::HRenderContext)render_context;
        SpriteRenderState* state = (SpriteRenderState*)renderer_state;
        for (uint32_t i = 0; i < state->m_Items.Size(); ++i)
        {
            dmRender::DeleteRenderItem(context, state->m_Items[i].m_Item);
        }

        if (state->m_Buffers)
        {
            DeleteSpriteBuffers(context, state->m_Buffers);
        }

        delete state;
    }

    void GetSpriteRenderCallbacks(ComponentRenderCallbacks* callbacks)
    {
        callbacks->m_Initialize = InitializeSpriteRenderer;
        callbacks->m_Consume = ConsumeSprites;
        callbacks->m_EndFrame = EndSpriteFrame;
        callbacks->m_Destroy = DestroySpriteRenderer;
    }

    // For tests
    dmRender::RenderListDispatchFn GetSpriteRenderDispatch()
    {
        return RenderListDispatch;
    }

    void GetSpriteRenderBuffers(void* dispatch_data, dmRender::HBufferedRenderBuffer* vertices, dmRender::HBufferedRenderBuffer* indices)
    {
        SpriteDrawBuffers* renderer = ((SpriteRenderState*)dispatch_data)->m_Buffers;
        *vertices = renderer->m_VertexBuffer;
        *indices = renderer->m_IndexBuffer;
    }

    const dmRender::RenderObject* GetSpriteRenderObject(void* dispatch_data, uint32_t index)
    {
        return ((SpriteRenderState*)dispatch_data)->m_Buffers->m_RenderObjects[index];
    }

    uint32_t GetSpriteVertexBufferCapacity(void* dispatch_data)
    {
        return ((SpriteRenderState*)dispatch_data)->m_Buffers->m_VertexMemorySize;
    }

    uint32_t GetSpriteRenderAnimationIndex(void* dispatch_data, uint32_t item_index)
    {
        return ((SpriteRenderState*)dispatch_data)->m_Items[item_index].m_AnimationIndex;
    }

}
