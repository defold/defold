// Copyright 2020-2027 The Defold Foundation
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

#define _USE_MATH_DEFINES // for C
#include <math.h>

#define JC_TEST_IMPLEMENTATION
#include <jc_test/jc_test.h>
#include <dlib/log.h>
#include <dlib/hash.h>
#include <dlib/hashtable.h>
#include <dmsdk/dlib/vmath.h>
#include <dmsdk/dlib/dstrings.h>

#include <../rig.h>
#include <../rig_private.h>

using namespace dmVMath;

#define RIG_EPSILON_FLOAT 0.0001f
#define RIG_EPSILON_BYTE (1.0f / 255.0f)


template <> char* jc_test_print_value(char* buffer, size_t buffer_len, Vector3 v) {
    return buffer + dmSnPrintf(buffer, buffer_len, "Vector3(%.3f, %.3f, %.3f)", v.getX(), v.getY(), v.getZ());
}

template <> char* jc_test_print_value(char* buffer, size_t buffer_len, Vector4 v) {
    return buffer + dmSnPrintf(buffer, buffer_len, "Vector4(%.3f, %.3f, %.3f, %.3f)", v.getX(), v.getY(), v.getZ(), v.getW());
}

template <> char* jc_test_print_value(char* buffer, size_t buffer_len, Quat v) {
    return buffer + dmSnPrintf(buffer, buffer_len, "Quat(%.3f, %.3f, %.3f, %.3f)", v.getX(), v.getY(), v.getZ(), v.getW());
}

template <> int jc_test_cmp_EQ(Vector3 a, Vector3 b, const char* exprA, const char* exprB) {
    bool equal = fabsf(a.getX() - b.getX()) <= RIG_EPSILON_FLOAT &&
                 fabsf(a.getY() - b.getY()) <= RIG_EPSILON_FLOAT &&
                 fabsf(a.getZ() - b.getZ()) <= RIG_EPSILON_FLOAT;
    if (equal) return 1;
    jc_test_log_failure(a, b, exprA, exprB, "==");
    return 0;
}

template <> int jc_test_cmp_EQ(Vector4 a, Vector4 b, const char* exprA, const char* exprB) {
    bool equal = fabsf(a.getX() - b.getX()) <= RIG_EPSILON_FLOAT &&
                 fabsf(a.getY() - b.getY()) <= RIG_EPSILON_FLOAT &&
                 fabsf(a.getZ() - b.getZ()) <= RIG_EPSILON_FLOAT &&
                 fabsf(a.getW() - b.getW()) <= RIG_EPSILON_FLOAT;
    if (equal) return 1;
    jc_test_log_failure(a, b, exprA, exprB, "==");
    return 0;
}

template <> int jc_test_cmp_EQ(Quat a, Quat b, const char* exprA, const char* exprB) {
    bool equal = fabsf(a.getX() - b.getX()) <= RIG_EPSILON_FLOAT &&
                 fabsf(a.getY() - b.getY()) <= RIG_EPSILON_FLOAT &&
                 fabsf(a.getZ() - b.getZ()) <= RIG_EPSILON_FLOAT &&
                 fabsf(a.getW() - b.getW()) <= RIG_EPSILON_FLOAT;
    if (equal) return 1;
    jc_test_log_failure(a, b, exprA, exprB, "==");
    return 0;
}


// Helper function to clean up / delete RigAnimation data
static void DeleteRigAnimation(dmRigDDF::RigAnimation& anim)
{
    for (uint32_t t = 0; t < anim.m_Tracks.m_Count; ++t) {
        dmRigDDF::AnimationTrack& anim_track = anim.m_Tracks.m_Data[t];

        if (anim_track.m_Positions.m_Count) {
            delete [] anim_track.m_Positions.m_Data;
        }
        if (anim_track.m_Rotations.m_Count) {
            delete [] anim_track.m_Rotations.m_Data;
        }
        if (anim_track.m_Scale.m_Count) {
            delete [] anim_track.m_Scale.m_Data;
        }
    }

    if (anim.m_Tracks.m_Count) {
        delete [] anim.m_Tracks.m_Data;
    }

    for (uint32_t m = 0; m < anim.m_MorphWeightTracks.m_Count; ++m)
    {
        dmRigDDF::MorphWeightTrack& mwt = anim.m_MorphWeightTracks.m_Data[m];
        if (mwt.m_Weights.m_Count)
            delete[] mwt.m_Weights.m_Data;
    }
    if (anim.m_MorphWeightTracks.m_Count)
        delete[] anim.m_MorphWeightTracks.m_Data;
}

// Helper function to clean up / delete MeshSet, Skeleton and AnimationSet data
static void DeleteRigData(dmRigDDF::MeshSet* mesh_set, dmRigDDF::Skeleton* skeleton, dmRigDDF::AnimationSet* animation_set)
{
    if (animation_set != 0x0)
    {
        for (uint32_t anim_idx = 0; anim_idx < animation_set->m_Animations.m_Count; ++anim_idx)
        {
            dmRigDDF::RigAnimation& anim = animation_set->m_Animations.m_Data[anim_idx];
            DeleteRigAnimation(anim);
        }
        delete [] animation_set->m_Animations.m_Data;
        delete animation_set;
    }

    if (skeleton != 0x0)
    {
        delete [] skeleton->m_Bones.m_Data;
        delete [] skeleton->m_Iks.m_Data;
        delete skeleton;
    }

    if (mesh_set != 0x0)
    {
        for (uint32_t model_index = 0; model_index < mesh_set->m_Models.m_Count; ++model_index)
        {
            dmRigDDF::Model& model = mesh_set->m_Models.m_Data[model_index];
            for (uint32_t mesh_index = 0; mesh_index < model.m_Meshes.m_Count; ++mesh_index)
            {
                dmRigDDF::Mesh& mesh = model.m_Meshes.m_Data[mesh_index];
                delete[] mesh.m_Positions.m_Data;
                delete[] mesh.m_Normals.m_Data;
                delete[] mesh.m_Texcoord0.m_Data;
                delete[] mesh.m_Texcoord1.m_Data;
                delete[] mesh.m_Tangents.m_Data;
                delete[] mesh.m_Colors.m_Data;
                delete[] mesh.m_BoneIndices.m_Data;
                delete[] mesh.m_Weights.m_Data;

                delete[] mesh.m_MorphBaseWeights.m_Data;
            }

            delete[] mesh_set->m_Models.m_Data[model_index].m_Meshes.m_Data;
        }

        delete[] mesh_set->m_Models.m_Data;
        delete[] mesh_set->m_BoneList.m_Data;
        delete mesh_set;
    }
}

static void CreateTestMesh(dmRigDDF::MeshSet* mesh_set, int model_index, int mesh_index, Vector4 color)
{
    dmRigDDF::Model& model = mesh_set->m_Models.m_Data[model_index];
    dmRigDDF::Mesh& mesh = model.m_Meshes.m_Data[mesh_index];

    mesh.m_Indices.m_Count = 0;
    mesh.m_Indices.m_Data = 0;

    uint32_t vert_count = 4;
    // set vertice position so they match bone positions
    mesh.m_Positions.m_Data = new float[vert_count*3];
    mesh.m_Positions.m_Count = vert_count*3;
    mesh.m_Positions.m_Data[0]  = 0.0f;
    mesh.m_Positions.m_Data[1]  = 0.0f;
    mesh.m_Positions.m_Data[2]  = 0.0f;
    mesh.m_Positions.m_Data[3]  = 1.0f;
    mesh.m_Positions.m_Data[4]  = 0.0f;
    mesh.m_Positions.m_Data[5]  = 0.0f;
    mesh.m_Positions.m_Data[6]  = 2.0f;
    mesh.m_Positions.m_Data[7]  = 0.0f;
    mesh.m_Positions.m_Data[8]  = 0.0f;

    // Vert positioned at bone 2 origin
    mesh.m_Positions.m_Data[9]  = 1.0f;
    mesh.m_Positions.m_Data[10] = 2.0f;
    mesh.m_Positions.m_Data[11] = 0.0f;

    // data for each vertex
    mesh.m_Texcoord0.m_Count      = vert_count*2;
    mesh.m_Texcoord0.m_Data       = new float[mesh.m_Texcoord0.m_Count];
    mesh.m_Texcoord0[0]           = -1.0;
    mesh.m_Texcoord0[1]           = 2.0;

    mesh.m_Texcoord1.m_Count      = vert_count*2;
    mesh.m_Texcoord1.m_Data       = new float[mesh.m_Texcoord1.m_Count];
    mesh.m_Texcoord1[0]           = -2.0;
    mesh.m_Texcoord1[1]           = 4.0;

    mesh.m_Normals.m_Count        = vert_count*3;
    mesh.m_Normals.m_Data         = new float[mesh.m_Normals.m_Count];
    mesh.m_Normals[0]             = 0.0;
    mesh.m_Normals[1]             = 1.0;
    mesh.m_Normals[2]             = 0.0;
    mesh.m_Normals[3]             = 0.0;
    mesh.m_Normals[4]             = 1.0;
    mesh.m_Normals[5]             = 0.0;
    mesh.m_Normals[6]             = 0.0;
    mesh.m_Normals[7]             = 1.0;
    mesh.m_Normals[8]             = 0.0;
    mesh.m_Normals[9]             = 0.0;
    mesh.m_Normals[10]            = 1.0;
    mesh.m_Normals[11]            = 0.0;

    mesh.m_Tangents.m_Count       = vert_count*4;
    mesh.m_Tangents.m_Data        = new float[mesh.m_Tangents.m_Count];
    mesh.m_Tangents[0]            = 0.0;
    mesh.m_Tangents[1]            = 0.0;
    mesh.m_Tangents[2]            = 1.0;
    mesh.m_Tangents[3]            = 1.0;
    mesh.m_Tangents[4]            = 0.0;
    mesh.m_Tangents[5]            = 0.0;
    mesh.m_Tangents[6]            = 1.0;
    mesh.m_Tangents[7]            = 1.0;
    mesh.m_Tangents[8]            = 0.0;
    mesh.m_Tangents[9]            = 0.0;
    mesh.m_Tangents[10]           = 1.0;
    mesh.m_Tangents[11]           = 1.0;
    mesh.m_Tangents[12]           = 0.0;
    mesh.m_Tangents[13]           = 0.0;
    mesh.m_Tangents[14]           = 1.0;
    mesh.m_Tangents[15]           = 1.0;

    mesh.m_Colors.m_Count         = vert_count*4;
    mesh.m_Colors.m_Data          = new float[mesh.m_Colors.m_Count];
    for (int i = 0; i < vert_count; ++i) {
        mesh.m_Colors.m_Data[i*4+0] = i / (float(vert_count-1));
        mesh.m_Colors.m_Data[i*4+0] = 0.5f;
        mesh.m_Colors.m_Data[i*4+0] = 1.0f;
        mesh.m_Colors.m_Data[i*4+0] = 1.0f;
    }

    mesh.m_Colors[0]           = color.getX();
    mesh.m_Colors[1]           = color.getY();
    mesh.m_Colors[2]           = color.getZ();
    mesh.m_Colors[3]           = color.getW();
    mesh.m_Colors[4]           = color.getX();
    mesh.m_Colors[5]           = color.getY();
    mesh.m_Colors[6]           = color.getZ();
    mesh.m_Colors[7]           = color.getW();
    mesh.m_Colors[8]           = color.getX();
    mesh.m_Colors[9]           = color.getY();
    mesh.m_Colors[10]          = color.getZ();
    mesh.m_Colors[11]          = color.getW();
    mesh.m_Colors[12]          = color.getX();
    mesh.m_Colors[13]          = color.getY();
    mesh.m_Colors[14]          = color.getZ();
    mesh.m_Colors[15]          = color.getW();

    mesh.m_BoneIndices.m_Data     = new uint32_t[vert_count*4];
    mesh.m_BoneIndices.m_Count    = vert_count*4;

    mesh.m_BoneIndices.m_Data[0]  = 0;
    mesh.m_BoneIndices.m_Data[1]  = 0;
    mesh.m_BoneIndices.m_Data[2]  = 0;
    mesh.m_BoneIndices.m_Data[3]  = 0;

    mesh.m_BoneIndices.m_Data[4]  = 1;
    mesh.m_BoneIndices.m_Data[5]  = 0;
    mesh.m_BoneIndices.m_Data[6]  = 0;
    mesh.m_BoneIndices.m_Data[7]  = 0;

    mesh.m_BoneIndices.m_Data[8]  = 2;
    mesh.m_BoneIndices.m_Data[9]  = 0;
    mesh.m_BoneIndices.m_Data[10] = 0;
    mesh.m_BoneIndices.m_Data[11] = 0;

    mesh.m_BoneIndices.m_Data[12] = 3;
    mesh.m_BoneIndices.m_Data[13] = 0;
    mesh.m_BoneIndices.m_Data[14] = 0;
    mesh.m_BoneIndices.m_Data[15] = 0;

    mesh.m_Weights.m_Data         = new float[vert_count*4];
    mesh.m_Weights.m_Count        = vert_count*4;
    mesh.m_Weights.m_Data[0]      = 1.0f;
    mesh.m_Weights.m_Data[1]      = 0.0f;
    mesh.m_Weights.m_Data[2]      = 0.0f;
    mesh.m_Weights.m_Data[3]      = 0.0f;

    mesh.m_Weights.m_Data[4]      = 1.0f;
    mesh.m_Weights.m_Data[5]      = 0.0f;
    mesh.m_Weights.m_Data[6]      = 0.0f;
    mesh.m_Weights.m_Data[7]      = 0.0f;

    mesh.m_Weights.m_Data[8]      = 1.0f;
    mesh.m_Weights.m_Data[9]      = 0.0f;
    mesh.m_Weights.m_Data[10]     = 0.0f;
    mesh.m_Weights.m_Data[11]     = 0.0f;

    mesh.m_Weights.m_Data[12]     = 1.0f;
    mesh.m_Weights.m_Data[13]     = 0.0f;
    mesh.m_Weights.m_Data[14]     = 0.0f;
    mesh.m_Weights.m_Data[15]     = 0.0f;

    mesh.m_MorphTargetCount = 0;
    mesh.m_MorphBaseWeights.m_Count = 0;
    mesh.m_MorphBaseWeights.m_Data = 0x0;
}

static void CalcWorldTransforms(dmRigDDF::Bone* bones, uint32_t bone_count)
{
    for (uint32_t i = 0; i < bone_count; ++i)
    {
        dmRigDDF::Bone& bone = bones[i];
        if (i > 0)
            bone.m_World = dmTransform::Mul(bones[bone.m_Parent].m_World, bone.m_Local);
        else
            bone.m_World = bone.m_Local;
    }
}


// static void PrintTransforms(dmRigDDF::Bone* bones, uint32_t bone_count)
// {
//     for (uint32_t i = 0; i < bone_count; ++i)
//     {
//         dmRigDDF::Bone& bone = bones[i];
//         printf("Bone: %u\n", i);
//         printf("    parent:  %u\n", bone.m_Parent);
//         printf("    local:\n");
//         printf("        t: %f, %f, %f\n", bone.m_Local.GetTranslation().getX(), bone.m_Local.GetTranslation().getY(), bone.m_Local.GetTranslation().getZ());
//         printf("        r: %f, %f, %f, %f\n", bone.m_Local.GetRotation().getX(), bone.m_Local.GetRotation().getY(), bone.m_Local.GetRotation().getZ(), bone.m_Local.GetRotation().getW());
//         printf("    world:\n");
//         printf("        t: %f, %f, %f\n", bone.m_World.GetTranslation().getX(), bone.m_World.GetTranslation().getY(), bone.m_World.GetTranslation().getZ());
//         printf("        r: %f, %f, %f, %f\n", bone.m_World.GetRotation().getX(), bone.m_World.GetRotation().getY(), bone.m_World.GetRotation().getZ(), bone.m_World.GetRotation().getW());
//     }
// }

// static void PrintPose(const dmArray<dmRig::BonePose>& pose)
// {
//     for (uint32_t i = 0; i < pose.Size(); ++i)
//     {
//         const dmRig::BonePose& bp = pose[i];

//         printf("Bone pose: %u\n", i);
//         printf("    local:\n");
//         printf("        t: %f, %f, %f\n", bp.m_Local.GetTranslation().getX(), bp.m_Local.GetTranslation().getY(), bp.m_Local.GetTranslation().getZ());
//         printf("        r: %f, %f, %f, %f\n", bp.m_Local.GetRotation().getX(), bp.m_Local.GetRotation().getY(), bp.m_Local.GetRotation().getZ(), bp.m_Local.GetRotation().getW());
//         printf("    world:\n");
//         printf("        t: %f, %f, %f\n", bp.m_World.GetTranslation().getX(), bp.m_World.GetTranslation().getY(), bp.m_World.GetTranslation().getZ());
//         printf("        r: %f, %f, %f, %f\n", bp.m_World.GetRotation().getX(), bp.m_World.GetRotation().getY(), bp.m_World.GetRotation().getZ(), bp.m_World.GetRotation().getW());
//     }
// }

// static void PrintTracks(const dmRigDDF::AnimationTrack* tracks, uint32_t track_count)
// {
//     for (uint32_t i = 0; i < track_count; ++i)
//     {
//         const dmRigDDF::AnimationTrack* track = &tracks[i];

//         printf("Anim track %u  %p\n", i, track);
//         printf("   bone index: %u\n", track->m_BoneIndex);

//         for (uint32_t j = 0; j < track->m_Positions.m_Count/3; ++j)
//         {
//                 printf("   %u  t:  %f, %f, %f\n", j, track->m_Positions.m_Data[j*3+0],
//                                                      track->m_Positions.m_Data[j*3+1],
//                                                      track->m_Positions.m_Data[j*3+2]);
//         }

//         for (uint32_t j = 0; j < track->m_Rotations.m_Count/4; ++j)
//         {
//                 printf("   %u  r:  %f, %f, %f, %f\n", j, track->m_Rotations.m_Data[j*4+0],
//                                                      track->m_Rotations.m_Data[j*4+1],
//                                                      track->m_Rotations.m_Data[j*4+2],
//                                                      track->m_Rotations.m_Data[j*4+3]);
//         }
//     }
// }

static dmRigDDF::AnimationTrack* CreateAnimationTracks(const dmRigDDF::Bone* bones, uint32_t bone_count,
                                                        dmHashTable64<uint32_t>& bone_indices,
                                                        uint32_t num_samples,
                                                        const dmRigDDF::AnimationTrack* tracks, uint32_t track_count)
{
    dmRigDDF::AnimationTrack* out_tracks = new dmRigDDF::AnimationTrack[bone_count];
    for (uint32_t i = 0; i < bone_count; ++i)
    {
        const dmRigDDF::Bone* bone = &bones[i];
        dmRigDDF::AnimationTrack* out_track = &out_tracks[i];

        out_track->m_BoneId = bone->m_Id;

        out_track->m_Positions.m_Count = 3;
        out_track->m_Positions.m_Data = new float[out_track->m_Positions.m_Count];

        out_track->m_Rotations.m_Count = 4;
        out_track->m_Rotations.m_Data = new float[out_track->m_Rotations.m_Count];

        out_track->m_Scale.m_Count = 3;
        out_track->m_Scale.m_Data = new float[out_track->m_Scale.m_Count];

        for (uint32_t j = 0; j < 1; ++j)
        {
            out_track->m_Positions.m_Data[j*3+0] = bone->m_Local.GetTranslation().getX();
            out_track->m_Positions.m_Data[j*3+1] = bone->m_Local.GetTranslation().getY();
            out_track->m_Positions.m_Data[j*3+2] = bone->m_Local.GetTranslation().getZ();

            out_track->m_Rotations.m_Data[j*4+0] = bone->m_Local.GetRotation().getX();
            out_track->m_Rotations.m_Data[j*4+1] = bone->m_Local.GetRotation().getY();
            out_track->m_Rotations.m_Data[j*4+2] = bone->m_Local.GetRotation().getZ();
            out_track->m_Rotations.m_Data[j*4+3] = bone->m_Local.GetRotation().getW();

            out_track->m_Scale.m_Data[j*3+0] = bone->m_Local.GetScale().getX();
            out_track->m_Scale.m_Data[j*3+1] = bone->m_Local.GetScale().getY();
            out_track->m_Scale.m_Data[j*3+2] = bone->m_Local.GetScale().getZ();
        }
    }

    // Overwrite the keys of the tracks passed in
    for (uint32_t ti = 0; ti < track_count; ++ti)
    {
        const dmRigDDF::AnimationTrack* track = &tracks[ti];
        uint32_t* bone_index = bone_indices.Get(track->m_BoneId);
        if (!bone_index)
            continue;
        if (*bone_index >= bone_count)
            continue;

        dmRigDDF::AnimationTrack* out_track = &out_tracks[*bone_index];

        if (track->m_Positions.m_Count)
        {
            delete[] out_track->m_Positions.m_Data;
            out_track->m_Positions.m_Count = track->m_Positions.m_Count;
            out_track->m_Positions.m_Data = new float[track->m_Positions.m_Count];
            memcpy(out_track->m_Positions.m_Data, track->m_Positions.m_Data, track->m_Positions.m_Count * sizeof(float));
        }

        if (track->m_Rotations.m_Count)
        {
            delete[] out_track->m_Rotations.m_Data;
            out_track->m_Rotations.m_Count = track->m_Rotations.m_Count;
            out_track->m_Rotations.m_Data = new float[track->m_Rotations.m_Count];
            memcpy(out_track->m_Rotations.m_Data, track->m_Rotations.m_Data, track->m_Rotations.m_Count * sizeof(float));
        }

        if (track->m_Scale.m_Count)
        {
            delete[] out_track->m_Scale.m_Data;
            out_track->m_Scale.m_Count = track->m_Scale.m_Count;
            out_track->m_Scale.m_Data = new float[track->m_Scale.m_Count];
            memcpy(out_track->m_Scale.m_Data, track->m_Scale.m_Data, track->m_Scale.m_Count * sizeof(float));
        }
    }

    return out_tracks;
}

static void DeleteAnimationTracks(const dmRigDDF::AnimationTrack* tracks, uint32_t track_count)
{
    for (uint32_t i = 0; i < track_count; ++i)
    {
        const dmRigDDF::AnimationTrack* track = &tracks[i];
        if(track->m_Positions.m_Count)
            delete[] track->m_Positions.m_Data;
        if(track->m_Rotations.m_Count)
            delete[] track->m_Rotations.m_Data;
        if(track->m_Scale.m_Count)
            delete[] track->m_Scale.m_Data;
    }
}

void SetUpSimpleRig(dmArray<dmRig::RigBone>& bind_pose, dmHashTable64<uint32_t>& bone_indices, dmRigDDF::Skeleton* skeleton, dmRigDDF::MeshSet* mesh_set, dmRigDDF::AnimationSet* animation_set)
{

    /*

        Note:
            - Skeleton has a depth first bone hierarchy, as expected by the engine.
            - See rig_ddf.proto for detailed information on skeleton, meshset and animationset
              decoupling and usage of bone lists.

        ------------------------------------

        Bones:

            (5)
             ^
             |
             |
            (4)
             ^        ^
             |        |
             |        |
            (3)       |
             ^        |
         B:  |        |
             |        |
            (0)---->(1,2)---->

            A:

         A: 0: Pos; (0,0), rotation; 0
            1: Pos; (1,0), rotation; 0
            2: Pos; (1,0), rotation; 90, scale; (2, 1)

         B: 0: Pos; (0,0), rotation; 0
            3: Pos; (0,1), rotation; 0
            4: Pos; (0,2), rotation; 0

        ------------------------------------

            Animation 0 (id: "valid") for Bone A:

            I:
            (0)---->(1)---->

            II:
                     ^
                     |
                     |
            (0)---->(1)

            III:

             ^
             |
             |
            (1)
             ^
             |
             |
            (0)


        ------------------------------------

            Animation 1 (id: "scaling") for Bone A:

            I:
            (0)---->(1)---->

            II:
            (0) (scale 2x)
             |
             |
             |
             |
             v
             (1)---->


        ------------------------------------

            Animation 2 (id: "invalid_bones") for IK on Bone B.

            Tries to animate a bone that does not exist.

        ------------------------------------

            Animation 3 (id: "rot_blend1")

                Has a "static" rotation of bone 1 -89 degrees on Z.

            Animation 4 (id: "rot_blend2")

                Has a "static" rotation of bone 1 +89 degrees on Z.

            Used to test bone rotation slerp.

        ------------------------------------

            Animation 5 (id: "trans_rot")

                Rotation and translation on bone 0.

            A:
                       ^
                       |
                       |
              x - - - (0)

            0: Pos; (10,0), rotation: 90 degrees around Z

        */

        uint32_t bone_count = 6;
        skeleton->m_Bones.m_Data = new dmRigDDF::Bone[bone_count];
        skeleton->m_Bones.m_Count = bone_count;

        // Bone 0
        dmRigDDF::Bone& bone0 = skeleton->m_Bones.m_Data[0];
        bone0.m_Parent       = dmRig::INVALID_BONE_INDEX;
        bone0.m_Id           = 0;
        bone0.m_Length       = 0.0f;
        bone0.m_Local.SetIdentity();
        bone0.m_InverseBindPose.SetIdentity();

        // Bone 1
        dmRigDDF::Bone& bone1 = skeleton->m_Bones.m_Data[1];
        bone1.m_Parent       = 0;
        bone1.m_Id           = 1;
        bone1.m_Length       = 1.0f;
        bone1.m_Local.SetIdentity();
        bone1.m_Local.SetTranslation(Vector3(1.0f, 0.0f, 0.0f));
        bone1.m_InverseBindPose.SetIdentity();

        // Bone 2
        dmRigDDF::Bone& bone2 = skeleton->m_Bones.m_Data[2];
        bone2.m_Parent       = 0;
        bone2.m_Id           = 2;
        bone2.m_Length       = 1.0f;
        bone2.m_Local.SetTranslation(Vector3(1.0f, 0.0f, 0.0f));
        bone2.m_Local.SetRotation(Quat::rotationZ((float)M_PI / 2.0f));
        bone2.m_Local.SetScale(Vector3(2.0f, 1.0f, 1.0f));
        bone2.m_InverseBindPose.SetIdentity();

        // Bone 3
        dmRigDDF::Bone& bone3 = skeleton->m_Bones.m_Data[3];
        bone3.m_Parent       = 0;
        bone3.m_Id           = 3;
        bone3.m_Length       = 1.0f;
        bone3.m_Local.SetIdentity();
        bone3.m_Local.SetTranslation(Vector3(0.0f, 1.0f, 0.0f));
        bone3.m_InverseBindPose.SetIdentity();

        // Bone 4
        dmRigDDF::Bone& bone4 = skeleton->m_Bones.m_Data[4];
        bone4.m_Parent       = 3;
        bone4.m_Id           = 4;
        bone4.m_Length       = 1.0f;
        bone4.m_Local.SetIdentity();
        bone4.m_Local.SetTranslation(Vector3(0.0f, 1.0f, 0.0f));
        bone4.m_InverseBindPose.SetIdentity();

        // Bone 5
        dmRigDDF::Bone& bone5 = skeleton->m_Bones.m_Data[5];
        bone5.m_Parent       = 4;
        bone5.m_Id           = 5;
        bone5.m_Length       = 1.0f;
        bone5.m_Local.SetIdentity();
        bone5.m_Local.SetTranslation(Vector3(0.0f, 1.0f, 0.0f));
        bone5.m_InverseBindPose.SetIdentity();

        bind_pose.SetCapacity(bone_count);
        bind_pose.SetSize(bone_count);

        CalcWorldTransforms(skeleton->m_Bones.m_Data, bone_count);

        bone_indices.SetCapacity((bone_count*2)/3, bone_count);
        for (uint32_t i = 0; i < bone_count; ++i)
        {
            bone_indices.Put(skeleton->m_Bones[i].m_Id, i);
        }

//PrintTransforms(skeleton->m_Bones.m_Data, bone_count);

        // Calculate bind pose
        dmRig::CopyBindPose(*skeleton, bind_pose);

        // Bone animations
        uint32_t animation_count = 6;
        animation_set->m_Animations.m_Data = new dmRigDDF::RigAnimation[animation_count]();
        animation_set->m_Animations.m_Count = animation_count;
        dmRigDDF::RigAnimation& anim0 = animation_set->m_Animations.m_Data[0];
        dmRigDDF::RigAnimation& anim1 = animation_set->m_Animations.m_Data[1];
        dmRigDDF::RigAnimation& anim2 = animation_set->m_Animations.m_Data[2];
        dmRigDDF::RigAnimation& anim3 = animation_set->m_Animations.m_Data[3];
        dmRigDDF::RigAnimation& anim4 = animation_set->m_Animations.m_Data[4];
        dmRigDDF::RigAnimation& anim5 = animation_set->m_Animations.m_Data[5];
        anim0.m_Id = dmHashString64("valid");
        anim0.m_Duration            = 3.0f;
        anim0.m_SampleRate          = 1.0f;
        anim0.m_EventTracks.m_Count = 0;
        anim1.m_Id = dmHashString64("scaling");
        anim1.m_Duration            = 2.0f;
        anim1.m_SampleRate          = 1.0f;
        anim1.m_EventTracks.m_Count = 0;
        anim2.m_Id = dmHashString64("invalid_bones");
        anim2.m_Duration            = 3.0f;
        anim2.m_SampleRate          = 1.0f;
        anim2.m_EventTracks.m_Count = 0;
        anim3.m_Id = dmHashString64("rot_blend1");
        anim3.m_Duration            = 1.0f;
        anim3.m_SampleRate          = 1.0f;
        anim3.m_EventTracks.m_Count = 0;
        anim4.m_Id = dmHashString64("rot_blend2");
        anim4.m_Duration            = 1.0f;
        anim4.m_SampleRate          = 1.0f;
        anim4.m_EventTracks.m_Count = 0;
        anim5.m_Id = dmHashString64("trans_rot");
        anim5.m_Duration            = 1.0f;
        anim5.m_SampleRate          = 1.0f;
        anim5.m_EventTracks.m_Count = 0;

        // Animation 0: "valid"
        {
            uint32_t track_count = 2;
            dmRigDDF::AnimationTrack* tracks = new dmRigDDF::AnimationTrack[track_count];
            dmRigDDF::AnimationTrack& anim_track0 = tracks[0];
            dmRigDDF::AnimationTrack& anim_track1 = tracks[1];
            memset(&anim_track0, 0, sizeof(dmRigDDF::AnimationTrack));
            memset(&anim_track1, 0, sizeof(dmRigDDF::AnimationTrack));

            anim_track0.m_BoneId         = 0;
            anim_track1.m_BoneId         = 1;

            uint32_t samples = 5;
            anim_track0.m_Rotations.m_Data = new float[samples*4];
            anim_track0.m_Rotations.m_Count = samples*4;
            ((Quat*)anim_track0.m_Rotations.m_Data)[0] = Quat::identity();
            ((Quat*)anim_track0.m_Rotations.m_Data)[1] = Quat::identity();
            ((Quat*)anim_track0.m_Rotations.m_Data)[2] = Quat::rotationZ((float)M_PI / 2.0f);
            ((Quat*)anim_track0.m_Rotations.m_Data)[3] = Quat::rotationZ((float)M_PI / 2.0f);
            ((Quat*)anim_track0.m_Rotations.m_Data)[4] = Quat::rotationZ((float)M_PI / 2.0f);

            anim_track1.m_Rotations.m_Data = new float[samples*4];
            anim_track1.m_Rotations.m_Count = samples*4;
            ((Quat*)anim_track1.m_Rotations.m_Data)[0] = Quat::identity();
            ((Quat*)anim_track1.m_Rotations.m_Data)[1] = Quat::rotationZ((float)M_PI / 2.0f);
            ((Quat*)anim_track1.m_Rotations.m_Data)[2] = Quat::identity();
            ((Quat*)anim_track1.m_Rotations.m_Data)[3] = Quat::identity();
            ((Quat*)anim_track1.m_Rotations.m_Data)[4] = Quat::identity();

            dmRigDDF::AnimationTrack* merged_tracks = CreateAnimationTracks(skeleton->m_Bones.m_Data, skeleton->m_Bones.m_Count, bone_indices, samples,
                                                                            tracks, track_count);
            anim0.m_Tracks.m_Data = merged_tracks;
            anim0.m_Tracks.m_Count = skeleton->m_Bones.m_Count;
            DeleteAnimationTracks(tracks, track_count);
            delete[] tracks;
        }

        // Animation 1: "scaling"
        {
            uint32_t track_count = 2; // 2x rotation, 1x scale
            dmRigDDF::AnimationTrack* tracks = new dmRigDDF::AnimationTrack[track_count];
            dmRigDDF::AnimationTrack& anim_track0 = tracks[0];
            dmRigDDF::AnimationTrack& anim_track1 = tracks[1];
            memset(&anim_track0, 0, sizeof(dmRigDDF::AnimationTrack));
            memset(&anim_track1, 0, sizeof(dmRigDDF::AnimationTrack));

            anim_track0.m_BoneId = 5;
            anim_track1.m_BoneId = 4;

            uint32_t samples = 3;
            anim_track0.m_Rotations.m_Data = new float[samples*4];
            anim_track0.m_Rotations.m_Count = samples*4;
            ((Quat*)anim_track0.m_Rotations.m_Data)[0] = Quat::identity();
            ((Quat*)anim_track0.m_Rotations.m_Data)[1] = Quat::rotationZ((float)M_PI / 2.0f);
            ((Quat*)anim_track0.m_Rotations.m_Data)[2] = Quat::rotationZ((float)M_PI / 2.0f);

            anim_track0.m_Scale.m_Data = new float[samples*3];
            anim_track0.m_Scale.m_Count = samples*3;
            anim_track0.m_Scale.m_Data[0] = 1.0f;
            anim_track0.m_Scale.m_Data[1] = 1.0f;
            anim_track0.m_Scale.m_Data[2] = 1.0f;
            anim_track0.m_Scale.m_Data[3] = 2.0f;
            anim_track0.m_Scale.m_Data[4] = 1.0f;
            anim_track0.m_Scale.m_Data[5] = 1.0f;
            anim_track0.m_Scale.m_Data[6] = 2.0f;
            anim_track0.m_Scale.m_Data[7] = 1.0f;
            anim_track0.m_Scale.m_Data[8] = 1.0f;

            anim_track1.m_Rotations.m_Data = new float[samples*4];
            anim_track1.m_Rotations.m_Count = samples*4;
            ((Quat*)anim_track1.m_Rotations.m_Data)[0] = Quat::identity();
            ((Quat*)anim_track1.m_Rotations.m_Data)[1] = Quat::rotationZ(-(float)M_PI / 2.0f);
            ((Quat*)anim_track1.m_Rotations.m_Data)[2] = Quat::rotationZ(-(float)M_PI / 2.0f);

            dmRigDDF::AnimationTrack* merged_tracks = CreateAnimationTracks(skeleton->m_Bones.m_Data, skeleton->m_Bones.m_Count, bone_indices, samples,
                                                                            tracks, track_count);
            anim1.m_Tracks.m_Data = merged_tracks;
            anim1.m_Tracks.m_Count = skeleton->m_Bones.m_Count;
            DeleteAnimationTracks(tracks, track_count);
            delete[] tracks;
        }

        // Animation 2: "invalid_bones"
        {
            uint32_t track_count = 1;
            dmRigDDF::AnimationTrack* tracks = new dmRigDDF::AnimationTrack[track_count];
            dmRigDDF::AnimationTrack& anim_track0 = tracks[0];
            memset(&anim_track0, 0, sizeof(dmRigDDF::AnimationTrack));

            anim_track0.m_BoneId = 6;

            uint32_t samples = 4;
            anim_track0.m_Rotations.m_Data = new float[samples*4];
            anim_track0.m_Rotations.m_Count = samples*4;
            ((Quat*)anim_track0.m_Rotations.m_Data)[0] = Quat::identity();
            ((Quat*)anim_track0.m_Rotations.m_Data)[1] = Quat::identity();
            ((Quat*)anim_track0.m_Rotations.m_Data)[2] = Quat::rotationZ((float)M_PI / 2.0f);
            ((Quat*)anim_track0.m_Rotations.m_Data)[3] = Quat::rotationZ((float)M_PI / 2.0f);

            dmRigDDF::AnimationTrack* merged_tracks = CreateAnimationTracks(skeleton->m_Bones.m_Data, skeleton->m_Bones.m_Count, bone_indices, samples,
                                                                            tracks, track_count);
            anim2.m_Tracks.m_Data = merged_tracks;
            anim2.m_Tracks.m_Count = skeleton->m_Bones.m_Count;
            DeleteAnimationTracks(tracks, track_count);
            delete[] tracks;
        }

        // Animation 3: "rot_blend1"
        {
            uint32_t track_count = 1;
            dmRigDDF::AnimationTrack* tracks = new dmRigDDF::AnimationTrack[track_count];
            dmRigDDF::AnimationTrack& anim_track0 = tracks[0];
            memset(&anim_track0, 0, sizeof(dmRigDDF::AnimationTrack));

            anim_track0.m_BoneId = 0;

            uint32_t samples = 2;
            anim_track0.m_Rotations.m_Data = new float[samples*4];
            anim_track0.m_Rotations.m_Count = samples*4;
            float rot_angle = dmMath::DegToRad(-89.0f);
            ((Quat*)anim_track0.m_Rotations.m_Data)[0] = Quat::rotationZ(rot_angle);
            ((Quat*)anim_track0.m_Rotations.m_Data)[1] = Quat::rotationZ(rot_angle);

            dmRigDDF::AnimationTrack* merged_tracks = CreateAnimationTracks(skeleton->m_Bones.m_Data, skeleton->m_Bones.m_Count, bone_indices, samples,
                                                                            tracks, track_count);
            anim3.m_Tracks.m_Data = merged_tracks;
            anim3.m_Tracks.m_Count = skeleton->m_Bones.m_Count;
            DeleteAnimationTracks(tracks, track_count);
            delete[] tracks;
        }

        // Animation 4: "rot_blend2"
        {
            uint32_t track_count = 1;
            dmRigDDF::AnimationTrack* tracks = new dmRigDDF::AnimationTrack[track_count];
            dmRigDDF::AnimationTrack& anim_track0 = tracks[0];
            memset(&anim_track0, 0, sizeof(dmRigDDF::AnimationTrack));

            anim_track0.m_BoneId = 0;

            uint32_t samples = 2;
            anim_track0.m_Rotations.m_Data = new float[samples*4];
            anim_track0.m_Rotations.m_Count = samples*4;
            float rot_angle = dmMath::DegToRad(89.0f);
            ((Quat*)anim_track0.m_Rotations.m_Data)[0] = Quat::rotationZ(rot_angle);
            ((Quat*)anim_track0.m_Rotations.m_Data)[1] = Quat::rotationZ(rot_angle);

            dmRigDDF::AnimationTrack* merged_tracks = CreateAnimationTracks(skeleton->m_Bones.m_Data, skeleton->m_Bones.m_Count, bone_indices, samples,
                                                                            tracks, track_count);
            anim4.m_Tracks.m_Data = merged_tracks;
            anim4.m_Tracks.m_Count = skeleton->m_Bones.m_Count;
            DeleteAnimationTracks(tracks, track_count);
            delete[] tracks;
        }

        // Animation 5: "trans_rot"
        {
            uint32_t track_count = 1;
            uint32_t samples = 2;

            dmRigDDF::AnimationTrack* tracks = new dmRigDDF::AnimationTrack[track_count];
            dmRigDDF::AnimationTrack& anim_track0 = tracks[0];
            memset(&anim_track0, 0, sizeof(dmRigDDF::AnimationTrack));

            anim_track0.m_BoneId = 0;

            anim_track0.m_Rotations.m_Data = new float[samples*4];
            anim_track0.m_Rotations.m_Count = samples*4;
            ((Quat*)anim_track0.m_Rotations.m_Data)[0] = Quat::rotationZ((float)M_PI / 2.0f);
            ((Quat*)anim_track0.m_Rotations.m_Data)[1] = Quat::rotationZ((float)M_PI / 2.0f);

            anim_track0.m_Positions.m_Data = new float[samples*3];
            anim_track0.m_Positions.m_Count = samples*3;
            anim_track0.m_Positions.m_Data[0] = 10.0f;
            anim_track0.m_Positions.m_Data[1] = 0.0f;
            anim_track0.m_Positions.m_Data[2] = 0.0f;
            anim_track0.m_Positions.m_Data[3] = 10.0f;
            anim_track0.m_Positions.m_Data[4] = 0.0f;
            anim_track0.m_Positions.m_Data[5] = 0.0f;

            dmRigDDF::AnimationTrack* merged_tracks = CreateAnimationTracks(skeleton->m_Bones.m_Data, skeleton->m_Bones.m_Count, bone_indices, samples,
                                                                            tracks, track_count);
            anim5.m_Tracks.m_Data = merged_tracks;
            anim5.m_Tracks.m_Count = skeleton->m_Bones.m_Count;
            DeleteAnimationTracks(tracks, track_count);
            delete[] tracks;
        }

        // Meshes / skins
        mesh_set->m_Models.m_Count = 2;
        mesh_set->m_Models.m_Data = new dmRigDDF::Model[mesh_set->m_Models.m_Count]();

        mesh_set->m_Models.m_Data[0].m_Meshes.m_Data = new dmRigDDF::Mesh[1]();
        mesh_set->m_Models.m_Data[0].m_Meshes.m_Count = 1;
        mesh_set->m_Models.m_Data[0].m_Id = dmHashString64("test");
        mesh_set->m_Models.m_Data[0].m_Local.SetIdentity();

        mesh_set->m_Models.m_Data[1].m_Meshes.m_Data = new dmRigDDF::Mesh[2]();
        mesh_set->m_Models.m_Data[1].m_Meshes.m_Count = 2;
        mesh_set->m_Models.m_Data[1].m_Id = dmHashString64("test2");
        mesh_set->m_Models.m_Data[1].m_Local.SetIdentity();

        mesh_set->m_MaxBoneCount = bone_count + 1;

        // Create mesh data for skins
        CreateTestMesh(mesh_set, 0, 0, Vector4(0.0f));
        CreateTestMesh(mesh_set, 1, 0, Vector4(0.5f, 0.4f, 0.3f, 0.2f));
        CreateTestMesh(mesh_set, 1, 1, Vector4(1.0f, 0.9f, 0.8f, 0.7f));

        mesh_set->m_BoneList.m_Data = new uint64_t[bone_count];
        mesh_set->m_BoneList.m_Count = bone_count;
        for (uint32_t i = 0; i < bone_count; ++i)
        {
            mesh_set->m_BoneList.m_Data[i] = i;
        }
}

class RigContextTest : public jc_test_base_class
{
public:
    dmRig::HRigContext m_Context;

protected:
    void SetUp() override {
        dmRig::NewContextParams params = {0};
        params.m_MaxRigInstanceCount = 2;
        if (dmRig::RESULT_OK != dmRig::NewContext(params, &m_Context)) {
            dmLogError("Could not create rig context!");
        }
    }

    void TearDown() override {
        dmRig::DeleteContext(m_Context);
    }
};

template<typename T>
class RigContextCursorTest : public jc_test_params_class<T>
{
public:
    dmRig::HRigContext m_Context;

    void SetUp() override {
        dmRig::NewContextParams params = {0};
        params.m_MaxRigInstanceCount = 2;
        if (dmRig::RESULT_OK != dmRig::NewContext(params, &m_Context)) {
            dmLogError("Could not create rig context");
        }
    }

    void TearDown() override {
        dmRig::DeleteContext(m_Context);
    }
};

template<typename T>
class RigInstanceCursorTest : public RigContextCursorTest<T>
{
public:
    dmRig::HRigInstance     m_Instance;
    dmArray<dmRig::RigBone> m_BindPose;
    dmHashTable64<uint32_t> m_BoneIndices;
    dmRigDDF::Skeleton*     m_Skeleton;
    dmRigDDF::MeshSet*      m_MeshSet;
    dmRigDDF::AnimationSet* m_AnimationSet;

protected:
    void SetUp() override {
        RigContextCursorTest<T>::SetUp();

        m_Instance = 0x0;

        m_Skeleton     = new dmRigDDF::Skeleton();
        m_MeshSet      = new dmRigDDF::MeshSet();
        m_AnimationSet = new dmRigDDF::AnimationSet();
        SetUpSimpleRig(m_BindPose, m_BoneIndices, m_Skeleton, m_MeshSet, m_AnimationSet);

        // Data
        dmRig::InstanceCreateParams create_params = {0};
        create_params.m_BindPose     = &m_BindPose;
        create_params.m_BoneIndices  = &m_BoneIndices;
        create_params.m_Skeleton     = m_Skeleton;
        create_params.m_MeshSet      = m_MeshSet;
        create_params.m_AnimationSet = m_AnimationSet;

        create_params.m_ModelId          = dmHashString64((const char*)"test");
        create_params.m_DefaultAnimation = dmHashString64((const char*)"");

        if (dmRig::RESULT_OK != dmRig::InstanceCreate(RigContextCursorTest<T>::m_Context, create_params, &m_Instance)) {
            dmLogError("Could not create rig instance!");
        }
    }

    void TearDown() override {
        if (dmRig::RESULT_OK != dmRig::InstanceDestroy(RigContextCursorTest<T>::m_Context, m_Instance)) {
            dmLogError("Could not delete rig instance!");
        }

        DeleteRigData(m_MeshSet, m_Skeleton, m_AnimationSet);

        RigContextCursorTest<T>::TearDown();
    }
};

class RigInstanceCursorBackwardTest : public RigInstanceCursorTest<dmRig::RigPlayback>
{
public:
    virtual ~RigInstanceCursorBackwardTest() {}
};

class RigInstanceCursorForwardTest : public RigInstanceCursorTest<dmRig::RigPlayback>
{
public:
    virtual ~RigInstanceCursorForwardTest() {}
};

class RigInstanceCursorPingpongTest : public RigInstanceCursorTest<dmRig::RigPlayback>
{
public:
    virtual ~RigInstanceCursorPingpongTest() {}
};

TEST_P(RigInstanceCursorPingpongTest, CursorSet)
{
    dmRig::RigPlayback playback_mode = GetParam();

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), playback_mode, 0.0f, 0.0f, 1.0f));

    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    // Setting cursor > 0.5f (normalized) should still put the cursor in the "ping" part of the animation
    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 2.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.0f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_NEAR(3.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
}

TEST_P(RigInstanceCursorBackwardTest, CursorSet)
{
    dmRig::RigPlayback playback_mode = GetParam();

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), playback_mode, 0.0f, 0.0f, 1.0f));

    // Starts playing from "end"
    ASSERT_NEAR(3.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    // Steps in direction from "end" towards "start"
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_NEAR(2.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.0f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    // Cursor set at 0.0 should place cursor at 0.0
    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 0.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    // Cursor placed at end should place cursor at end
    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 3.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(3.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    // Place cursor at arbitrary positions
    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 0.5f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 0.25f, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.25f * 3.f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.25f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    // Over/under placed cursor should wrap correctly
    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 3.5f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, -3.5f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.5f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.5f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 1.0f, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(3.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, -12.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(3.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 12.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(3.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, -10.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.0f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 10.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
}

TEST_P(RigInstanceCursorForwardTest, CursorSet)
{
    dmRig::RigPlayback playback_mode = GetParam();

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), playback_mode, 0.0f, 0.0f, 1.0f));

    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 0.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 0.5f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 0.0f, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 1.0f, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(3.0f * 1.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 0.5f, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(3.0f * 0.5f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    ASSERT_NEAR(2.5f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.5f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 12.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(3.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, -12.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(3.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, -1.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.0f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, -1.2f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.8f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.8f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
}

dmRig::RigPlayback playback_modes_pingpong[] = {
    dmRig::PLAYBACK_ONCE_PINGPONG,  dmRig::PLAYBACK_LOOP_PINGPONG
};

dmRig::RigPlayback playback_modes_forward[] = {
    dmRig::PLAYBACK_ONCE_FORWARD, dmRig::PLAYBACK_LOOP_FORWARD
};

dmRig::RigPlayback playback_modes_backward[] = {
    dmRig::PLAYBACK_ONCE_BACKWARD,  dmRig::PLAYBACK_LOOP_BACKWARD
};

dmRig::RigPlayback playback_modes_all[] = {
    dmRig::PLAYBACK_ONCE_PINGPONG,  dmRig::PLAYBACK_LOOP_PINGPONG,  dmRig::PLAYBACK_ONCE_FORWARD,
    dmRig::PLAYBACK_LOOP_FORWARD,   dmRig::PLAYBACK_ONCE_BACKWARD,  dmRig::PLAYBACK_LOOP_BACKWARD
};

INSTANTIATE_TEST_CASE_P(Rig, RigInstanceCursorForwardTest, jc_test_values_in(playback_modes_forward));
INSTANTIATE_TEST_CASE_P(Rig, RigInstanceCursorBackwardTest, jc_test_values_in(playback_modes_backward));
INSTANTIATE_TEST_CASE_P(Rig, RigInstanceCursorPingpongTest, jc_test_values_in(playback_modes_pingpong));

class RigInstanceTest : public RigContextTest
{
public:
    dmRig::HRigInstance     m_Instance;
    dmArray<dmRig::RigBone> m_BindPose;
    dmHashTable64<uint32_t> m_BoneIndices;
    dmRigDDF::Skeleton*     m_Skeleton;
    dmRigDDF::MeshSet*      m_MeshSet;
    dmRigDDF::Mesh*         m_FirstMesh;
    dmRigDDF::AnimationSet* m_AnimationSet;

protected:
    void SetUp() override {
        RigContextTest::SetUp();

        m_Instance = 0x0;

        m_Skeleton     = new dmRigDDF::Skeleton();
        m_MeshSet      = new dmRigDDF::MeshSet();
        m_AnimationSet = new dmRigDDF::AnimationSet();
        SetUpSimpleRig(m_BindPose, m_BoneIndices, m_Skeleton, m_MeshSet, m_AnimationSet);

        m_FirstMesh = &m_MeshSet->m_Models.m_Data[0].m_Meshes.m_Data[0];

        // Data
        dmRig::InstanceCreateParams create_params = {0};
        create_params.m_BindPose     = &m_BindPose;
        create_params.m_BoneIndices  = &m_BoneIndices;
        create_params.m_Skeleton     = m_Skeleton;
        create_params.m_MeshSet      = m_MeshSet;
        create_params.m_AnimationSet = m_AnimationSet;

        create_params.m_ModelId          = dmHashString64((const char*)"test");
        create_params.m_DefaultAnimation = dmHashString64((const char*)"");

        if (dmRig::RESULT_OK != dmRig::InstanceCreate(m_Context, create_params, &m_Instance)) {
            dmLogError("Could not create rig instance!");
        }
    }

    void TearDown() override {
        if (dmRig::RESULT_OK != dmRig::InstanceDestroy(m_Context, m_Instance)) {
            dmLogError("Could not delete rig instance!");
        }

        DeleteRigData(m_MeshSet, m_Skeleton, m_AnimationSet);

        RigContextTest::TearDown();
    }
};

class AnimationLayerTest : public RigInstanceTest
{
    protected:
    void SetUp() override
    {
        RigInstanceTest::SetUp();
        for (uint32_t i = 0; i < m_AnimationSet->m_Animations.m_Count; ++i)
        {
            dmRigDDF::RigAnimation& animation = m_AnimationSet->m_Animations[i];
            DeleteRigAnimation(animation);
            memset(&animation, 0, sizeof(animation));
            animation.m_Id = i + 1;
            animation.m_Duration = 2.0f;
            animation.m_SampleRate = 1.0f;
            animation.m_Tracks.m_Count = m_Skeleton->m_Bones.m_Count;
            animation.m_Tracks.m_Data = new dmRigDDF::AnimationTrack[animation.m_Tracks.m_Count]();
            for (uint32_t bi = 0; bi < animation.m_Tracks.m_Count; ++bi)
            {
                dmRigDDF::AnimationTrack& track = animation.m_Tracks[bi];
                track.m_BoneId = bi;
                track.m_Positions.m_Count = 3;
                track.m_Positions.m_Data = new float[3];
                track.m_Positions[0] = 10.0f * (i + 1);
                track.m_Positions[1] = track.m_Positions[2] = 0;
            }
        }
    }

    dmRig::HAnimationLayer Layer(const char* name, int order, float weight, const dmhash_t* bones = 0, uint32_t count = 0)
    {
        dmRig::AnimationLayerParams params = { dmHashString64(name), order, weight, bones, count };
        return dmRig::NewAnimationLayer(params);
    }

    void CreateSharedPair(dmRig::HRigInstance& source, dmRig::HRigInstance& other)
    {
        dmRig::InstanceCreateParams params = {};
        params.m_BindPose = &m_BindPose;
        params.m_BoneIndices = &m_BoneIndices;
        params.m_Skeleton = m_Skeleton;
        params.m_MeshSet = m_MeshSet;
        params.m_AnimationSet = m_AnimationSet;
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(m_Context, params, &other));
        source = dmRig::NewPoseSource(m_Context, m_Instance, &m_BindPose);
        ASSERT_NE((dmRig::HRigInstance)0, source);
        dmRig::SetPoseSource(m_Instance, source);
        dmRig::SetPoseSource(other, source);
    }
};

static void CountCompletions(dmRig::RigEventType type, void* data, void* user_data1, void* user_data2)
{
    if (type == dmRig::RIG_EVENT_TYPE_COMPLETED)
    {
        uint32_t* count = (uint32_t*)user_data1;
        ++(*count);
    }
}

// A short one-shot must complete once and still reach its target pose at the end of the fade.
TEST_F(AnimationLayerTest, ShortBaseClipFinishesBlend)
{
    dmRig::HRigInstance source = dmRig::NewPoseSource(m_Context, m_Instance, &m_BindPose);
    dmRig::HRigInstance players[] = { m_Instance, source };
    for (uint32_t i = 0; i < DM_ARRAY_SIZE(players); ++i)
    {
        dmRig::HRigInstance player = players[i];
        if (player == source)
        {
            dmRig::SetPoseSource(m_Instance, source);
        }

        uint32_t completions = 0;
        dmRig::SetEventCallback(player, CountCompletions, &completions, 0);
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(player, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(player, 2, dmRig::PLAYBACK_ONCE_FORWARD, 1, 0, 10));
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.25f));
        ASSERT_EQ(1u, completions);
        ASSERT_NEAR(12.5f, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
        ASSERT_TRUE(dmRig::IsAnimating(player));
        dmRig::ResetPoseMatrixCache(m_Context);
        dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance);
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.75f));
        ASSERT_EQ(1u, completions);
        ASSERT_FALSE(dmRig::IsAnimating(player));
        ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
        ASSERT_NEAR(20, dmRig::GetPoseMatrixCache(m_Context)->m_PoseMatrices[0].getTranslation().getX(), RIG_EPSILON_FLOAT);
        dmRig::SetEventCallback(player, 0, 0, 0);
    }

    dmRig::SetPoseSource(m_Instance, 0);
    dmRig::DeletePoseSource(m_Context, source);
}

// Disabled followers must keep the same pose with and without a private overlay while the channel advances.
TEST_F(AnimationLayerTest, DisabledFollowerHoldsPose)
{
    dmRig::HRigInstance source, other;
    CreateSharedPair(source, other);
    dmRig::HAnimationLayer overlay = Layer("silent", 1, 0);
    for (uint32_t i = 0; i < 2; ++i)
    {
        if (i == 1)
        {
            ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(other, overlay, 3, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
        }

        ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
        dmRig::SetEnabled(other, false);
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
        ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
        ASSERT_NEAR(10, (*dmRig::GetPose(other))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
        dmRig::SetEnabled(other, true);
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
        ASSERT_NEAR(20, (*dmRig::GetPose(other))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    }

    dmRig::ReleaseAnimationLayer(overlay);

    // Destroying the last enabled follower must pause the source for the disabled one.
    dmRig::SetEnabled(m_Instance, false);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(m_Context, other));
    float cursor = dmRig::GetCursor(source, true);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
    ASSERT_EQ(cursor, dmRig::GetCursor(source, true));
    dmRig::SetPoseSource(m_Instance, 0);
    dmRig::DeletePoseSource(m_Context, source);
}

// Verify that a full instance pool can share one evaluation and one matrix range,
// and that private layers compose locally without changing another follower.
TEST_F(AnimationLayerTest, SharedPoseAndPrivateLayers)
{
    dmRig::HRigInstance source, other;
    CreateSharedPair(source, other);
    dmhash_t bone = 3;
    dmRig::HAnimationLayer overlay = Layer("upper", 1, 1, &bone, 1);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, overlay, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance), dmRig::AcquirePoseMatrixCacheEntry(m_Context, other));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_NEAR(0.25f, dmRig::GetCursor(source, true), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::GetPose(other), dmRig::GetPose(m_Instance));
    ASSERT_EQ(m_BindPose.Size(), dmRig::GetPoseMatrixCache(m_Context)->m_PoseMatrices.Size());
    ASSERT_NEAR(20, (*dmRig::GetPose(other))[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);

    dmRig::ResetPoseMatrixCache(m_Context);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(other, overlay, 3, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_NEAR(20, (*dmRig::GetPose(other))[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NE(dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance), dmRig::AcquirePoseMatrixCacheEntry(m_Context, other));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_EQ(2 * m_BindPose.Size(), dmRig::GetPoseMatrixCache(m_Context)->m_PoseMatrices.Size());
    ASSERT_NEAR(10, (*dmRig::GetPose(other))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(30, (*dmRig::GetPose(other))[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);

    dmRig::SetEnabled(m_Instance, false);
    dmRig::SetEnabled(other, false);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_NEAR(0.5f, dmRig::GetCursor(source, true), RIG_EPSILON_FLOAT);
    dmRig::SetEnabled(other, true);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_NEAR(0.75f, dmRig::GetCursor(source, true), RIG_EPSILON_FLOAT);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(other));
    dmRig::SetPoseSource(m_Instance, 0);
    dmRig::DeletePoseSource(m_Context, source);
    dmRig::ResetPoseMatrixCache(m_Context);
    dmRig::AcquirePoseMatrixCacheEntry(m_Context, other);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(other));
    ASSERT_NEAR(30, (*dmRig::GetPose(other))[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::ReleaseAnimationLayer(overlay);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(m_Context, other));
}

// Repeated cancellation must leave the detached pose visible to both attachments and GPU skinning.
TEST_F(AnimationLayerTest, RepeatedCancelKeepsFrozenPose)
{
    dmRig::HRigInstance source = dmRig::NewPoseSource(m_Context, m_Instance, &m_BindPose);
    dmRig::SetPoseSource(m_Instance, source);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance));
    dmRig::DeletePoseSource(m_Context, source);
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRig::ResetPoseMatrixCache(m_Context);
        dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance);
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
        ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
        ASSERT_NEAR(10, (*dmRig::GetPose(m_Instance))[0].m_World.GetTranslation().getX(), RIG_EPSILON_FLOAT);
        ASSERT_NEAR(10, dmRig::GetPoseMatrixCache(m_Context)->m_PoseMatrices[0].getTranslation().getX(), RIG_EPSILON_FLOAT);
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance));
        ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
    }
}

// Leaving a channel must blend from its evaluated pose, even after the last follower destroys the source.
TEST_F(AnimationLayerTest, BlendFromSharedPose)
{
    dmRig::HRigInstance source = dmRig::NewPoseSource(m_Context, m_Instance, &m_BindPose);
    dmRig::SetPoseSource(m_Instance, source);
    dmhash_t bone = 3;
    dmRig::HAnimationLayer overlay = Layer("upper", 1, 0.5f, &bone, 1);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, overlay, 3, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
    ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);

    // Validate the new clip before detaching, even when the follower has a private layer.
    ASSERT_EQ(dmRig::RESULT_ANIM_NOT_FOUND, dmRig::PlayAnimation(m_Instance, 999, dmRig::PLAYBACK_LOOP_FORWARD, 1, 0, 1));
    ASSERT_EQ(source, m_Instance->m_PoseSource);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 2, dmRig::PLAYBACK_LOOP_FORWARD, 1, 0, 1));
    ASSERT_EQ((dmRig::HRigInstance)0, m_Instance->m_PoseSource);
    dmRig::DeletePoseSource(m_Context, source);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
    ASSERT_NEAR(11, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(20.5f, (*dmRig::GetPose(m_Instance))[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.9f));
    ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(25, (*dmRig::GetPose(m_Instance))[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::ReleaseAnimationLayer(overlay);
}

static void SwitchPoseSource(dmRig::RigEventType type, void* data, void* user_data1, void* user_data2)
{
    if (type == dmRig::RIG_EVENT_TYPE_COMPLETED)
    {
        dmRig::SetPoseSource((dmRig::HRigInstance)user_data1, (dmRig::HRigInstance)user_data2);
    }
}

// A callback switch must keep CPU attachments and GPU matrices on the same frame through source destruction.
TEST_F(AnimationLayerTest, SwitchChannelAfterEvaluation)
{
    dmRig::HRigInstance first = dmRig::NewPoseSource(m_Context, m_Instance, &m_BindPose);
    dmRig::HRigInstance second = dmRig::NewPoseSource(m_Context, m_Instance, &m_BindPose);
    dmRig::SetPoseSource(m_Instance, first);
    dmRig::SetEventCallback(first, SwitchPoseSource, m_Instance, second);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(first, 1, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(second, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_NE(dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY, dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 2.0f));
    ASSERT_EQ(second, m_Instance->m_PoseSource);
    dmRig::DeletePoseSource(m_Context, first);
    const Matrix4* matrices;
    uint32_t count;
    dmRig::GetPoseMatrixCacheData(m_Context, &matrices, &count);
    ASSERT_EQ(m_BindPose.Size(), count);
    ASSERT_NEAR(10, matrices[0].getTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(10, (*dmRig::GetPose(m_Instance))[0].m_World.GetTranslation().getX(), RIG_EPSILON_FLOAT);

    dmRig::ResetPoseMatrixCache(m_Context);
    ASSERT_NE(dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY, dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
    dmRig::GetPoseMatrixCacheData(m_Context, &matrices, &count);
    ASSERT_NEAR(20, matrices[0].getTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[0].m_World.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::SetPoseSource(m_Instance, 0);
    dmRig::DeletePoseSource(m_Context, second);
}

// Cancelling a shared overlay after evaluation must keep the published frame until the next rig update.
TEST_F(AnimationLayerTest, CancelSharedPlaybackAfterEvaluation)
{
    dmRig::HRigInstance source = dmRig::NewPoseSource(m_Context, m_Instance, &m_BindPose);
    dmRig::SetPoseSource(m_Instance, source);
    dmRig::HAnimationLayer overlay = Layer("upper", 1, 1);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, overlay, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(source));
    ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
    ASSERT_NEAR(10, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.05f, dmRig::GetCursor(source, true), RIG_EPSILON_FLOAT);
    dmRig::SetPoseSource(m_Instance, 0);
    dmRig::DeletePoseSource(m_Context, source);
    dmRig::ReleaseAnimationLayer(overlay);
}

// Holding a channel's last frame must not change ordinary one-shot cache visibility.
TEST_F(AnimationLayerTest, SharedAndIndependentOneShotCache)
{
    dmRig::HRigInstance source = dmRig::NewPoseSource(m_Context, m_Instance, &m_BindPose);
    dmRig::SetPoseSource(m_Instance, source);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, 1, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 2.0f));
    dmRig::ResetPoseMatrixCache(m_Context);
    dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
    dmRig::SetPoseSource(m_Instance, 0);
    dmRig::DeletePoseSource(m_Context, source);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 2, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1));
    dmRig::ResetPoseMatrixCache(m_Context);
    dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 2.0f));
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
    dmRig::ResetPoseMatrixCache(m_Context);
    dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.1f));
    ASSERT_FALSE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
}

// Verifies subtree masks, deterministic overlap order and weight composition reach both world poses and skinning matrices.
TEST_F(AnimationLayerTest, MasksOrderWeightAndSkinning)
{
    dmhash_t lower_bones[] = { 3 };
    dmhash_t upper_bones[] = { 4 };
    dmRig::HAnimationLayer lower = Layer("lower", 1, 0.5f, lower_bones, 1);
    dmRig::HAnimationLayer upper = Layer("upper", 2, 0.5f, upper_bones, 1);
    dmRig::HAnimationLayer silent = Layer("silent", 3, 0.0f);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, upper, 3, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, lower, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, silent, 4, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    dmArray<dmRig::BonePose>& pose = *dmRig::GetPose(m_Instance);
    ASSERT_NEAR(10, pose[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(10, pose[1].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(15, pose[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(22.5f, pose[4].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(22.5f, pose[5].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(47.5f, pose[4].m_World.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    const Matrix4* matrices;
    uint32_t count;
    dmRig::GetPoseMatrixCacheData(m_Context, &matrices, &count);
    ASSERT_EQ(6u, count);
    for (uint32_t i = 0; i < count; ++i)
    {
        Matrix4 expected = dmTransform::ToMatrix4(pose[i].m_World) * m_BindPose[i].m_ModelToLocal;
        ASSERT_EQ(expected.getTranslation(), matrices[i].getTranslation());
    }
    dmRig::ReleaseAnimationLayer(lower);
    dmRig::ReleaseAnimationLayer(upper);
    dmRig::ReleaseAnimationLayer(silent);
}

// Verifies held overlays never feed back into the base, including when both clips finish and base playback restarts.
TEST_F(AnimationLayerTest, HeldPoseAndCancellation)
{
    dmRig::HAnimationLayer layer = Layer("half", 1, 0.5f);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 1, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 2, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1, 0));
    for (uint32_t i = 0; i < 5; ++i)
    {
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
        ASSERT_NEAR(15, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    }
    ASSERT_FALSE(dmRig::IsAnimating(m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 3, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(25, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(30, (*dmRig::GetPose(m_Instance))[0].m_World.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(1u, layer->m_RefCount);
    ASSERT_TRUE(m_Instance->m_Layers.Empty());
    dmRig::ReleaseAnimationLayer(layer);
}

// Verifies initial fades affect influence and crossfades use rest transforms for missing incoming channels.
TEST_F(AnimationLayerTest, FadeAndMissingChannels)
{
    dmRig::HAnimationLayer layer = Layer("half", 1, 0.5f);
    dmRigDDF::AnimationTrack& incoming = m_AnimationSet->m_Animations[1].m_Tracks[0];
    delete[] incoming.m_Positions.m_Data;
    incoming.m_Positions.m_Data = 0;
    incoming.m_Positions.m_Count = 0;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 3, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 1, dmRig::PLAYBACK_LOOP_FORWARD, 2, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(25, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 2, dmRig::PLAYBACK_LOOP_FORWARD, 2, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(17.5f, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::SetEnabled(m_Instance, false);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(17.5f, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::SetEnabled(m_Instance, true);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(15, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::ReleaseAnimationLayer(layer);
}

// Verifies replacing a partially activated layer preserves influence, even with a zero-time update.
TEST_F(AnimationLayerTest, ReplacementPreservesActivation)
{
    dmRig::HAnimationLayer layer = Layer("half", 1, 0.5f);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 3, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 1, dmRig::PLAYBACK_LOOP_FORWARD, 2, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(25, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 2, dmRig::PLAYBACK_LOOP_FORWARD, 2, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0));
    ASSERT_NEAR(25, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(22.5f, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(25, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::ReleaseAnimationLayer(layer);
}

// Verifies activation finishes on a held pose after replacement stops clip advancement and crossfading.
TEST_F(AnimationLayerTest, ActivationContinuesAfterReplacementCompletes)
{
    dmRig::HAnimationLayer layer = Layer("half", 1, 0.5f);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 3, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 1, dmRig::PLAYBACK_ONCE_FORWARD, 4, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 1, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 10, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0));
    ASSERT_NEAR(27.5f, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(25, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_TRUE(dmRig::IsAnimating(m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 2));
    ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_FALSE(dmRig::IsAnimating(m_Instance));
    dmRig::ReleaseAnimationLayer(layer);
}

// Verifies layer property writes target the incoming clip, preserve base state and refresh held poses without restarting.
TEST_F(AnimationLayerTest, PlaybackProperties)
{
    dmRig::HAnimationLayer layer = Layer("layer", 1, 1);
    ASSERT_EQ((dmRig::HAnimationLayer)0, dmRig::FindAnimationLayer(m_Instance, dmHashString64("layer")));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 3, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(layer, dmRig::FindAnimationLayer(m_Instance, dmHashString64("layer")));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 2, dmRig::PLAYBACK_ONCE_FORWARD, 1, 0, 2, 0));
    ASSERT_EQ(2u, dmRig::GetAnimation(m_Instance, layer));
    ASSERT_EQ(3u, dmRig::GetAnimation(m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, layer, 0.25f, true));
    ASSERT_NEAR(0.25f, dmRig::GetCursor(m_Instance, layer, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetPlaybackRate(m_Instance, layer, 0.5f));
    ASSERT_NEAR(0.5f, dmRig::GetPlaybackRate(m_Instance, layer), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1, dmRig::GetPlaybackRate(m_Instance), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(0.5f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f, dmRig::GetCursor(m_Instance, layer, true), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 3));
    ASSERT_FALSE(dmRig::IsAnimating(m_Instance));

    // Give the held clip a changing position so a cursor write must resample its pose.
    dmRigDDF::AnimationTrack& track = m_AnimationSet->m_Animations[1].m_Tracks[0];
    delete[] track.m_Positions.m_Data;
    track.m_Positions.m_Count = 9;
    track.m_Positions.m_Data = new float[9];
    const float positions[] = { 0, 0, 0, 10, 0, 0, 20, 0, 0 };
    memcpy(track.m_Positions.m_Data, positions, sizeof(positions));
    ASSERT_EQ(layer, dmRig::FindAnimationLayer(m_Instance, dmHashString64("layer")));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, layer, 0.25f, true));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(5, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.25f, dmRig::GetCursor(m_Instance, layer, true), RIG_EPSILON_FLOAT);
    ASSERT_FALSE(dmRig::IsAnimating(m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance, layer));
    ASSERT_EQ((dmRig::HAnimationLayer)0, dmRig::FindAnimationLayer(m_Instance, dmHashString64("layer")));
    ASSERT_EQ(dmRig::RESULT_ERROR, dmRig::SetCursor(m_Instance, layer, 0, true));
    ASSERT_EQ(dmRig::RESULT_ERROR, dmRig::SetPlaybackRate(m_Instance, layer, 1));
    dmRig::ReleaseAnimationLayer(layer);
}

// Verifies an empty bone list selects the entire skeleton, matching an omitted list.
TEST_F(AnimationLayerTest, EmptyBonesSelectAll)
{
    dmRig::HAnimationLayer layer = Layer("all", 1, 1, 0, 0);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0));
    for (uint32_t i = 0; i < dmRig::GetPose(m_Instance)->Size(); ++i)
    {
        ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[i].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    }
    dmRig::ReleaseAnimationLayer(layer);
}

// Verifies validation reports the offending bone/layer and leaves existing playback unchanged.
TEST_F(AnimationLayerTest, ValidationIsAtomic)
{
    dmRig::HAnimationLayer layer = Layer("layer", 1, 1);
    dmRig::HAnimationLayer same_name = Layer("layer", 2, 1);
    dmRig::HAnimationLayer same_order = Layer("other", 1, 1);
    dmhash_t missing = 99;
    dmRig::HAnimationLayer invalid = Layer("missing", 3, 1, &missing, 1);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    dmRig::AnimationLayerError error;
    ASSERT_EQ(dmRig::RESULT_LAYER_CONFLICT, dmRig::PlayAnimation(m_Instance, same_name, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, &error));
    ASSERT_EQ(dmHashString64("layer"), error.m_ConflictingName);
    ASSERT_EQ(1, error.m_ConflictingOrder);
    ASSERT_EQ(2, error.m_Order);
    ASSERT_EQ(dmRig::RESULT_LAYER_CONFLICT, dmRig::PlayAnimation(m_Instance, same_order, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, &error));
    ASSERT_EQ(dmHashString64("layer"), error.m_ConflictingName);
    ASSERT_EQ(1, error.m_ConflictingOrder);
    ASSERT_EQ(1, error.m_Order);
    ASSERT_EQ(dmRig::RESULT_BONE_NOT_FOUND, dmRig::PlayAnimation(m_Instance, invalid, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, &error));
    ASSERT_EQ(missing, error.m_Bone);
    m_Instance->m_Skeleton = 0;
    dmRig::Result no_skeleton = dmRig::PlayAnimation(m_Instance, layer, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, &error);
    m_Instance->m_Skeleton = m_Skeleton;
    ASSERT_EQ(dmRig::RESULT_NO_SKELETON, no_skeleton);
    ASSERT_EQ(dmRig::RESULT_ANIM_NOT_FOUND, dmRig::PlayAnimation(m_Instance, layer, 99, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(10, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(1u, m_Instance->m_Layers.Size());
    dmRig::ReleaseAnimationLayer(layer);
    dmRig::ReleaseAnimationLayer(same_name);
    dmRig::ReleaseAnimationLayer(same_order);
    dmRig::ReleaseAnimationLayer(invalid);
}

struct LayerCompletionContext
{
    dmRig::HRigInstance m_Instance;
    dmRig::HAnimationLayer m_Replacement;
    uint32_t m_BaseCount;
    uint32_t m_LayerCount;
};

struct LayerTransitionContext
{
    dmRig::HRigInstance m_Instance;
    uint32_t m_Completions;
};

static void BlendAfterCompletion(dmRig::RigEventType type, void* data, void* user_data1, void* user_data2)
{
    if (type != dmRig::RIG_EVENT_TYPE_COMPLETED)
    {
        return;
    }
    LayerTransitionContext* context = (LayerTransitionContext*)user_data1;
    dmRig::RigCompletedEventData* event = (dmRig::RigCompletedEventData*)data;
    ++context->m_Completions;
    dmRig::PlayAnimation(context->m_Instance, event->m_Layer, 3, dmRig::PLAYBACK_LOOP_FORWARD, 1.0f, 0, 1, 0);
}

// Verifies a completion callback can crossfade to idle without hiding the completed frame's skinning matrices.
TEST_F(AnimationLayerTest, CompletionBlendPreservesSkinningPose)
{
    dmRig::HAnimationLayer layer = Layer("shooting", 1, 1);
    LayerTransitionContext completion = { m_Instance, 0 };
    dmRig::SetEventCallback(m_Instance, BlendAfterCompletion, &completion, 0);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 2, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1, 0));
    ASSERT_NE(dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY, dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 2.0f));
    ASSERT_EQ(1u, completion.m_Completions);
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
    ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    const Matrix4* matrices;
    uint32_t count;
    dmRig::GetPoseMatrixCacheData(m_Context, &matrices, &count);
    ASSERT_EQ(6u, count);
    ASSERT_NEAR(20, matrices[0].getTranslation().getX(), RIG_EPSILON_FLOAT);

    dmRig::ResetPoseMatrixCache(m_Context);
    ASSERT_FALSE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
    ASSERT_NE(dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY, dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
    ASSERT_NEAR(25, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
    ASSERT_NEAR(30, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(1u, completion.m_Completions);
    dmRig::ReleaseAnimationLayer(layer);
}

// Verifies replacing base playback or adding a layer after rig update keeps the evaluated pose visible until the next update.
TEST_F(AnimationLayerTest, PlayAfterUpdatePreservesSkinningPose)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_NE(dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY, dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
    ASSERT_NEAR(10, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::HAnimationLayer layer = Layer("upper_body", 1, 0.5f);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 3, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
    ASSERT_NEAR(10, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
    ASSERT_NEAR(25, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::ReleaseAnimationLayer(layer);
}

static void LayerCompletion(dmRig::RigEventType type, void* data, void* user_data1, void* user_data2)
{
    if (type != dmRig::RIG_EVENT_TYPE_COMPLETED)
    {
        return;
    }
    LayerCompletionContext* context = (LayerCompletionContext*)user_data1;
    dmRig::RigCompletedEventData* event = (dmRig::RigCompletedEventData*)data;
    if (event->m_Layer)
    {
        ++context->m_LayerCount;
    }
    else
    {
        ++context->m_BaseCount;
        dmRig::PlayAnimation(context->m_Instance, context->m_Replacement, 3, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1, 0);
    }
}

// Verifies callbacks are deferred, stale completions are discarded, and zero-weight/empty masks still complete.
TEST_F(AnimationLayerTest, ReentrantCompletion)
{
    dmRig::HAnimationLayer layer = Layer("replace", 1, 1);
    dmRig::HAnimationLayer empty = Layer("empty", 2, 0);
    LayerCompletionContext completion = { m_Instance, layer, 0, 0 };
    dmRig::SetEventCallback(m_Instance, LayerCompletion, &completion, 0);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 1, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 2, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, empty, 2, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 2));
    ASSERT_EQ(1u, completion.m_BaseCount);
    ASSERT_EQ(1u, completion.m_LayerCount); // Only the empty layer; the replaced completion is stale.
    ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 2));
    ASSERT_EQ(2u, completion.m_LayerCount);
    ASSERT_NEAR(30, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 2));
    ASSERT_EQ(2u, completion.m_LayerCount);
    dmRig::ReleaseAnimationLayer(layer);
    dmRig::ReleaseAnimationLayer(empty);
}

// Verifies a shared definition resolves each rig's bone indices and survives release by the caller and another rig.
TEST_F(AnimationLayerTest, SharedDefinitionLifetimeAndSkeletonMapping)
{
    dmHashTable64<uint32_t> other_indices;
    other_indices.SetCapacity(4, 6);
    for (uint32_t i = 0; i < 6; ++i)
    {
        other_indices.Put(i, i == 1 ? 3 : i == 3 ? 1 : i);
    }
    dmRig::InstanceCreateParams params = {};
    params.m_BindPose = &m_BindPose;
    params.m_BoneIndices = &other_indices;
    params.m_Skeleton = m_Skeleton;
    params.m_MeshSet = m_MeshSet;
    params.m_AnimationSet = m_AnimationSet;
    params.m_ModelId = dmHashString64("test");
    params.m_DefaultAnimation = dmHashString64("");
    dmRig::HRigInstance other;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(m_Context, params, &other));
    dmhash_t bone = 3;
    dmRig::HAnimationLayer layer = Layer("shared", 1, 1, &bone, 1);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 1, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(other, layer, 2, dmRig::PLAYBACK_ONCE_BACKWARD, 0, 0.25f, 0.5f, 0));
    dmRig::ReleaseAnimationLayer(layer);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(10, (*dmRig::GetPose(m_Instance))[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1, (*dmRig::GetPose(m_Instance))[1].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(20, (*dmRig::GetPose(other))[1].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0, (*dmRig::GetPose(other))[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(2u, layer->m_RefCount);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(m_Context, other));
    ASSERT_EQ(1u, layer->m_RefCount);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1));
    ASSERT_NEAR(10, (*dmRig::GetPose(m_Instance))[3].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance));
}

// Verifies cancellation recomposes held poses in order and restores the base after the last layer is removed.
TEST_F(AnimationLayerTest, CancelHeldLayers)
{
    dmRig::HAnimationLayer lower = Layer("lower", 1, 0.5f);
    dmRig::HAnimationLayer middle = Layer("middle", 2, 0.5f);
    dmRig::HAnimationLayer upper = Layer("upper", 3, 0.5f);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 1, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, lower, 2, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, middle, 3, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, upper, 4, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1, 0));
    ASSERT_NE(dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY, dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 2));
    ASSERT_FALSE(dmRig::IsAnimating(m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance, lower));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0));
    ASSERT_NEAR(30, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance, middle));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance, upper));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance, upper));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0));
    ASSERT_NEAR(10, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    const Matrix4* matrices;
    uint32_t count;
    dmRig::GetPoseMatrixCacheData(m_Context, &matrices, &count);
    ASSERT_NEAR(10, matrices[0].getTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::ReleaseAnimationLayer(lower);
    dmRig::ReleaseAnimationLayer(middle);
    dmRig::ReleaseAnimationLayer(upper);
}

// Verifies immediate reuse after cancelling the last layer preserves the original base pose and playback cursor.
TEST_F(AnimationLayerTest, CancelAndReplayBeforeUpdate)
{
    dmRig::HAnimationLayer layer = Layer("overlay", 1, 0.5f);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 2, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    float cursor = dmRig::GetCursor(m_Instance, true);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance, layer));
    ASSERT_NEAR(cursor, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 3, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0));
    ASSERT_NEAR(20, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::ReleaseAnimationLayer(layer);
}

static void CancelLayerOnCompletion(dmRig::RigEventType type, void* data, void* user_data1, void* user_data2)
{
    if (type != dmRig::RIG_EVENT_TYPE_COMPLETED)
    {
        return;
    }
    LayerCompletionContext* context = (LayerCompletionContext*)user_data1;
    dmRig::RigCompletedEventData* event = (dmRig::RigCompletedEventData*)data;
    if (event->m_Layer)
    {
        ++context->m_LayerCount;
    }
    else
    {
        ++context->m_BaseCount;
        dmRig::CancelAnimation(context->m_Instance, context->m_Replacement);
    }
}

// Verifies targeted cancellation from a callback discards a queued layer completion and recomposes the held base.
TEST_F(AnimationLayerTest, CancelQueuedCompletion)
{
    dmRig::HAnimationLayer layer = Layer("overlay", 1, 1);
    LayerCompletionContext completion = { m_Instance, layer, 0, 0 };
    dmRig::SetEventCallback(m_Instance, CancelLayerOnCompletion, &completion, 0);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, 1, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, layer, 2, dmRig::PLAYBACK_ONCE_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 2));
    ASSERT_EQ(1u, completion.m_BaseCount);
    ASSERT_EQ(0u, completion.m_LayerCount);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0));
    ASSERT_NEAR(10, (*dmRig::GetPose(m_Instance))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    dmRig::ReleaseAnimationLayer(layer);
}

TEST_F(RigContextTest, InstanceCreation)
{
    dmRig::HRigInstance instance = 0x0;

    // Dummy data
    dmArray<dmRig::RigBone> bind_pose;
    dmRig::InstanceCreateParams create_params = {0};
    create_params.m_BindPose     = &bind_pose;
    create_params.m_Skeleton     = new dmRigDDF::Skeleton();
    create_params.m_MeshSet      = new dmRigDDF::MeshSet();
    create_params.m_AnimationSet = new dmRigDDF::AnimationSet();

    create_params.m_ModelId          = dmHashString64((const char*)"dummy");
    create_params.m_DefaultAnimation = dmHashString64((const char*)"");

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(m_Context, create_params, &instance));
    ASSERT_NE((dmRig::HRigInstance)0x0, instance);

    delete create_params.m_Skeleton;
    delete create_params.m_MeshSet;
    delete create_params.m_AnimationSet;

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(m_Context, instance));
}

TEST_F(RigContextTest, InvalidInstanceCreation)
{
    dmRig::HRigInstance instance0 = 0x0;
    dmRig::HRigInstance instance1 = 0x0;
    dmRig::HRigInstance instance2 = 0x0;
    dmArray<dmRig::RigBone> bind_pose;

    dmRig::InstanceCreateParams create_params = {0};
    create_params.m_BindPose     = &bind_pose;
    create_params.m_Skeleton     = new dmRigDDF::Skeleton();
    create_params.m_MeshSet      = new dmRigDDF::MeshSet();
    create_params.m_AnimationSet = new dmRigDDF::AnimationSet();
    create_params.m_ModelId            = dmHashString64((const char*)"dummy");
    create_params.m_DefaultAnimation = dmHashString64((const char*)"");

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(m_Context, create_params, &instance0));
    ASSERT_NE((dmRig::HRigInstance)0x0, instance0);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(m_Context, create_params, &instance1));
    ASSERT_NE((dmRig::HRigInstance)0x0, instance1);

    ASSERT_EQ(dmRig::RESULT_ERROR_BUFFER_FULL, dmRig::InstanceCreate(m_Context, create_params, &instance2));
    ASSERT_EQ((dmRig::HRigInstance)0x0, instance2);

    delete create_params.m_Skeleton;
    delete create_params.m_MeshSet;
    delete create_params.m_AnimationSet;

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(m_Context, instance0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(m_Context, instance1));
    ASSERT_EQ(dmRig::RESULT_ERROR, dmRig::InstanceDestroy(m_Context, instance2));
}

TEST_F(RigContextTest, UpdateEmptyContext)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0/60.0));
}

TEST_F(RigInstanceTest, PlayInvalidAnimation)
{
    dmhash_t invalid_anim_id = dmHashString64("invalid");
    dmhash_t empty_id = dmHashString64("");

    // Default animation does not exist
    ASSERT_EQ(dmRig::RESULT_ANIM_NOT_FOUND, dmRig::PlayAnimation(m_Instance, invalid_anim_id, dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));
    ASSERT_NE(invalid_anim_id, dmRig::GetAnimation(m_Instance));
    ASSERT_EQ(empty_id, dmRig::GetAnimation(m_Instance));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0/60.0));
}

TEST_F(RigInstanceTest, PlayValidAnimation)
{
    dmhash_t valid_anim_id = dmHashString64("valid");

    // Default animation does not exist
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, valid_anim_id, dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));
    ASSERT_EQ(valid_anim_id, dmRig::GetAnimation(m_Instance));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0/60.0));
}

// TEST_F(RigInstanceTest, MaxBoneCount)
// {
//     // Call GenerateVertedData to setup m_ScratchInfluenceMatrixBuffer
//     ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0/60.0));
//     dmRig::RigModelVertex data[4];
//     dmRig::RigModelVertex* data_end = data + 4;
//     ASSERT_EQ(data_end, dmRig::GenerateVertexData(m_Context, m_Instance, m_FirstMesh, Matrix4::identity(), data));

//     // m_ScratchInfluenceMatrixBuffer should be able to contain the instance max bone count, which is the max of the used skeleton and meshset
//     // MaxBoneCount is set to BoneCount + 1 for testing.
//     ASSERT_EQ(m_Context->m_ScratchInfluenceMatrixBuffer.Size(), dmRig::GetMaxBoneCount(m_Instance));
//     ASSERT_EQ(m_Context->m_ScratchInfluenceMatrixBuffer.Size(), dmRig::GetBoneCount(m_Instance) + 1);

//     // Setting the m_ScratchInfluenceMatrixBuffer to zero ensures it have to be resized to max bone count
//     m_Context->m_ScratchInfluenceMatrixBuffer.SetCapacity(0);
//     // If this isn't done correctly, it'll assert out of bounds
//     ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0/60.0));
// }


TEST_F(RigInstanceTest, PoseNoAnim)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0/60.0));

    dmArray<dmRig::BonePose>& pose = *dmRig::GetPose(m_Instance);

    // should be skeleton matrices
    ASSERT_EQ(Vector3(0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Vector3(1.0f, 0.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Quat::identity(), pose[1].m_World.GetRotation());

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0/60.0));

    ASSERT_EQ(Vector3(0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Vector3(1.0f, 0.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Quat::identity(), pose[1].m_World.GetRotation());
}

TEST_F(RigInstanceTest, PoseAnim)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));

    dmArray<dmRig::BonePose>& pose = *dmRig::GetPose(m_Instance);

    // sample 0 ( the initial skeleton pose ))
    ASSERT_EQ(Vector3(0.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Vector3(1.0f, 0.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[1].m_World.GetRotation());
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    // sample 1
    ASSERT_EQ(Vector3(0.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Vector3(1.0f, 0.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::rotationZ((float)M_PI / 2.0f), pose[1].m_World.GetRotation());

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    // sample 2
    ASSERT_EQ(Vector3(0.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Quat::rotationZ((float)M_PI / 2.0f), pose[0].m_World.GetRotation());
    ASSERT_EQ(Vector3(0.0f, 1.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::rotationZ((float)M_PI / 2.0f), pose[1].m_World.GetRotation());

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    // sample 0 (looped)
    ASSERT_EQ(Vector3(0.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Vector3(1.0f, 0.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[1].m_World.GetRotation());
}

TEST_F(RigInstanceTest, PoseAnimOnceHoldsLastFrame)
{
    ASSERT_NE(dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY, dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance));
    ASSERT_FALSE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_ONCE_FORWARD, 0.0f, 0.0f, 1.0f));

    dmArray<dmRig::BonePose>& pose = *dmRig::GetPose(m_Instance);

    // sample 0 ( the initial skeleton pose ))
    ASSERT_EQ(Vector3(0.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Vector3(1.0f, 0.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[1].m_World.GetRotation());
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    // sample 1
    ASSERT_EQ(Vector3(0.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Vector3(1.0f, 0.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::rotationZ((float)M_PI / 2.0f), pose[1].m_World.GetRotation());
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    // sample 2
    ASSERT_EQ(Vector3(0.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Quat::rotationZ((float)M_PI / 2.0f), pose[0].m_World.GetRotation());
    ASSERT_EQ(Vector3(0.0f, 1.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::rotationZ((float)M_PI / 2.0f), pose[1].m_World.GetRotation());
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    // sample 3 (same as sample 2, ie end of animation)
    ASSERT_EQ(Vector3(0.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Quat::rotationZ((float)M_PI / 2.0f), pose[0].m_World.GetRotation());
    ASSERT_EQ(Vector3(0.0f, 1.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::rotationZ((float)M_PI / 2.0f), pose[1].m_World.GetRotation());
    ASSERT_FALSE(dmRig::IsAnimating(m_Instance));
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
}

TEST_F(RigInstanceTest, PoseAnimCancel)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));

    dmArray<dmRig::BonePose>& pose = *dmRig::GetPose(m_Instance);

    // sample 0
    ASSERT_EQ(Vector3(0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Vector3(1.0f, 0.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Quat::identity(), pose[1].m_World.GetRotation());

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    // sample 1 (cancelled, back to start of animation again)
    ASSERT_EQ(Vector3(0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Vector3(1.0f, 0.0f, 0.0f), pose[1].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Quat::identity(), pose[1].m_World.GetRotation());

}

TEST_F(RigInstanceTest, PoseMatrixCacheAnimatedPoseClearedOnCancel)
{
    ASSERT_NE(dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY, dmRig::AcquirePoseMatrixCacheEntry(m_Context, m_Instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(m_Instance));
    ASSERT_FALSE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_FALSE(dmRig::HasPoseMatrixCacheAnimatedPose(m_Instance));
}

// Test that blend between two rotation animations that their midway
// value is normalized and between the two rotations.
TEST_F(RigInstanceTest, BlendRotation)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("rot_blend1"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));

    dmArray<dmRig::BonePose>& pose = *dmRig::GetPose(m_Instance);

    const Quat rot_1 = Quat::rotationZ(dmMath::DegToRad(-89.0f));
    const Quat rot_2 = Quat::rotationZ(dmMath::DegToRad(89.0f));
    const Quat rot_midway = Quat::identity();

    // Verify that the rotation is "static" -89 degrees.
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(rot_1, pose[0].m_World.GetRotation());
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(rot_1, pose[0].m_World.GetRotation());

    // Start second animation with 1 second blend
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("rot_blend2"), dmRig::PLAYBACK_LOOP_FORWARD, 1.0f, 0.0f, 1.0f));

    // Verify that the rotation is midway between -89 and 90 degrees on Z (ie identity).
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_EQ(rot_midway, pose[0].m_World.GetRotation());

    // Blend is done, should be "static" at 89 degrees.
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(rot_2, pose[0].m_World.GetRotation());
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(rot_2, pose[0].m_World.GetRotation());
}

TEST_F(RigInstanceTest, GetVertexCount)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(4u, dmRig::GetVertexCount(m_Instance));
}

#define ASSERT_VERT_POS(exp, act)\
    ASSERT_EQ(exp, Vector3(act.pos[0], act.pos[1], act.pos[2]));

#define ASSERT_VERT_NORM(exp, act)\
    ASSERT_EQ(exp, Vector3(act.normal[0], act.normal[1], act.normal[2]));

#define ASSERT_VERT_UV(exp_u, exp_v, act_u, act_v)\
    ASSERT_NEAR(exp_u, act_u, RIG_EPSILON_FLOAT);\
    ASSERT_NEAR(exp_v, act_v, RIG_EPSILON_FLOAT);\


TEST_F(RigInstanceTest, GenerateNormalData)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));
    dmRig::RigModelVertex data[4];
    dmRig::RigModelVertex* data_end = data + 4;

    Vector3 n_up(0.0f, 1.0f, 0.0f);
    Vector3 n_down(0.0f, -1.0f, 0.0f);
    Vector3 n_neg_left(-1.0f, 0.0f, 0.0f);

    // sample 0
    ASSERT_EQ(data_end, dmRig::GenerateVertexData(m_Context, m_Instance, m_FirstMesh, Matrix4::identity(), data));
    ASSERT_VERT_NORM(n_up, data[0]); // v0
    ASSERT_VERT_NORM(n_up, data[1]); // v1
    ASSERT_VERT_NORM(n_neg_left, data[2]); // v2

    // sample 1
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(data_end, dmRig::GenerateVertexData(m_Context, m_Instance, m_FirstMesh, Matrix4::identity(), data));
    ASSERT_VERT_NORM(n_up,        data[0]); // v0
    ASSERT_VERT_NORM(n_neg_left, data[1]); // v1
    ASSERT_VERT_NORM(n_neg_left, data[2]); // v2

    // sample 2
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(data_end, dmRig::GenerateVertexData(m_Context, m_Instance, m_FirstMesh, Matrix4::identity(), data));
    ASSERT_VERT_NORM(n_neg_left, data[0]); // v0
    ASSERT_VERT_NORM(n_neg_left, data[1]); // v1
    ASSERT_VERT_NORM(n_down, data[2]); // v2
}

TEST_F(RigInstanceTest, SetModel)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetModel(m_Instance, dmHashString64("test")));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.0f));
    ASSERT_EQ(4u, GetVertexCount(m_Instance));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetModel(m_Instance, dmHashString64("test2")));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.0f));
    ASSERT_EQ(8u, GetVertexCount(m_Instance));
}

TEST_F(RigInstanceTest, GenerateTexcoordData)
{
    // ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetModel(m_Instance, dmHashString64("secondary_skin")));
    // ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("mesh_colors"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));
    dmRig::RigModelVertex data[4];
    dmRig::RigModelVertex* data_end = data + 4;

    // Trigger update which will recalculate mesh properties
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.0f));

    // sample 0
    ASSERT_EQ(data_end, dmRig::GenerateVertexData(m_Context, m_Instance, m_FirstMesh, Matrix4::identity(), data));
    ASSERT_VERT_UV(-1.0f, 2.0f, data[0].uv0[0], data[0].uv0[1]);
}

// Test to verify that two rigs does not interfere with each others pose information,
// by comparing their generated vertex data. This verifies fix DEF-2838.
TEST_F(RigInstanceTest, MultipleRigInfluences)
{
    // We need to setup a separate rig instance than m_Instance, but without any animation set.
    dmRig::HRigInstance second_instance = 0x0;

    dmRigDDF::Skeleton* skeleton     = new dmRigDDF::Skeleton();
    dmRigDDF::MeshSet* mesh_set      = new dmRigDDF::MeshSet();
    dmRigDDF::AnimationSet* animation_set = new dmRigDDF::AnimationSet();

    dmArray<dmRig::RigBone> bind_pose;
    dmHashTable64<uint32_t> bone_indices;
    SetUpSimpleRig(bind_pose, bone_indices, skeleton, mesh_set, animation_set);

    // Second rig instance data
    dmRig::InstanceCreateParams create_params = {0};
    create_params.m_BindPose         = &bind_pose;
    create_params.m_BoneIndices      = &bone_indices;
    create_params.m_Skeleton         = skeleton;
    create_params.m_MeshSet          = mesh_set;
    create_params.m_ModelId          = dmHashString64((const char*)"test");
    create_params.m_DefaultAnimation = 0x0;

    // We deliberately set the animation set to NULL and the size of pose-to-influence array to 0.
    // This mimics as if there was no animation resource set for a model component.
    create_params.m_AnimationSet       = 0x0;

    if (dmRig::RESULT_OK != dmRig::InstanceCreate(m_Context, create_params, &second_instance)) {
        dmLogError("Could not create rig instance!");
    }

    // Play animation on first rig instance.
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));

    dmRig::RigModelVertex data[4];
    dmRig::RigModelVertex* data_end = data + 4;

    // Comparison values
    Vector3 n_up(0.0f, 1.0f, 0.0f);
    Vector3 n_down(0.0f, -1.0f, 0.0f);
    Vector3 n_neg_left(-1.0f, 0.0f, 0.0f);

    // sample 0 - Both rigs are in their bind pose.
    ASSERT_EQ(data_end, dmRig::GenerateVertexData(m_Context, m_Instance, m_FirstMesh, Matrix4::identity(), data));
    ASSERT_VERT_NORM(n_up, data[0]);
    ASSERT_VERT_NORM(n_up, data[1]);
    ASSERT_VERT_NORM(n_neg_left, data[2]);
    ASSERT_EQ(data_end, dmRig::GenerateVertexData(m_Context, second_instance, m_FirstMesh, Matrix4::identity(), data));
    ASSERT_VERT_NORM(n_up, data[0]);
    ASSERT_VERT_NORM(n_up, data[1]);
    ASSERT_VERT_NORM(n_neg_left, data[2]);

    // sample 1 - First rig instance should be animating, while the second one should still be in its bind pose.
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(data_end, dmRig::GenerateVertexData(m_Context, m_Instance, m_FirstMesh, Matrix4::identity(), data));
    ASSERT_VERT_NORM(n_up,       data[0]); // v0
    ASSERT_VERT_NORM(n_neg_left, data[1]); // v1
    ASSERT_VERT_NORM(n_neg_left, data[2]); // v2
    ASSERT_EQ(data_end, dmRig::GenerateVertexData(m_Context, second_instance, m_FirstMesh, Matrix4::identity(), data));
    ASSERT_VERT_NORM(n_up,       data[0]); // v0
    ASSERT_VERT_NORM(n_up,       data[1]); // v1
    ASSERT_VERT_NORM(n_neg_left, data[2]); // v2

    // Cleanup after second rig instance
    if (dmRig::RESULT_OK != dmRig::InstanceDestroy(m_Context, second_instance)) {
        dmLogError("Could not delete second rig instance!");
    }
    DeleteRigData(mesh_set, skeleton, animation_set);
}

TEST_F(RigInstanceTest, CursorNoAnim)
{

    // no anim
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);

    // no anim + set cursor
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 100.0f, false));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);

}

TEST_F(RigInstanceTest, CursorGet)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));

    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_NEAR(2.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.0f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    // "half a sample"
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_NEAR(2.5f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.5f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    // animation restarted/looped
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

}

TEST_F(RigInstanceTest, CursorSet)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));

    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 0.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 0.5f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 0.0f, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 1.0f, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(3.0f * 1.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 0.5f, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(3.0f * 0.5f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_NEAR(2.5f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.5f / 3.0f, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
}

TEST_F(RigInstanceTest, CursorSetOutside)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 4.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, -4.0f, false), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, 4.0f / 3.0f, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(1.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);

    ASSERT_NEAR(dmRig::RESULT_OK, dmRig::SetCursor(m_Instance, -4.0f / 3.0f, true), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(2.0f, dmRig::GetCursor(m_Instance, false), RIG_EPSILON_FLOAT);
}

TEST_F(RigInstanceTest, CursorOffset)
{
    float offset = 0.5f;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, offset, 1.0f));

    ASSERT_NEAR(offset, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
}

TEST_F(RigInstanceTest, CursorOffsetOutside)
{
    float offset = 1.3f;
    float offset_normalized = 0.3;

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, offset, 1.0f));

    ASSERT_NEAR(offset_normalized, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);

    offset = -0.3;
    offset_normalized = 0.7f;

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, offset, 1.0f));

    ASSERT_NEAR(offset_normalized, dmRig::GetCursor(m_Instance, true), RIG_EPSILON_FLOAT);
}

TEST_F(RigInstanceTest, PlaybackRateNoAnim)
{
    float default_playback_rate = 1.0f;
    // no anim
    ASSERT_NEAR(default_playback_rate, dmRig::GetPlaybackRate(m_Instance), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_NEAR(default_playback_rate, dmRig::GetPlaybackRate(m_Instance), RIG_EPSILON_FLOAT);

    // no anim + set playback rate
    float playback_rate = 2.0f;
    ASSERT_NEAR(default_playback_rate, dmRig::GetPlaybackRate(m_Instance), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetPlaybackRate(m_Instance, playback_rate));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_NEAR(default_playback_rate, dmRig::GetPlaybackRate(m_Instance), RIG_EPSILON_FLOAT);
}

TEST_F(RigInstanceTest, PlaybackRateGet)
{
    float default_playback_rate = 1.0f;
    float double_playback_rate = 2.0f;
    float negative_playback_rate = -1.0f;

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, default_playback_rate));
    ASSERT_NEAR(default_playback_rate, dmRig::GetPlaybackRate(m_Instance), RIG_EPSILON_FLOAT);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, double_playback_rate));
    ASSERT_NEAR(double_playback_rate, dmRig::GetPlaybackRate(m_Instance), RIG_EPSILON_FLOAT);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, negative_playback_rate));
    ASSERT_NEAR(0.0f, dmRig::GetPlaybackRate(m_Instance), RIG_EPSILON_FLOAT);
}

TEST_F(RigInstanceTest, PlaybackRateSet)
{
    float default_playback_rate = 1.0f;
    float zero_playback_rate = 0.0f;
    float double_playback_rate = 2.0f;
    float negative_playback_rate = -1.0f;

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, default_playback_rate));

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetPlaybackRate(m_Instance, zero_playback_rate));
    ASSERT_NEAR(zero_playback_rate, dmRig::GetPlaybackRate(m_Instance), RIG_EPSILON_FLOAT);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetPlaybackRate(m_Instance, double_playback_rate));
    ASSERT_NEAR(double_playback_rate, dmRig::GetPlaybackRate(m_Instance), RIG_EPSILON_FLOAT);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetPlaybackRate(m_Instance, negative_playback_rate));
    ASSERT_NEAR(0.0f, dmRig::GetPlaybackRate(m_Instance), RIG_EPSILON_FLOAT);
}
/*
TEST_F(RigInstanceTest, InvalidIKTarget)
{
    // Getting invalid ik constraint
    ASSERT_EQ((dmRig::IKTarget*)0x0, dmRig::GetIKTarget(m_Instance, dmHashString64("invalid_ik_name")));
}

static Vector3 UpdateIKPositionCallback(dmRig::IKTarget* ik_target)
{
    return (Vector3)ik_target->m_Position;
}

TEST_F(RigInstanceTest, IKTarget)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("ik"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));


    dmRig::IKTarget* target = dmRig::GetIKTarget(m_Instance, dmHashString64("test_ik"));
    ASSERT_NE((dmRig::IKTarget*)0x0, target);
    target->m_Callback = UpdateIKPositionCallback;
    target->m_Mix = 1.0f;
    target->m_Position = Vector3(0.0f, 100.0f, 0.0f);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    dmArray<dmRig::BonePose>& pose = *dmRig::GetPose(m_Instance);

    ASSERT_EQ(Vector3(0.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Vector3(0.0f, 1.0f, 0.0f), pose[3].m_World.GetTranslation());
    ASSERT_EQ(Vector3(0.0f, 1.0f, 0.0f), pose[4].m_World.GetTranslation());
    ASSERT_EQ(Vector3(0.0f, 1.0f, 0.0f), pose[5].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Quat::identity(), pose[4].m_World.GetRotation());
    ASSERT_EQ(Quat::identity(), pose[5].m_World.GetRotation());

    target->m_Position.setX(100.0f);
    target->m_Position.setY(1.0f);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.0f));

    ASSERT_EQ(Vector3(0.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Vector3(0.0f, 1.0f, 0.0f), pose[3].m_World.GetTranslation());
    ASSERT_EQ(Vector3(0.0f, 1.0f, 0.0f), pose[4].m_World.GetTranslation());
    ASSERT_EQ(Vector3(0.0f, 1.0f, 0.0f), pose[5].m_World.GetTranslation());
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Quat::rotationZ(-(float)M_PI / 2.0f), pose[4].m_World.GetRotation());
    ASSERT_EQ(Quat::identity(), pose[5].m_World.GetRotation());

    target->m_Position.setX(0.0f);
    target->m_Position.setY(-100.0f);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.0f));
    ASSERT_EQ(Quat::identity(), pose[0].m_World.GetRotation());
    ASSERT_EQ(Quat::rotationZ(-(float)M_PI), pose[4].m_World.GetRotation());
    ASSERT_EQ(Quat::identity(), pose[5].m_World.GetRotation());
}
*/


TEST_F(RigInstanceTest, BoneTranslationRotation)
{
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(m_Instance, dmHashString64("trans_rot"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    dmArray<dmRig::BonePose>& pose = *dmRig::GetPose(m_Instance);

    ASSERT_EQ(Vector3(10.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());
    ASSERT_EQ(Quat::rotationZ((float)M_PI / 2.0f), pose[0].m_World.GetRotation());
}

// DEF-3121 - Starting new animation from inside a "animation completed callback" would previously
// use the wrong animation for one frame.
// In the test we register a "completion callback", play one animation forward once, then play another
// animation once the callback is triggered. We test that the root bone is on the expected position
// after each animation.
static void DEF3121_EventCallback(dmRig::RigEventType event_type, void* event_data, void* user_data1, void* user_data2)
{
    ASSERT_EQ(dmRig::RIG_EVENT_TYPE_COMPLETED, event_type);
    dmRig::HRigInstance instance = *(dmRig::HRigInstance*)user_data1;
    ASSERT_NE((dmRig::HRigInstance)0x0, instance);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(instance, dmHashString64("trans_rot"), dmRig::PLAYBACK_ONCE_FORWARD, 0.0f, 0.0f, 1.0f));
}

TEST_F(RigContextTest, DEF_3121)
{
    dmRig::HRigInstance instance = 0x0;

    // Setup test data
    dmRigDDF::Skeleton*     skeleton      = new dmRigDDF::Skeleton();
    dmRigDDF::MeshSet*      mesh_set      = new dmRigDDF::MeshSet();
    dmRigDDF::AnimationSet* animation_set = new dmRigDDF::AnimationSet();
    dmArray<dmRig::RigBone> bind_pose;
    dmHashTable64<uint32_t> bone_indices;
    SetUpSimpleRig(bind_pose, bone_indices, skeleton, mesh_set, animation_set);

    // Create rig instance
    dmRig::InstanceCreateParams create_params = {0};
    create_params.m_BindPose         = &bind_pose;
    create_params.m_BoneIndices      = &bone_indices;
    create_params.m_Skeleton         = skeleton;
    create_params.m_MeshSet          = mesh_set;
    create_params.m_ModelId          = dmHashString64((const char*)"test");
    create_params.m_DefaultAnimation = dmHashString64((const char*)"");
    create_params.m_EventCallback    = DEF3121_EventCallback;
    create_params.m_EventCBUserData1 = &instance;
    create_params.m_AnimationSet       = animation_set;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(m_Context, create_params, &instance));

    // Play initial animation
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(instance, dmHashString64("valid"), dmRig::PLAYBACK_ONCE_FORWARD, 0.0f, 0.0f, 1.0f));

    // "valid" animation should start with root at origin
    dmArray<dmRig::BonePose>& pose = *dmRig::GetPose(instance);
    ASSERT_EQ(Vector3(0.0f), pose[0].m_World.GetTranslation());

    // Update rig instance, make sure we finish the animation which should trigger
    // the complete callback, which also will trigger a new animation, "trans_rot".
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 10.0f));

    // Verify that the position of the root bone is the same as previous frame.
    ASSERT_EQ(Vector3(0.0f), pose[0].m_World.GetTranslation());

    // One more update, this time the new animation should start playing.
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.0f));

    // Verify that the position of the root bone is from the new animation.
    ASSERT_EQ(Vector3(10.0f, 0.0f, 0.0f), pose[0].m_World.GetTranslation());

    // Cleanup
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(m_Context, instance));
    DeleteRigData(mesh_set, skeleton, animation_set);
}

// Reset clears acquired indices and animated poses; an empty reset must still allow reacquisition.
TEST_F(RigContextTest, TestBindPoseCache)
{
    dmRig::HRigInstance instance = 0x0;

    // Setup test data
    dmRigDDF::Skeleton*     skeleton      = new dmRigDDF::Skeleton();
    dmRigDDF::MeshSet*      mesh_set      = new dmRigDDF::MeshSet();
    dmRigDDF::AnimationSet* animation_set = new dmRigDDF::AnimationSet();
    dmArray<dmRig::RigBone> bind_pose;
    dmHashTable64<uint32_t> bone_indices;
    SetUpSimpleRig(bind_pose, bone_indices, skeleton, mesh_set, animation_set);

    // Create rig instance
    dmRig::InstanceCreateParams create_params = {0};
    create_params.m_BindPose         = &bind_pose;
    create_params.m_BoneIndices      = &bone_indices;
    create_params.m_Skeleton         = skeleton;
    create_params.m_MeshSet          = mesh_set;
    create_params.m_ModelId          = dmHashString64("test");
    create_params.m_DefaultAnimation = dmHashString64("valid");
    create_params.m_AnimationSet     = animation_set;

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(m_Context, create_params, &instance));
    const dmRig::PoseMatrixCache* cache = dmRig::GetPoseMatrixCache(m_Context);
    dmRig::HCachePoseMatrixEntry pose_matrix_entry = dmRig::AcquirePoseMatrixCacheEntry(m_Context, instance);
    ASSERT_EQ(bind_pose.Size(), cache->m_TotalPoseCount);

    ASSERT_NE(dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY, pose_matrix_entry);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    ASSERT_EQ(bind_pose.Size(), cache->m_PoseMatrices.Size());

    // If we update the cache again without resetting, we write the same data
    // into the cache again at the same acquired cache position
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(bind_pose.Size(), cache->m_PoseMatrices.Size());

    dmRig::ResetPoseMatrixCache(m_Context);
    ASSERT_EQ(0, cache->m_PoseMatrices.Size());
    ASSERT_EQ(dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY, dmRig::GetPoseMatrixCacheDataOffset(m_Context, instance));
    ASSERT_FALSE(dmRig::HasPoseMatrixCacheAnimatedPose(instance));

    dmRig::ResetPoseMatrixCache(m_Context);
    ASSERT_NE(dmRig::INVALID_POSE_MATRIX_CACHE_ENTRY, dmRig::AcquirePoseMatrixCacheEntry(m_Context, instance));
    ASSERT_EQ(bind_pose.Size(), cache->m_TotalPoseCount);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    ASSERT_EQ(bind_pose.Size(), cache->m_PoseMatrices.Size());
    ASSERT_TRUE(dmRig::HasPoseMatrixCacheAnimatedPose(instance));

    dmRig::InstanceDestroy(m_Context, instance);
    DeleteRigData(mesh_set, skeleton, animation_set);
}

// Mesh with morph targets only (minimal DDF); cleaned up with DeleteRigData(mesh_set, 0, anim_set).
static dmRigDDF::MeshSet* NewMorphMeshSet(uint64_t model_id, uint32_t morph_count)
{
    dmRigDDF::MeshSet* mesh_set = new dmRigDDF::MeshSet();
    mesh_set->m_Models.m_Count = 1;
    mesh_set->m_Models.m_Data = new dmRigDDF::Model[1];
    dmRigDDF::Model& model = mesh_set->m_Models.m_Data[0];
    model.m_Id = model_id;
    model.m_Local.SetIdentity();
    model.m_Meshes.m_Count = 1;
    model.m_Meshes.m_Data = new dmRigDDF::Mesh[1];
    dmRigDDF::Mesh& mesh = model.m_Meshes.m_Data[0];
    memset(&mesh, 0, sizeof(mesh));

    mesh.m_AabbMin = Vector3(-1.0f, -1.0f, -1.0f);
    mesh.m_AabbMax = Vector3(1.0f, 1.0f, 1.0f);
    mesh.m_MorphTargetCount = morph_count;
    mesh.m_MorphBaseWeights.m_Count = morph_count;
    mesh.m_MorphBaseWeights.m_Data = new float[morph_count];
    memset(mesh.m_MorphBaseWeights.m_Data, 0, morph_count * sizeof(float));
    mesh_set->m_MaxBoneCount = 0;
    mesh_set->m_BoneList.m_Count = 0;
    mesh_set->m_BoneList.m_Data = 0;
    return mesh_set;
}

// Mixed skeletal and morph tracks use the source's cursors even when a follower has a private overlay.
TEST_F(AnimationLayerTest, SharedMorphTracks)
{
    dmhash_t id = dmHashString64("face");
    dmRigDDF::MeshSet* mesh = NewMorphMeshSet(id, 1);
    for (uint32_t i = 0; i < 2; ++i)
    {
        dmRigDDF::RigAnimation& anim = m_AnimationSet->m_Animations[i];
        anim.m_MorphWeightTracks.m_Count = 1;
        anim.m_MorphWeightTracks.m_Data = new dmRigDDF::MorphWeightTrack[1]();
        dmRigDDF::MorphWeightTrack& track = anim.m_MorphWeightTracks[0];
        track.m_ModelId = id;
        track.m_MorphCount = 1;
        track.m_Weights.m_Count = 3;
        track.m_Weights.m_Data = new float[3];
        track.m_Weights[0] = 0.0f;
        track.m_Weights[1] = track.m_Weights[2] = i == 0 ? 1.0f : 0.0f;
    }

    dmRig::InstanceCreateParams params = {};
    params.m_BindPose = &m_BindPose;
    params.m_BoneIndices = &m_BoneIndices;
    params.m_Skeleton = m_Skeleton;
    params.m_MeshSet = mesh;
    params.m_ModelId = id;
    params.m_AnimationSet = m_AnimationSet;
    dmRig::HRigInstance follower;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(m_Context, params, &follower));
    dmRig::HRigInstance source = dmRig::NewPoseSource(m_Context, follower, &m_BindPose);
    dmRig::SetPoseSource(follower, source);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.75f));
    uint32_t count = 0;
    const float* weights = dmRig::GetMorphWeights(follower, id, &count);
    ASSERT_EQ(1u, count);
    ASSERT_NEAR(0.75f, weights[0], RIG_EPSILON_FLOAT);
    ASSERT_NEAR(10, (*dmRig::GetPose(follower))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);

    dmRig::HAnimationLayer layer = Layer("upper", 1, 1);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(follower, layer, 3, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1, 0));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, 2, dmRig::PLAYBACK_LOOP_FORWARD, 1, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.25f));
    ASSERT_NEAR(0.75f, weights[0], RIG_EPSILON_FLOAT);
    ASSERT_NEAR(30, (*dmRig::GetPose(follower))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.25f));
    ASSERT_NEAR(0.5f, weights[0], RIG_EPSILON_FLOAT);

    // Cancelling in the middle of a fade holds the same mix for bones and morphs.
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(follower, layer));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::CancelAnimation(source));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.25f));
    ASSERT_FALSE(dmRig::IsAnimating(source));
    ASSERT_NEAR(15, (*dmRig::GetPose(follower))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    EXPECT_NEAR(0.5f, weights[0], RIG_EPSILON_FLOAT);

    // Seeking the cancelled clip replaces the frozen mix without resuming playback.
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetCursor(source, 0.5f, true));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.25f));
    ASSERT_NEAR(20, (*dmRig::GetPose(follower))[0].m_Local.GetTranslation().getX(), RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0, weights[0], RIG_EPSILON_FLOAT);
    ASSERT_FALSE(dmRig::IsAnimating(source));

    // A crossfade from a destroyed channel must use the follower's last sampled weights.
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(source, 1, dmRig::PLAYBACK_LOOP_FORWARD, 0, 0, 1));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.75f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(follower, 2, dmRig::PLAYBACK_LOOP_FORWARD, 1, 0, 1));
    dmRig::DeletePoseSource(m_Context, source);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0));
    EXPECT_NEAR(0.75f, weights[0], RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    EXPECT_NEAR(0.375f, weights[0], RIG_EPSILON_FLOAT);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 0.5f));
    ASSERT_NEAR(0, weights[0], RIG_EPSILON_FLOAT);
    dmRig::ReleaseAnimationLayer(layer);
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(m_Context, follower));
    DeleteRigData(mesh, 0, 0);
}

static dmRigDDF::AnimationSet* NewEmptyAnimationSet()
{
    dmRigDDF::AnimationSet* anim_set = new dmRigDDF::AnimationSet();
    anim_set->m_Animations.m_Count = 0;
    anim_set->m_Animations.m_Data = 0;
    return anim_set;
}

static dmRig::HRigInstance CreateMorphOnlyRigInstance(dmRig::HRigContext ctx, dmRigDDF::MeshSet* mesh_set, dmRigDDF::AnimationSet* anim_set, uint64_t model_id)
{
    dmArray<dmRig::RigBone> bind_pose;
    dmHashTable64<uint32_t> bone_indices;
    bone_indices.SetCapacity(1, 1);
    dmRig::InstanceCreateParams ip = {};
    ip.m_BindPose = &bind_pose;
    ip.m_BoneIndices = &bone_indices;
    ip.m_Skeleton = 0;
    ip.m_MeshSet = mesh_set;
    ip.m_AnimationSet = anim_set;
    ip.m_ModelId = model_id;
    dmRig::HRigInstance inst = 0;
    if (dmRig::InstanceCreate(ctx, ip, &inst) != dmRig::RESULT_OK)
        return 0;
    return inst;
}

static void CountPoseUpdate(void* user_data, void*)
{
    ++*(uint32_t*)user_data;
}

// Bone-only and animated rigs must resume pose callbacks when added to a static
// context. Destroying and recreating them must preserve the context's update accounting.
TEST_F(RigContextTest, StaticContextResumesPoseUpdates)
{
    const uint64_t model_id = dmHashString64("test");
    dmRigDDF::MeshSet* static_mesh = NewMorphMeshSet(model_id, 0);
    dmRigDDF::AnimationSet* empty_animations = NewEmptyAnimationSet();
    dmRigDDF::Skeleton empty_skeleton = {};
    dmArray<dmRig::RigBone> empty_bind_pose;
    dmHashTable64<uint32_t> empty_bone_indices;
    dmRig::InstanceCreateParams create = {};
    create.m_ModelId = model_id;
    create.m_MeshSet = static_mesh;
    create.m_Skeleton = &empty_skeleton;
    create.m_AnimationSet = empty_animations;
    create.m_BindPose = &empty_bind_pose;
    create.m_BoneIndices = &empty_bone_indices;
    dmRig::HRigInstance static_instance;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(m_Context, create, &static_instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));

    dmRigDDF::Skeleton* skeleton = new dmRigDDF::Skeleton();
    dmRigDDF::MeshSet* mesh_set = new dmRigDDF::MeshSet();
    dmRigDDF::AnimationSet* animations = new dmRigDDF::AnimationSet();
    dmArray<dmRig::RigBone> bind_pose;
    dmHashTable64<uint32_t> bone_indices;
    SetUpSimpleRig(bind_pose, bone_indices, skeleton, mesh_set, animations);
    uint32_t pose_updates = 0;
    create.m_MeshSet = mesh_set;
    create.m_Skeleton = skeleton;
    create.m_BindPose = &bind_pose;
    create.m_BoneIndices = &bone_indices;
    create.m_PoseCallback = CountPoseUpdate;
    create.m_PoseCBUserData1 = &pose_updates;
    for (uint32_t animated = 0; animated < 2; ++animated)
    {
        create.m_AnimationSet = animated ? animations : empty_animations;
        for (uint32_t repeat = 0; repeat < 2; ++repeat)
        {
            pose_updates = 0;
            dmRig::HRigInstance instance;
            ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(m_Context, create, &instance));
            if (animated)
                ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(instance, dmHashString64("valid"), dmRig::PLAYBACK_LOOP_FORWARD, 0.0f, 0.0f, 1.0f));
            ASSERT_EQ(dmRig::RESULT_UPDATED_POSE, dmRig::Update(m_Context, 1.0f));
            ASSERT_EQ(1u, pose_updates);
            ASSERT_EQ(bind_pose.Size(), dmRig::GetPose(instance)->Size());
            if (animated)
            {
                ASSERT_NEAR(1.0f, dmRig::GetCursor(instance, false), RIG_EPSILON_FLOAT);
                ASSERT_EQ(Quat::rotationZ((float)M_PI / 2.0f), (*dmRig::GetPose(instance))[1].m_World.GetRotation());
            }
            ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(m_Context, instance));
            ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
            ASSERT_EQ(1u, pose_updates);
        }
    }
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(m_Context, static_instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(m_Context, 1.0f));
    DeleteRigData(mesh_set, skeleton, animations);
    DeleteRigData(static_mesh, 0, empty_animations);
}

// Adding and removing morph rigs must resume updates in a previously static-only context.
TEST(RigMorphWeights, StaticContextResumesUpdates)
{
    dmRig::NewContextParams params = {};
    params.m_MaxRigInstanceCount = 2;
    dmRig::HRigContext context = 0;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::NewContext(params, &context));

    const uint64_t model_id = dmHashString64("static_context");
    dmRigDDF::MeshSet* static_mesh = NewMorphMeshSet(model_id, 0);
    dmRigDDF::MeshSet* morph_mesh = NewMorphMeshSet(model_id, 1);
    dmRigDDF::AnimationSet* animations = NewEmptyAnimationSet();
    dmRigDDF::Skeleton skeleton = {};
    dmArray<dmRig::RigBone> bind_pose;
    dmHashTable64<uint32_t> bone_indices;
    dmRig::InstanceCreateParams create = {};
    create.m_ModelId = model_id;
    create.m_BindPose = &bind_pose;
    create.m_BoneIndices = &bone_indices;
    create.m_Skeleton = &skeleton;
    create.m_MeshSet = static_mesh;
    create.m_AnimationSet = animations;
    dmRig::HRigInstance static_instance = 0;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(context, create, &static_instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(context, 0.0f));

    create.m_MeshSet = morph_mesh;
    for (uint32_t repeat = 0; repeat < 2; ++repeat)
    {
        dmRig::HRigInstance morph_instance = 0;
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceCreate(context, create, &morph_instance));
        const float weight = 0.75f;
        dmRig::SetMorphWeights(morph_instance, model_id, &weight, 1);
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(context, 0.0f));
        uint32_t count = 0;
        const float* weights = dmRig::GetMorphWeights(morph_instance, model_id, &count);
        ASSERT_EQ(1u, count);
        ASSERT_NEAR(0.0f, weights[0], RIG_EPSILON_FLOAT);
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(context, morph_instance));
        ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(context, 0.0f));
    }

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::InstanceDestroy(context, static_instance));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(context, 0.0f));
    DeleteRigData(static_mesh, 0, animations);
    DeleteRigData(morph_mesh, 0, 0);
    dmRig::DeleteContext(context);
}

TEST(RigMorphWeights, SetMorphWeightsWritesBuffer)
{
    dmRig::HRigContext ctx = 0;
    dmRig::NewContextParams cp = {};
    cp.m_MaxRigInstanceCount = 1;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::NewContext(cp, &ctx));

    const uint64_t model_id = dmHashString64("morph_set_test");
    dmRigDDF::MeshSet* mesh_set = NewMorphMeshSet(model_id, 3);
    dmRigDDF::AnimationSet* anim_set = NewEmptyAnimationSet();
    dmRig::HRigInstance inst = CreateMorphOnlyRigInstance(ctx, mesh_set, anim_set, model_id);
    ASSERT_NE((dmRig::HRigInstance)0, inst);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(ctx, 0.0f));

    uint32_t wc = 0;
    const float* w = dmRig::GetMorphWeights(inst, model_id, &wc);
    ASSERT_EQ(3u, wc);
    ASSERT_NEAR(0.0f, w[0], RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, w[1], RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, w[2], RIG_EPSILON_FLOAT);

    float set3[] = { 0.1f, 0.2f, 0.3f };
    dmRig::SetMorphWeights(inst, model_id, set3, 3);
    w = dmRig::GetMorphWeights(inst, model_id, &wc);
    ASSERT_EQ(3u, wc);
    ASSERT_NEAR(0.1f, w[0], RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.2f, w[1], RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.3f, w[2], RIG_EPSILON_FLOAT);

    dmRig::InstanceDestroy(ctx, inst);
    DeleteRigData(mesh_set, 0, anim_set);
    dmRig::DeleteContext(ctx);
}

TEST(RigMorphWeights, SetMorphWeightsPartialFillsRestWithZero)
{
    dmRig::HRigContext ctx = 0;
    dmRig::NewContextParams cp = {};
    cp.m_MaxRigInstanceCount = 1;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::NewContext(cp, &ctx));

    const uint64_t model_id = dmHashString64("morph_partial");
    dmRigDDF::MeshSet* mesh_set = NewMorphMeshSet(model_id, 3);
    dmRigDDF::AnimationSet* anim_set = NewEmptyAnimationSet();
    dmRig::HRigInstance inst = CreateMorphOnlyRigInstance(ctx, mesh_set, anim_set, model_id);
    ASSERT_NE((dmRig::HRigInstance)0, inst);

    float one = 0.55f;
    dmRig::SetMorphWeights(inst, model_id, &one, 1);

    uint32_t wc = 0;
    const float* w = dmRig::GetMorphWeights(inst, model_id, &wc);
    ASSERT_EQ(3u, wc);
    ASSERT_NEAR(0.55f, w[0], RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, w[1], RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.0f, w[2], RIG_EPSILON_FLOAT);

    dmRig::InstanceDestroy(ctx, inst);
    DeleteRigData(mesh_set, 0, anim_set);
    dmRig::DeleteContext(ctx);
}

TEST(RigMorphWeights, SetMorphWeightsTruncatesWhenSourceTooLong)
{
    dmRig::HRigContext ctx = 0;
    dmRig::NewContextParams cp = {};
    cp.m_MaxRigInstanceCount = 1;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::NewContext(cp, &ctx));

    const uint64_t model_id = dmHashString64("morph_trunc");
    dmRigDDF::MeshSet* mesh_set = NewMorphMeshSet(model_id, 2);
    dmRigDDF::AnimationSet* anim_set = NewEmptyAnimationSet();
    dmRig::HRigInstance inst = CreateMorphOnlyRigInstance(ctx, mesh_set, anim_set, model_id);
    ASSERT_NE((dmRig::HRigInstance)0, inst);

    float many[] = { 0.25f, 0.5f, 0.75f, 1.0f };
    dmRig::SetMorphWeights(inst, model_id, many, 4);

    uint32_t wc = 0;
    const float* w = dmRig::GetMorphWeights(inst, model_id, &wc);
    ASSERT_EQ(2u, wc);
    ASSERT_NEAR(0.25f, w[0], RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.5f, w[1], RIG_EPSILON_FLOAT);

    dmRig::InstanceDestroy(ctx, inst);
    DeleteRigData(mesh_set, 0, anim_set);
    dmRig::DeleteContext(ctx);
}

TEST(RigMorphWeights, SetMorphWeightsUnknownModelIgnored)
{
    dmRig::HRigContext ctx = 0;
    dmRig::NewContextParams cp = {};
    cp.m_MaxRigInstanceCount = 1;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::NewContext(cp, &ctx));

    const uint64_t model_id = dmHashString64("morph_known");
    dmRigDDF::MeshSet* mesh_set = NewMorphMeshSet(model_id, 2);
    dmRigDDF::AnimationSet* anim_set = NewEmptyAnimationSet();
    dmRig::HRigInstance inst = CreateMorphOnlyRigInstance(ctx, mesh_set, anim_set, model_id);
    ASSERT_NE((dmRig::HRigInstance)0, inst);

    float setv[] = { 0.4f, 0.6f };
    dmRig::SetMorphWeights(inst, model_id, setv, 2);

    const uint64_t wrong_id = dmHashString64("no_such_model");
    float bad[] = { 9.0f, 9.0f };
    dmRig::SetMorphWeights(inst, wrong_id, bad, 2);

    uint32_t wc = 0;
    const float* w = dmRig::GetMorphWeights(inst, model_id, &wc);
    ASSERT_EQ(2u, wc);
    ASSERT_NEAR(0.4f, w[0], RIG_EPSILON_FLOAT);
    ASSERT_NEAR(0.6f, w[1], RIG_EPSILON_FLOAT);

    dmRig::InstanceDestroy(ctx, inst);
    DeleteRigData(mesh_set, 0, anim_set);
    dmRig::DeleteContext(ctx);
}

TEST(RigMorphWeights, SetMorphWeightsOverriddenByNextUpdate)
{
    dmRig::HRigContext ctx = 0;
    dmRig::NewContextParams cp = {};
    cp.m_MaxRigInstanceCount = 1;
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::NewContext(cp, &ctx));

    dmRigDDF::MeshSet* mesh_set = NewMorphMeshSet(dmHashString64("morph_anim_override"), 1);
    dmRigDDF::Model& model = mesh_set->m_Models.m_Data[0];
    const uint64_t model_id = model.m_Id;

    dmRigDDF::AnimationSet* anim_set = new dmRigDDF::AnimationSet();
    anim_set->m_Animations.m_Count = 1;
    anim_set->m_Animations.m_Data = new dmRigDDF::RigAnimation[1];
    dmRigDDF::RigAnimation& anim = anim_set->m_Animations.m_Data[0];
    anim.m_Id = dmHashString64("morph_clip");
    anim.m_Duration = 1.0f;
    anim.m_SampleRate = 1.0f;
    anim.m_Tracks.m_Count = 0;
    anim.m_Tracks.m_Data = 0;
    anim.m_EventTracks.m_Count = 0;
    anim.m_MorphWeightTracks.m_Count = 1;
    anim.m_MorphWeightTracks.m_Data = new dmRigDDF::MorphWeightTrack[1];
    dmRigDDF::MorphWeightTrack& mwt = anim.m_MorphWeightTracks.m_Data[0];
    mwt.m_ModelId = model_id;
    mwt.m_MorphCount = 1;
    mwt.m_Weights.m_Count = 2;
    mwt.m_Weights.m_Data = new float[2];
    mwt.m_Weights.m_Data[0] = 0.1f;
    mwt.m_Weights.m_Data[1] = 0.9f;

    dmRig::HRigInstance inst = CreateMorphOnlyRigInstance(ctx, mesh_set, anim_set, model_id);
    ASSERT_NE((dmRig::HRigInstance)0, inst);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::PlayAnimation(inst, anim.m_Id, dmRig::PLAYBACK_ONCE_FORWARD, 0.0f, 0.0f, 1.0f));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::SetCursor(inst, 0.0f, false));
    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(ctx, 0.0f));

    uint32_t wc = 0;
    const float* w = dmRig::GetMorphWeights(inst, model_id, &wc);
    ASSERT_EQ(1u, wc);
    ASSERT_NEAR(0.1f, w[0], RIG_EPSILON_FLOAT);

    float manual = 0.88f;
    dmRig::SetMorphWeights(inst, model_id, &manual, 1);
    w = dmRig::GetMorphWeights(inst, model_id, &wc);
    ASSERT_NEAR(0.88f, w[0], RIG_EPSILON_FLOAT);

    ASSERT_EQ(dmRig::RESULT_OK, dmRig::Update(ctx, 0.0f));
    w = dmRig::GetMorphWeights(inst, model_id, &wc);
    ASSERT_NEAR(0.1f, w[0], RIG_EPSILON_FLOAT);

    dmRig::InstanceDestroy(ctx, inst);
    DeleteRigData(mesh_set, 0, anim_set);
    dmRig::DeleteContext(ctx);
}

#undef ASSERT_VERT_POS
#undef ASSERT_VERT_NORM
#undef ASSERT_VERT_UV

int main(int argc, char **argv)
{
    dmHashEnableReverseHash(true);

    jc_test_init(&argc, argv);

    int ret = jc_test_run_all();
    return ret;
}
