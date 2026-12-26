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

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <box3d/box3d.h>
#include <box3d/constants.h>
#include "physics.h"
#include "physics_private.h"
#include <dlib/log.h>
#include <dmsdk/dlib/memprofile.hpp>
#include <dlib/array.h>
#include <dlib/profile.h>
#include <dlib/transform.h>
#include <dlib/configfile.h>


namespace dmPhysics
{
    using namespace dmVMath;
    struct Body;
    struct Context3D
    {
        NewContextParams   m_Params;
        DebugCallbacks     m_Debug;
        dmArray<HWorld3D>  m_Worlds;
        dmMessage::HSocket m_Socket;
        int                m_Substeps;
        int                m_WorkerCount;
    };
    struct KinematicTarget
    {
        b3BodyId         m_Body;
        b3WorldTransform m_Pose;
    };
    struct World3D
    {
        explicit World3D(uint32_t capacity)
        : m_TriggerOverlaps(capacity)
        , m_Step(0)
        , m_CollisionSequence(0)
        , m_MeshShapeCount(0)
        , m_DrawDebug(false)
        {
        }

        HContext3D               m_Context;
        NewWorldParams           m_Params;
        b3WorldId                m_Id;
        dmArray<Body*>           m_Bodies;
        dmArray<KinematicTarget> m_KinematicTargets;
        dmArray<RayCastRequest>  m_Rays;
        OverlapCache             m_TriggerOverlaps;
        dmArray<b3ContactData>   m_Contacts;
        dmArray<b3ShapeId>       m_Visitors;
        uint64_t                 m_Step;
        uint64_t                 m_CollisionSequence;
        uint32_t                 m_MeshShapeCount;
        bool                     m_DrawDebug;
    };
    enum GeometryType
    {
        BOX, SPHERE, CAPSULE, HULL, MESH
    };
    struct HullSource
    {
        dmArray<b3Vec3> m_Points; // Authored vertices for a cook at instance scale.
        b3Vec3          m_Origin; // In game units, relative to the attachment.
        b3HullData*     m_IdentityHull; // Owned copy of the first off-origin identity attachment.
    };
    struct Geometry
    {
        GeometryType m_Type;
        uint32_t     m_Refs;
        union
        {
            b3Vec3 m_Size;
            b3Vec3 m_HullScale; // Converts shared hull vertices to physics units.
            float  m_MeshUnitScale; // Remaining conversion from shared mesh vertices to physics units.
        };
        union
        {
            b3HullData* m_Hull;
            b3MeshData* m_Mesh;
        };
        HullSource* m_Source;
    };
    struct Attachment
    {
        Geometry*   m_Geometry;
        b3MeshData* m_ScaledMesh; // Owned by this attachment when the instance scale must be baked.
        b3Transform m_Local;
        b3ShapeId   m_Id;
        bool        m_Owned;
    };
    struct Body
    {
        HWorld3D            m_World;
        CollisionObjectData m_Data;
        dmArray<Attachment> m_Shapes;
        b3BodyId            m_Id;
        b3Matrix3           m_ShapeBasis;
        uint64_t            m_CollisionSequence;
        Vector3             m_Force;
        uint64_t            m_ForceStep;
        b3Vec3              m_DisabledLinearVelocity;
        b3Vec3              m_DisabledAngularVelocity;
    };

    static b3Vec3 Vec(const Vector3& v)
    {
        b3Vec3 r = { v.getX(), v.getY(), v.getZ() };
        return r;
    }

    static bool EqualVector(b3Vec3 a, b3Vec3 b)
    {
        return a.x == b.x && a.y == b.y && a.z == b.z;
    }

    static Vector3 Vector(b3Vec3 v)
    {
        return Vector3(v.x, v.y, v.z);
    }

    static b3Quat Rot(const Quat& q)
    {
        b3Quat r = { { q.getX(), q.getY(), q.getZ() }, q.getW() };
        return b3NormalizeQuat(r);
    }

    static Quat Rotation(b3Quat q)
    {
        return Quat(q.v.x, q.v.y, q.v.z, q.s);
    }

    // Extensions can create bodies with their own user data in the borrowed world.
    static Body* GetComponentBody(HWorld3D world, b3BodyId id)
    {
        uint32_t index = id.index1 - 1;
        return index < world->m_Bodies.Size() ? world->m_Bodies[index] : 0;
    }

    static Body* Owner(HWorld3D world, b3ShapeId id)
    {
        Body* body = GetComponentBody(world, b3Shape_GetBody(id));
        return body == b3Shape_GetUserData(id) ? body : 0;
    }

    bool IsBox3DBackend()
    {
        return true;
    }

    HContext3D NewContext3D(const NewContextParams& params)
    {
        DM_MEMORY_SCOPE("Physics");
        if (params.m_Scale < MIN_SCALE || params.m_Scale > MAX_SCALE)
        {
            return 0;
        }

        HContext3D context = new Context3D();
        context->m_Params = params;
        context->m_Substeps = params.m_Config ? dmConfigFile::GetInt(params.m_Config, "box3d.sub_step_count", 2) : 2;
        context->m_Substeps = dmMath::Max(1, context->m_Substeps);
        int workers = params.m_Config ? dmConfigFile::GetInt(params.m_Config, "box3d.worker_count", 0) : 0;
        if (workers < 0 || workers >= B3_MAX_WORKERS)
        {
            dmLogWarning("box3d.worker_count must be in the range 0 - %d and has been clamped.", B3_MAX_WORKERS - 1);
            workers = dmMath::Clamp(workers, 0, B3_MAX_WORKERS - 1);
        }

#if defined(DM_USE_SINGLE_THREAD) || (!defined(_WIN32) && !defined(__linux__) && !defined(__APPLE__) && !defined(__EMSCRIPTEN_PTHREADS__))
        if (workers > 0)
        {
            dmLogWarning("Box3D worker threads are unavailable on this platform. Using the calling thread.");
            workers = 0;
        }

#endif
        context->m_WorkerCount = 1 + workers;
        context->m_Worlds.SetCapacity(params.m_WorldCount);
        if (dmMessage::NewSocket(PHYSICS_SOCKET_NAME, &context->m_Socket) != dmMessage::RESULT_OK)
        {
            delete context;
            return 0;
        }

        return context;
    }

    void DeleteContext3D(HContext3D context)
    {
        while (!context->m_Worlds.Empty())
        {
            DeleteWorld3D(context, context->m_Worlds.Back());
        }

        dmMessage::DeleteSocket(context->m_Socket);
        delete context;
    }

    dmMessage::HSocket GetSocket3D(HContext3D context)
    {
        return context->m_Socket;
    }

    HWorld3D NewWorld3D(HContext3D context, const NewWorldParams& params)
    {
        if (context->m_Worlds.Full() || b3GetWorldCount() >= B3_MAX_WORLDS)
        {
            return 0;
        }

        HWorld3D world = new World3D(context->m_Params.m_TriggerOverlapCapacity);
        OverlapCacheInit(&world->m_TriggerOverlaps);
        world->m_Context = context;
        world->m_Params.m_GetWorldTransformCallback = params.m_GetWorldTransformCallback;
        world->m_Params.m_SetWorldTransformCallback = params.m_SetWorldTransformCallback;
        world->m_Params.m_GetWorldMatrixCallback = params.m_GetWorldMatrixCallback;
        world->m_Rays.SetCapacity(context->m_Params.m_RayCastLimit3D);
        b3WorldDef def = b3DefaultWorldDef();
        def.gravity = Vec(context->m_Params.m_Gravity * context->m_Params.m_Scale);
        def.restitutionThreshold = context->m_Params.m_VelocityThreshold * context->m_Params.m_Scale;
        def.userData = world;
        def.workerCount = context->m_WorkerCount;
        world->m_Id = b3CreateWorld(&def);
        if (B3_IS_NULL(world->m_Id))
        {
            delete world;
            return 0;
        }

        context->m_Worlds.Push(world);
        return world;
    }

    void DeleteWorld3D(HContext3D context, HWorld3D world)
    {
        while (!world->m_Bodies.Empty())
        {
            DeleteCollisionObject3D(world, world->m_Bodies.Back());
        }

        for (uint32_t i = 0; i < world->m_Rays.Size(); ++i)
        {
            free(world->m_Rays[i].m_UserData);
        }

        b3DestroyWorld(world->m_Id);
        for (uint32_t i = 0; i < context->m_Worlds.Size(); ++i)
        {
            if (context->m_Worlds[i] == world)
            {
                context->m_Worlds.EraseSwap(i);
                break;
            }
        }

        delete world;
    }

    HContext3D GetContext3D(HWorld3D world)
    {
        return world->m_Context;
    }

    void* GetWorldContext3D(HWorld3D world)
    {
        return &world->m_Id;
    }

    void* GetCollisionObjectContext3D(HCollisionObject3D handle)
    {
        return &((Body*)handle)->m_Id;
    }

    static Geometry* NewGeometry(GeometryType type)
    {
        Geometry* shape = new Geometry();
        shape->m_Type = type;
        shape->m_Refs = 1;
        return shape;
    }

    HCollisionShape3D NewBoxShape3D(HContext3D context, const Vector3& half)
    {
        Geometry* geometry = NewGeometry(BOX);
        geometry->m_Size = Vec(half);
        Vector3 dimensions = half * context->m_Params.m_Scale;
        b3BoxHull hull = b3MakeBoxHull(dimensions.getX(), dimensions.getY(), dimensions.getZ());
        geometry->m_Hull = b3CloneHull(&hull.base);
        return geometry;
    }

    HCollisionShape3D NewSphereShape3D(HContext3D context, float radius)
    {
        Geometry* geometry = NewGeometry(SPHERE);
        geometry->m_Size.x = radius;
        return geometry;
    }

    HCollisionShape3D NewCapsuleShape3D(HContext3D context, float radius, float height)
    {
        Geometry* geometry = NewGeometry(CAPSULE);
        geometry->m_Size.x = radius;
        geometry->m_Size.y = 0.5f * height;
        return geometry;
    }

    // Sum non-overlapping terms and keep the low bits lost to rounding on each addition.
    static void AddHullTerm(double* terms, uint32_t& count, double value)
    {
        uint32_t next = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            double part = terms[i];
            double sum = value + part;
            double residue = fabs(value) >= fabs(part) ? part - (sum - value) : value - (sum - part);
            if (residue != 0.0)
            {
                terms[next++] = residue;
            }

            value = sum;
        }

        if (value != 0.0)
        {
            terms[next++] = value;
        }

        count = next;
    }

    struct HullNormalComponent
    {
        double   m_Terms[6];
        uint32_t m_Count;
    };

    static void SetHullTriangleArea(HullNormalComponent& area, double ax, double ay, double bx, double by, double cx, double cy)
    {
        // The six products of source floats are exact in double precision.
        area.m_Count = 0;
        AddHullTerm(area.m_Terms, area.m_Count, ax * by);
        AddHullTerm(area.m_Terms, area.m_Count, -ay * bx);
        AddHullTerm(area.m_Terms, area.m_Count, bx * cy);
        AddHullTerm(area.m_Terms, area.m_Count, -by * cx);
        AddHullTerm(area.m_Terms, area.m_Count, cx * ay);
        AddHullTerm(area.m_Terms, area.m_Count, -cy * ax);
    }

    static void AddHullDotProduct(double* terms, uint32_t& count, const HullNormalComponent normal[3], b3Vec3 point)
    {
        const double coordinates[] = { point.x, point.y, point.z };
        for (int axis = 0; axis < 3; ++axis)
        {
            for (uint32_t j = 0; j < normal[axis].m_Count; ++j)
            {
                double part = normal[axis].m_Terms[j];
                double product = coordinates[axis] * part;
                AddHullTerm(terms, count, product);
                AddHullTerm(terms, count, fma(coordinates[axis], part, -product));
            }
        }
    }

    struct HullPlane
    {
        HullNormalComponent m_Normal[3];
        // One dot product adds at most six products and their rounding residues per axis.
        double              m_Offset[3 * 6 * 2];
        uint32_t            m_OffsetCount;
    };

    static void SetHullPlaneOffset(HullPlane& plane, b3Vec3 point)
    {
        plane.m_OffsetCount = 0;
        AddHullDotProduct(plane.m_Offset, plane.m_OffsetCount, plane.m_Normal, b3Neg(point));
    }

    static double HullPlaneDistance(const HullPlane& plane, b3Vec3 point)
    {
        double distance[2 * DM_ARRAY_SIZE(plane.m_Offset)];
        uint32_t size = plane.m_OffsetCount;
        memcpy(distance, plane.m_Offset, size * sizeof(double));
        AddHullDotProduct(distance, size, plane.m_Normal, point);
        return size ? distance[size - 1] : 0.0;
    }

    static bool HasHullVolume(const b3Vec3* points, uint32_t count)
    {
        const b3Vec3& a = points[0];
        uint32_t b_index = 1;
        // The source bounds have positive extent on every axis.
        while (b_index < count - 1 && points[b_index].x == a.x)
        {
            ++b_index;
        }

        // A and B differ in X, so a point lies on their line if both projected areas vanish.
        const b3Vec3& b = points[b_index];
        HullPlane plane;
        uint32_t c_index = 1;
        for (; c_index < count; ++c_index)
        {
            const b3Vec3& c = points[c_index];
            SetHullTriangleArea(plane.m_Normal[2], a.x, a.y, b.x, b.y, c.x, c.y);
            SetHullTriangleArea(plane.m_Normal[1], a.z, a.x, b.z, b.x, c.z, c.x);
            if (plane.m_Normal[2].m_Count || plane.m_Normal[1].m_Count)
            {
                break;
            }
        }

        if (c_index == count)
        {
            return false;
        }

        const b3Vec3& c = points[c_index];
        SetHullTriangleArea(plane.m_Normal[0], a.y, a.z, b.y, b.z, c.y, c.z);
        SetHullPlaneOffset(plane, a);
        for (uint32_t i = c_index + 1; i < count; ++i)
        {
            if (HullPlaneDistance(plane, points[i]) != 0.0)
            {
                return true;
            }
        }

        return false;
    }

    static bool FitsHullLimits(const b3Vec3* points, uint32_t count, dmArray<b3Vec3>& normalized)
    {
        // A convex polyhedron with V vertices has at most 3V - 6 edges and 2V - 4 faces.
        if (count <= B3_MAX_HULL_VERTICES && count <= (B3_MAX_HULL_EDGES + 6) / 3 && count <= (B3_MAX_HULL_FACES + 4) / 2)
        {
            return true;
        }

        // Box3D reports the same failure for thin and over-budget hulls. X, signed XY area from AB,
        // and signed volume from ABC give affine coordinates. Taking an extreme point on each axis
        // makes a full-sized tetrahedron without changing the hull's topology.
        uint32_t low = 0;
        uint32_t high = 0;
        for (uint32_t i = 1; i < count; ++i)
        {
            if (points[i].x < points[low].x)
            {
                low = i;
            }

            if (points[i].x > points[high].x)
            {
                high = i;
            }
        }

        const b3Vec3 a = points[low], b = points[high];
        const double width = (double)b.x - a.x;
        dmArray<double> distances;
        distances.SetCapacity(count);
        uint32_t farthest = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            HullNormalComponent area;
            SetHullTriangleArea(area, a.x, a.y, b.x, b.y, points[i].x, points[i].y);
            distances.Push(area.m_Count ? area.m_Terms[area.m_Count - 1] : 0.0);
            if (fabs(distances[i]) > fabs(distances[farthest]))
            {
                farthest = i;
            }
        }

        const double area = fabs(distances[farthest]);
        const b3Vec3 c = points[farthest];
        HullPlane plane;
        SetHullTriangleArea(plane.m_Normal[0], a.y, a.z, b.y, b.z, c.y, c.z);
        SetHullTriangleArea(plane.m_Normal[1], a.z, a.x, b.z, b.x, c.z, c.x);
        SetHullTriangleArea(plane.m_Normal[2], a.x, a.y, b.x, b.y, c.x, c.y);
        SetHullPlaneOffset(plane, a);
        normalized.EnsureSize(count);
        double height = 0.0;
        for (uint32_t i = 0; i < count; ++i)
        {
            normalized[i].x = (float)(((double)points[i].x - a.x) / width);
            normalized[i].y = (float)(distances[i] / area);
            distances[i] = HullPlaneDistance(plane, points[i]);
            height = dmMath::Max(height, fabs(distances[i]));
        }

        for (uint32_t i = 0; i < count; ++i)
        {
            normalized[i].z = (float)(distances[i] / height);
        }

        b3HullData* hull = b3CreateHull(normalized.Begin(), count, count);
        bool fits = hull != 0;
        b3DestroyHull(hull);
        return fits;
    }

    static double HullNormalizationDivisor(double extent)
    {
        int exponent;
        double fraction = frexp(extent, &exponent);
        return fraction == 0.5 ? extent : ldexp(1.0, exponent);
    }

    static b3HullData* CreateLocalHull(const b3Vec3* source, uint32_t count, b3Vec3 origin, double scale_x, double scale_y, double scale_z, dmArray<b3Vec3>& points)
    {
        points.EnsureSize(count);
        for (uint32_t i = 0; i < count; ++i)
        {
            const b3Vec3& p = source[i];
            b3Vec3 local = { (float)(((double)p.x - origin.x) * scale_x),
                             (float)(((double)p.y - origin.y) * scale_y),
                             (float)(((double)p.z - origin.z) * scale_z) };
            points[i] = local;
        }

        return b3CreateHull(points.Begin(), count, count);
    }

    HCollisionShape3D NewConvexHullShape3D(HContext3D context, const float* vertices, uint32_t count)
    {
        const b3Vec3* source = (const b3Vec3*)vertices;
        if (count < 4)
        {
            return 0;
        }

        const b3AABB bounds = b3MakeAABB(source, count, 0.0f);
        if (bounds.lowerBound.x == bounds.upperBound.x || bounds.lowerBound.y == bounds.upperBound.y || bounds.lowerBound.z == bounds.upperBound.z)
        {
            return 0;
        }

        // Keep zero on axes that span it, and subtract the nearest bound on off-origin axes before scaling.
        const b3Vec3 hull_origin = b3ClosestPointToAABB(b3Vec3_zero, bounds);
        const float physics_scale = context->m_Params.m_Scale;
        const bool use_source = physics_scale == 1.0f && EqualVector(hull_origin, b3Vec3_zero);
        dmArray<b3Vec3> scaled;
        b3HullData* hull = use_source ? b3CreateHull(source, count, count) :
                           CreateLocalHull(source, count, hull_origin, physics_scale, physics_scale, physics_scale, scaled);
        // A native hull built directly from the authored points has already passed Box3D's volume check.
        if ((!hull || !use_source) && !HasHullVolume(source, count))
        {
            b3DestroyHull(hull);
            return 0;
        }

        // Box3D cooks relative to the first input vertex. Preserve the authored order for an instance-scale retry.
        const bool shared_source = use_source && hull && (uint32_t)hull->vertexCount == count &&
                                   memcmp(source, b3GetHullPoints(hull), count * sizeof(*source)) == 0;
        b3Vec3 hull_scale = b3Vec3_one;
        if (!hull)
        {
            const double extent_x = (double)bounds.upperBound.x - bounds.lowerBound.x;
            const double extent_y = (double)bounds.upperBound.y - bounds.lowerBound.y;
            const double extent_z = (double)bounds.upperBound.z - bounds.lowerBound.z;
            const double divisor_x = HullNormalizationDivisor(extent_x);
            const double divisor_y = HullNormalizationDivisor(extent_y);
            const double divisor_z = HullNormalizationDivisor(extent_z);
            hull_scale.x = (float)(physics_scale * divisor_x);
            hull_scale.y = (float)(physics_scale * divisor_y);
            hull_scale.z = (float)(physics_scale * divisor_z);
            if (b3IsValidVec3(hull_scale))
            {
                // Power-of-two divisors preserve vertex precision when the hull is sheared at instance scale.
                hull = CreateLocalHull(source, count, hull_origin, 1.0 / divisor_x, 1.0 / divisor_y, 1.0 / divisor_z, scaled);
                if (!hull && (extent_x != divisor_x || extent_y != divisor_y || extent_z != divisor_z))
                {
                    // A thin prism can pass at unit extents. Keep its topology and restore the instance divisors.
                    hull = CreateLocalHull(source, count, hull_origin, 1.0 / extent_x, 1.0 / extent_y, 1.0 / extent_z, scaled);
                    b3Vec3 scale = { (float)(extent_x / divisor_x), (float)(extent_y / divisor_y), (float)(extent_z / divisor_z) };
                    if (hull && (scale.x != 1.0f || scale.y != 1.0f || scale.z != 1.0f))
                    {
                        b3HullData* scaled_hull = b3CloneAndTransformHull(hull, b3Transform_identity, scale);
                        b3DestroyHull(hull);
                        hull = scaled_hull;
                    }
                }
            }
        }

        if (!hull && !FitsHullLimits(source, count, scaled))
        {
            return 0;
        }

        Geometry* geometry = NewGeometry(HULL);
        geometry->m_Hull = hull;
        geometry->m_HullScale = hull_scale;
        if (!shared_source)
        {
            // Scaling can round away an edge which is valid at instance scale. The caller owns the source array.
            scaled.EnsureSize(count);
            memcpy(scaled.Begin(), source, count * sizeof(*source));
            geometry->m_Source = new HullSource();
            geometry->m_Source->m_Origin = hull_origin;
            geometry->m_Source->m_Points.Swap(scaled);
        }

        return geometry;
    }

    static b3MeshData* CreateScaledMesh(b3MeshDef def, b3Vec3 scale)
    {
        dmArray<b3Vec3> vertices;
        vertices.SetCapacity(def.vertexCount);
        for (int i = 0; i < def.vertexCount; ++i)
        {
            vertices.Push(b3Mul(scale, def.vertices[i]));
        }

        def.vertices = vertices.Begin();
        return b3CreateMesh(&def, 0, 0);
    }

    HCollisionShape3D NewTriangleMeshShape3D(HContext3D context, const float* vertices, uint32_t count, const uint32_t* indices, uint32_t index_count, CollisionObjectType type)
    {
        if (type != COLLISION_OBJECT_TYPE_STATIC || index_count < 3 || count < 3)
        {
            dmLogError("Box3D mesh shapes require a static body.");
            return 0;
        }

        b3MeshDef def = {};
        def.vertices = (b3Vec3*)vertices;
        def.stride = sizeof(b3Vec3);
        def.indices = (int32_t*)indices;
        def.vertexCount = count;
        def.triangleCount = index_count / 3;
        float unit_scale = context->m_Params.m_Scale;
        b3MeshData* mesh = 0;
        if (unit_scale != 1.0f)
        {
            b3Vec3 scale = { unit_scale, unit_scale, unit_scale };
            mesh = CreateScaledMesh(def, scale);
            if (mesh && mesh->triangleCount == def.triangleCount)
            {
                unit_scale = 1.0f;
            }
            else if (mesh)
            {
                // Box3D drops small triangles during import. They may be large enough on a scaled instance.
                b3DestroyMesh(mesh);
                mesh = 0;
            }
        }

        if (!mesh)
        {
            mesh = b3CreateMesh(&def, 0, 0);
        }

        if (!mesh)
        {
            return 0;
        }

        Geometry* geometry = NewGeometry(MESH);
        geometry->m_Mesh = mesh;
        geometry->m_MeshUnitScale = unit_scale;
        return geometry;
    }

    void DeleteCollisionShape3D(HCollisionShape3D handle)
    {
        Geometry* geometry = (Geometry*)handle;
        if (--geometry->m_Refs)
        {
            return;
        }

        if (geometry->m_Type == HULL || geometry->m_Type == BOX)
        {
            b3DestroyHull(geometry->m_Hull);
            if (geometry->m_Source)
            {
                b3DestroyHull(geometry->m_Source->m_IdentityHull);
                delete geometry->m_Source;
            }
        }
        else if (geometry->m_Type == MESH)
        {
            b3DestroyMesh(geometry->m_Mesh);
        }

        delete geometry;
    }

    // A rigid body has a unit rotation. Keep the remaining linear transform on its shapes.
    static b3WorldTransform ReadBodyTransform(Body* body, b3Matrix3* basis)
    {
        const NewWorldParams& params = body->m_World->m_Params;
        void* user_data = body->m_Data.m_UserData;
        float scale = body->m_World->m_Context->m_Params.m_Scale;
        b3WorldTransform pose;
        if (user_data && params.m_GetWorldMatrixCallback)
        {
            Quat rotation;
            const Matrix4& matrix = params.m_GetWorldMatrixCallback(user_data, rotation);
            pose.p = Vec(matrix.getTranslation() * scale);
            pose.q = Rot(rotation);
            basis->cx = b3InvRotateVector(pose.q, Vec(matrix.getCol0().getXYZ()));
            basis->cy = b3InvRotateVector(pose.q, Vec(matrix.getCol1().getXYZ()));
            basis->cz = b3InvRotateVector(pose.q, Vec(matrix.getCol2().getXYZ()));
        }
        else
        {
            dmTransform::Transform t;
            t.SetIdentity();
            if (user_data && params.m_GetWorldTransformCallback)
            {
                params.m_GetWorldTransformCallback(user_data, t);
            }

            pose.p = Vec(t.GetTranslation() * scale);
            pose.q = Rot(t.GetRotation());
            *basis = b3Mat3_zero;
            basis->cx.x = t.GetScale().getX();
            basis->cy.y = t.GetScale().getY();
            basis->cz.z = t.GetScale().getZ();
        }

        return pose;
    }

    static bool SameBasis(b3Matrix3 a, b3Matrix3 b)
    {
        b3Matrix3 d = b3SubMM(a, b);
        return b3LengthSquared(d.cx) <= 1e-12f* dmMath::Max(1.0f, b3LengthSquared(a.cx))
               && b3LengthSquared(d.cy) <= 1e-12f* dmMath::Max(1.0f, b3LengthSquared(a.cy))
               && b3LengthSquared(d.cz) <= 1e-12f* dmMath::Max(1.0f, b3LengthSquared(a.cz));
    }

    static bool IsIdentityHullTransform(const b3Matrix3& basis, b3Transform local)
    {
        return EqualVector(local.p, b3Vec3_zero) && EqualVector(local.q.v, b3Vec3_zero) &&
               EqualVector(basis.cx, b3Mat3_identity.cx) && EqualVector(basis.cy, b3Mat3_identity.cy) &&
               EqualVector(basis.cz, b3Mat3_identity.cz);
    }

    static b3Vec3 TransformHullPoint(const Body* body, const b3Matrix3& rotation, b3Vec3 translation, b3Vec3 point)
    {
        // A small attachment offset can survive a shear even when it is below float precision at the hull origin.
        const double x = (double)rotation.cx.x * point.x + (double)rotation.cy.x * point.y + (double)rotation.cz.x * point.z + translation.x;
        const double y = (double)rotation.cx.y * point.x + (double)rotation.cy.y * point.y + (double)rotation.cz.y * point.z + translation.y;
        const double z = (double)rotation.cx.z * point.x + (double)rotation.cy.z * point.y + (double)rotation.cz.z * point.z + translation.z;
        const b3Matrix3& basis = body->m_ShapeBasis;
        const double scale = body->m_World->m_Context->m_Params.m_Scale;
        b3Vec3 result = { (float)((basis.cx.x * x + basis.cy.x * y + basis.cz.x * z) * scale),
                          (float)((basis.cx.y * x + basis.cy.y * y + basis.cz.y * z) * scale),
                          (float)((basis.cx.z * x + basis.cy.z * y + basis.cz.z * z) * scale) };
        return result;
    }

    static b3ShapeId CreateBakedHullShape(b3BodyId body, const b3ShapeDef& def, const b3Vec3* points, uint32_t count)
    {
        b3HullData* hull = b3CreateHull(points, count, count);
        if (!hull)
        {
            return b3_nullShapeId;
        }

        b3ShapeId id = b3CreateHullShape(body, &def, hull);
        b3DestroyHull(hull);
        return id;
    }

    static b3ShapeId CreateHullAtInstanceScale(Body* body, const b3ShapeDef& def, const Geometry& geometry, b3Transform local)
    {
        const uint32_t count = geometry.m_Source ? geometry.m_Source->m_Points.Size() : (uint32_t)geometry.m_Hull->vertexCount;
        const b3Vec3* source = geometry.m_Source ? geometry.m_Source->m_Points.Begin() : b3GetHullPoints(geometry.m_Hull);

        b3Vec3 local_points[B3_MAX_HULL_VERTICES];
        b3Vec3* points = local_points;
        dmArray<b3Vec3> extra;
        if (count > DM_ARRAY_SIZE(local_points))
        {
            extra.SetCapacity(count);
            points = extra.Begin();
        }

        const b3Matrix3 rotation = b3MakeMatrixFromQuat(local.q);
        for (uint32_t i = 0; i < count; ++i)
        {
            points[i] = TransformHullPoint(body, rotation, local.p, source[i]);
        }

        return CreateBakedHullShape(body->m_Id, def, points, count);
    }

    static b3ShapeId CreateHullInstance(b3BodyId body, const b3ShapeDef& def, const b3HullData* hull, b3Matrix3 basis, b3Vec3 offset)
    {
        if (SameBasis(basis, b3Mat3_identity) && b3LengthSquared(offset) == 0)
        {
            return b3CreateHullShape(body, &def, hull);
        }

        b3Vec3 scale = { b3Length(basis.cx), b3Length(basis.cy), b3Length(basis.cz) };
        float min_scale = dmMath::Min(scale.x, dmMath::Min(scale.y, scale.z));
        if (min_scale == 0)
        {
            return b3_nullShapeId;
        }

        if (min_scale >= B3_MIN_SCALE)
        {
            if (b3Det(basis) < 0)
            {
                scale.x = -scale.x;
            }

            b3Matrix3 axes = { b3MulSV(1.0f / scale.x, basis.cx), b3MulSV(1.0f / scale.y, basis.cy), b3MulSV(1.0f / scale.z, basis.cz) };
            if (SameBasis(b3MulMM(b3Transpose(axes), axes), b3Mat3_identity))
            {
                b3Transform pose = { offset, b3NormalizeQuat(b3MakeQuatFromMatrix(&axes)) };
                return b3CreateTransformedHullShape(body, &def, hull, pose, scale);
            }
        }

        // Bake shear and scales that Box3D would clamp into the hull vertices.
        const b3Vec3* vertices = b3GetHullPoints(hull);
        b3Vec3 points[B3_MAX_HULL_VERTICES];
        for (int i = 0; i < hull->vertexCount; ++i)
        {
            points[i] = b3Add(offset, b3MulMV(basis, vertices[i]));
        }

        return CreateBakedHullShape(body, def, points, hull->vertexCount);
    }

    static b3ShapeId CreateMeshInstance(Body* body, Attachment& attachment, const b3ShapeDef& def, b3Vec3 scale)
    {
        const b3MeshData* mesh = attachment.m_Geometry->m_Mesh;
        b3MeshData* scaled_mesh = 0;
        float min_scale = dmMath::Min(scale.x, dmMath::Min(scale.y, scale.z));
        if (min_scale > 0 && min_scale < B3_MIN_SCALE)
        {
            // Use the smallest native scale to preserve triangle area in the baked mesh.
            b3MeshDef mesh_def = {};
            mesh_def.vertices = (b3Vec3*)b3GetMeshVertices(mesh);
            mesh_def.vertexCount = mesh->vertexCount;
            mesh_def.indices = (int32_t*)b3GetMeshTriangles(mesh);
            mesh_def.triangleCount = mesh->triangleCount;
            scaled_mesh = CreateScaledMesh(mesh_def, b3MulSV(1.0f / B3_MIN_SCALE, scale));
            if (!scaled_mesh)
            {
                return b3_nullShapeId;
            }

            scale = b3MulSV(B3_MIN_SCALE, b3Vec3_one);
        }

        b3ShapeId id = b3CreateMeshShape(body->m_Id, &def, scaled_mesh ? scaled_mesh : mesh, scale);
        if (B3_IS_NON_NULL(id))
        {
            ++body->m_World->m_MeshShapeCount;
            attachment.m_ScaledMesh = scaled_mesh;
        }
        else if (scaled_mesh)
        {
            b3DestroyMesh(scaled_mesh);
        }

        return id;
    }

    static b3ShapeId CreateShape(Body* body, Attachment& attachment, b3ShapeId previous)
    {
        const CollisionObjectData& data = body->m_Data;
        b3ShapeDef def = b3DefaultShapeDef();
        if (B3_IS_NON_NULL(previous))
        {
            // UpdateMass has already normalized this density to the component's mass.
            def.density = b3Shape_GetDensity(previous);
        }

        def.userData = body;
        def.baseMaterial.friction = data.m_Friction;
        def.baseMaterial.restitution = data.m_Restitution;
        def.filter.categoryBits = data.m_Group;
        def.filter.maskBits = data.m_Mask;
        def.isSensor = data.m_Type == COLLISION_OBJECT_TYPE_TRIGGER;
        // Box3D requires both shapes to subscribe. Defold delivers the event if either component subscribes.
        def.enableSensorEvents = true;
        def.enableContactEvents = data.m_EventCollision;
        def.enableHitEvents = data.m_EventContact;
        def.updateBodyMass = false;
        const Geometry* geometry = attachment.m_Geometry;
        b3Matrix3 basis = b3MulSM(body->m_World->m_Context->m_Params.m_Scale, body->m_ShapeBasis);
        b3Transform t = attachment.m_Local;
        switch (geometry->m_Type)
        {
            case SPHERE:
            case CAPSULE:
            {
                // Defold scales round primitives uniformly by the smallest axis.
                float uniform_scale = dmMath::Min(b3Length(basis.cx), dmMath::Min(b3Length(basis.cy), b3Length(basis.cz)));
                float radius = geometry->m_Size.x * uniform_scale;
                b3Vec3 center = b3MulSV(uniform_scale, t.p);
                if (geometry->m_Type == SPHERE)
                {
                    b3Sphere sphere = { center, radius };
                    return b3CreateSphereShape(body->m_Id, &def, &sphere);
                }

                b3Vec3 offset = { 0, geometry->m_Size.y * uniform_scale, 0 };
                offset = b3RotateVector(t.q, offset);
                b3Capsule capsule = { b3Sub(center, offset), b3Add(center, offset), radius };
                return b3CreateCapsuleShape(body->m_Id, &def, &capsule);
            }
            case BOX:
            case HULL:
            {
                HullSource* source = geometry->m_Source;
                const bool share_identity = source && !EqualVector(source->m_Origin, b3Vec3_zero) && IsIdentityHullTransform(body->m_ShapeBasis, t);
                if (share_identity && source->m_IdentityHull)
                {
                    return b3CreateHullShape(body->m_Id, &def, source->m_IdentityHull);
                }

                const b3Matrix3 rotation = b3MakeMatrixFromQuat(t.q);
                b3Matrix3 hull_basis = b3MulMM(body->m_ShapeBasis, rotation);
                if (geometry->m_Type == BOX)
                {
                    return CreateHullInstance(body->m_Id, def, geometry->m_Hull, hull_basis, b3MulMV(basis, t.p));
                }

                b3ShapeId id = b3_nullShapeId;
                if (geometry->m_Hull)
                {
                    b3Vec3 offset = TransformHullPoint(body, rotation, t.p, source ? source->m_Origin : b3Vec3_zero);
                    hull_basis.cx = b3MulSV(geometry->m_HullScale.x, hull_basis.cx);
                    hull_basis.cy = b3MulSV(geometry->m_HullScale.y, hull_basis.cy);
                    hull_basis.cz = b3MulSV(geometry->m_HullScale.z, hull_basis.cz);
                    id = CreateHullInstance(body->m_Id, def, geometry->m_Hull, hull_basis, offset);
                }

                if (B3_IS_NULL(id))
                {
                    id = CreateHullAtInstanceScale(body, def, *geometry, t);
                }

                if (share_identity && B3_IS_NON_NULL(id))
                {
                    source->m_IdentityHull = b3CloneHull(b3Shape_GetHull(id));
                }

                return id;
            }
            case MESH:
            {
                if (b3LengthSquared(t.p) > 0 || t.q.s != 1.0f)
                {
                    dmLogError("Box3D meshes require an identity local pose.");
                    return b3_nullShapeId;
                }

                const b3Matrix3& object_basis = body->m_ShapeBasis;
                b3Vec3 scale = { b3Length(object_basis.cx), b3Length(object_basis.cy), b3Length(object_basis.cz) };
                return CreateMeshInstance(body, attachment, def, b3MulSV(geometry->m_MeshUnitScale, scale));
            }
        }

        return b3_nullShapeId;
    }

    static void ReleaseMeshInstance(Body* body, const Attachment& attachment)
    {
        if (attachment.m_Geometry->m_Type == MESH)
        {
            --body->m_World->m_MeshShapeCount;
            if (attachment.m_ScaledMesh)
            {
                b3DestroyMesh(attachment.m_ScaledMesh);
            }
        }
    }

    static void DestroyBody(Body* body)
    {
        b3DestroyBody(body->m_Id);
        for (uint32_t i = 0; i < body->m_Shapes.Size(); ++i)
        {
            const Attachment& attachment = body->m_Shapes[i];
            ReleaseMeshInstance(body, attachment);
            DeleteCollisionShape3D(attachment.m_Geometry);
        }

        delete body;
    }

    static void UpdateMass(Body* body)
    {
        b3Body_ApplyMassFromShapes(body->m_Id);
        if (body->m_Data.m_Type != COLLISION_OBJECT_TYPE_DYNAMIC)
        {
            return;
        }

        float mass = b3Body_GetMass(body->m_Id);
        if (mass <= 0 || mass == body->m_Data.m_Mass)
        {
            return;
        }

        float factor = body->m_Data.m_Mass / mass;
        for (uint32_t i = 0; i < body->m_Shapes.Size(); ++i)
        {
            b3ShapeId shape = body->m_Shapes[i].m_Id;
            b3Shape_SetDensity(shape, b3Shape_GetDensity(shape) * factor, false);
        }

        b3Body_ApplyMassFromShapes(body->m_Id);
    }

    HCollisionObject3D NewCollisionObject3D(HWorld3D world, const CollisionObjectData& data, HCollisionShape3D* shapes, Vector3* translations, Quat* rotations, uint32_t count)
    {
        if (!count || (data.m_Type == COLLISION_OBJECT_TYPE_DYNAMIC) != (data.m_Mass > 0))
        {
            return 0;
        }

        Body* body = new Body();
        body->m_Data = data;
        body->m_Force = Vector3(0.0f);
        body->m_World = world;
        b3WorldTransform pose = ReadBodyTransform(body, &body->m_ShapeBasis);
        b3BodyDef def = b3DefaultBodyDef();
        def.type = data.m_Type == COLLISION_OBJECT_TYPE_DYNAMIC ? b3_dynamicBody : data.m_Type == COLLISION_OBJECT_TYPE_STATIC ? b3_staticBody : b3_kinematicBody;
        def.userData = body;
        def.position = pose.p;
        def.rotation = pose.q;
        def.linearDamping = data.m_LinearDamping;
        def.angularDamping = data.m_AngularDamping;
        def.fixedRotation = data.m_LockedRotation;
        def.isBullet = data.m_Bullet;
        def.isEnabled = data.m_Enabled;
        body->m_Id = b3CreateBody(world->m_Id, &def);
        body->m_Shapes.SetCapacity(count);
        for (uint32_t i = 0; i < count; ++i)
        {
            Attachment attachment = {};
            attachment.m_Geometry = (Geometry*)shapes[i];
            attachment.m_Local.p = translations ? Vec(translations[i]) : b3Vec3_zero;
            attachment.m_Local.q = rotations ? Rot(rotations[i]) : b3Quat_identity;
            attachment.m_Id = CreateShape(body, attachment, b3_nullShapeId);
            if (B3_IS_NULL(attachment.m_Id))
            {
                DestroyBody(body);
                return 0;
            }

            ++attachment.m_Geometry->m_Refs;
            body->m_Shapes.Push(attachment);
        }

        UpdateMass(body);
        uint32_t index = body->m_Id.index1 - 1;
        if (index >= world->m_Bodies.Capacity())
        {
            world->m_Bodies.SetCapacity(dmMath::Max(index + 16, 2U * world->m_Bodies.Capacity()));
        }

        while (index >= world->m_Bodies.Size())
        {
            world->m_Bodies.Push(0);
        }

        world->m_Bodies[index] = body;
        return body;
    }

    HCollisionObject3D NewCollisionObject3D(HWorld3D world, const CollisionObjectData& d, HCollisionShape3D* s, uint32_t n)
    {
        return NewCollisionObject3D(world, d, s, 0, 0, n);
    }

    void DeleteCollisionObject3D(HWorld3D world, HCollisionObject3D handle)
    {
        Body* body = (Body*)handle;
        OverlapCacheRemove(&world->m_TriggerOverlaps, (uint64_t)body);
        world->m_Bodies[body->m_Id.index1 - 1] = 0;
        while (!world->m_Bodies.Empty() && !world->m_Bodies.Back())
        {
            world->m_Bodies.Pop();
        }

        DestroyBody(body);
    }

    uint32_t GetCollisionShapes3D(HCollisionObject3D handle, HCollisionShape3D* out, uint32_t capacity)
    {
        Body* body = (Body*)handle;
        uint32_t n = dmMath::Min(body->m_Shapes.Size(), capacity);
        for (uint32_t i = 0; i < n; ++i)
        {
            out[i] = body->m_Shapes[i].m_Geometry;
        }

        return n;
    }

    HCollisionShape3D GetCollisionShape3D(HCollisionObject3D handle, uint32_t i)
    {
        Body* body = (Body*)handle;
        return i < body->m_Shapes.Size() ? body->m_Shapes[i].m_Geometry : 0;
    }

    void SetCollisionObjectUserData3D(HCollisionObject3D handle, void* p)
    {
        ((Body*)handle)->m_Data.m_UserData = p;
    }

    void* GetCollisionObjectUserData3D(HCollisionObject3D handle)
    {
        return ((Body*)handle)->m_Data.m_UserData;
    }

    void ApplyForce3D(HContext3D context, HCollisionObject3D handle, const Vector3& force, const Point3& p)
    {
        Body* body = (Body*)handle;
        b3Body_ApplyForce(body->m_Id, Vec(force * context->m_Params.m_Scale), Vec(Vector3(p) * context->m_Params.m_Scale), true);
        if (body->m_ForceStep != body->m_World->m_Step)
        {
            body->m_Force = Vector3(0.0f);
            body->m_ForceStep = body->m_World->m_Step;
        }

        body->m_Force += force;
    }

    Vector3 GetTotalForce3D(HContext3D context, HCollisionObject3D handle)
    {
        Body* body = (Body*)handle;
        return body->m_ForceStep == body->m_World->m_Step ? body->m_Force : Vector3(0.0f);
    }

    Point3 GetWorldPosition3D(HContext3D context, HCollisionObject3D handle)
    {
        return Point3(Vector(b3Body_GetPosition(((Body*)handle)->m_Id)) / context->m_Params.m_Scale);
    }

    Quat GetWorldRotation3D(HContext3D context, HCollisionObject3D handle)
    {
        return Rotation(b3Body_GetRotation(((Body*)handle)->m_Id));
    }

    Vector3 GetLinearVelocity3D(HContext3D context, HCollisionObject3D object)
    {
        Body* body = (Body*)object;
        return Vector(b3Body_IsEnabled(body->m_Id) ? b3Body_GetLinearVelocity(body->m_Id) : body->m_DisabledLinearVelocity) / context->m_Params.m_Scale;
    }

    Vector3 GetAngularVelocity3D(HContext3D context, HCollisionObject3D object)
    {
        Body* body = (Body*)object;
        return Vector(b3Body_IsEnabled(body->m_Id) ? b3Body_GetAngularVelocity(body->m_Id) : body->m_DisabledAngularVelocity);
    }

    void SetLinearVelocity3D(HContext3D context, HCollisionObject3D object, const Vector3& velocity)
    {
        Body* body = (Body*)object;
        b3Vec3 native = Vec(velocity * context->m_Params.m_Scale);
        if (b3Body_IsEnabled(body->m_Id))
        {
            b3Body_SetLinearVelocity(body->m_Id, native);
        }
        else
        {
            body->m_DisabledLinearVelocity = native;
        }
    }

    void SetAngularVelocity3D(HContext3D context, HCollisionObject3D object, const Vector3& velocity)
    {
        Body* body = (Body*)object;
        if (b3Body_IsEnabled(body->m_Id))
        {
            b3Body_SetAngularVelocity(body->m_Id, Vec(velocity));
        }
        else
        {
            body->m_DisabledAngularVelocity = Vec(velocity);
        }
    }

    bool IsEnabled3D(HCollisionObject3D object)
    {
        return b3Body_IsEnabled(((Body*)object)->m_Id);
    }

    void SetEnabled3D(HWorld3D world, HCollisionObject3D object, bool enabled)
    {
        Body* body = (Body*)object;
        b3BodyId id = body->m_Id;
        if (enabled == b3Body_IsEnabled(id))
        {
            return;
        }

        // Factory scripts may set velocities before the component joins the update list.
        // Box3D only stores velocity for enabled bodies.
        if (enabled)
        {
            if (body->m_Data.m_UserData && (world->m_Params.m_GetWorldTransformCallback || world->m_Params.m_GetWorldMatrixCallback))
            {
                b3Matrix3 basis;
                b3WorldTransform pose = ReadBodyTransform(body, &basis);
                b3Body_SetTransform(id, pose.p, pose.q);
                if (world->m_Context->m_Params.m_AllowDynamicTransforms && !SameBasis(basis, body->m_ShapeBasis))
                {
                    body->m_ShapeBasis = basis;
                    RefreshCollisionShape3D(world, body);
                }
            }

            b3Body_Enable(id);
            b3Body_SetLinearVelocity(id, body->m_DisabledLinearVelocity);
            b3Body_SetAngularVelocity(id, body->m_DisabledAngularVelocity);
        }
        else
        {
            body->m_DisabledLinearVelocity = b3Vec3_zero;
            body->m_DisabledAngularVelocity = b3Vec3_zero;
            body->m_Force = Vector3(0);
            b3Body_Disable(id);
        }
    }

    bool IsSleeping3D(HCollisionObject3D object)
    {
        return !b3Body_IsAwake(((Body*)object)->m_Id);
    }

    void Wakeup3D(HCollisionObject3D object)
    {
        b3Body_SetAwake(((Body*)object)->m_Id, true);
    }

    void SetLockedRotation3D(HCollisionObject3D handle, bool lock)
    {
        b3Body_SetFixedRotation(((Body*)handle)->m_Id, lock);
    }

    float GetLinearDamping3D(HCollisionObject3D handle)
    {
        return b3Body_GetLinearDamping(((Body*)handle)->m_Id);
    }

    void SetLinearDamping3D(HCollisionObject3D handle, float v)
    {
        b3Body_SetLinearDamping(((Body*)handle)->m_Id, v);
    }

    float GetAngularDamping3D(HCollisionObject3D handle)
    {
        return b3Body_GetAngularDamping(((Body*)handle)->m_Id);
    }

    void SetAngularDamping3D(HCollisionObject3D handle, float v)
    {
        b3Body_SetAngularDamping(((Body*)handle)->m_Id, v);
    }

    float GetMass3D(HCollisionObject3D handle)
    {
        return b3Body_GetMass(((Body*)handle)->m_Id);
    }

    uint16_t GetGroup3D(HCollisionObject3D handle)
    {
        return ((Body*)handle)->m_Data.m_Group;
    }

    static void ApplyFilter(Body* body)
    {
        for (uint32_t i = 0; i < body->m_Shapes.Size(); ++i)
        {
            b3ShapeId id = body->m_Shapes[i].m_Id;
            b3Filter f = b3Shape_GetFilter(id);
            f.categoryBits = body->m_Data.m_Group;
            f.maskBits = body->m_Data.m_Mask;
            b3Shape_SetFilter(id, f, true);
        }
    }

    void SetGroup3D(HWorld3D world, HCollisionObject3D handle, uint16_t group)
    {
        Body* body = (Body*)handle;
        body->m_Data.m_Group = group;
        ApplyFilter(body);
    }

    bool GetMaskBit3D(HCollisionObject3D handle, uint16_t bit)
    {
        return (((Body*)handle)->m_Data.m_Mask & bit) != 0;
    }

    void SetMaskBit3D(HWorld3D world, HCollisionObject3D handle, uint16_t bit, bool value)
    {
        Body* body = (Body*)handle;
        if (value)
        {
            body->m_Data.m_Mask |= bit;
        }
        else
        {
            body->m_Data.m_Mask &= ~bit;
        }

        ApplyFilter(body);
    }

    void SetGravity3D(HWorld3D world, const Vector3& v)
    {
        b3World_SetGravity(world->m_Id, Vec(v * world->m_Context->m_Params.m_Scale));
    }

    Vector3 GetGravity3D(HWorld3D world)
    {
        return Vector(b3World_GetGravity(world->m_Id)) / world->m_Context->m_Params.m_Scale;
    }

    static bool ReplaceAttachment(Body* body, uint32_t index, Geometry* replacement, bool owned)
    {
        if (index >= body->m_Shapes.Size())
        {
            return false;
        }

        Attachment& attachment = body->m_Shapes[index];
        Attachment next = {};
        next.m_Local = attachment.m_Local;
        next.m_Geometry = replacement;
        next.m_Owned = owned;
        next.m_Id = CreateShape(body, next, attachment.m_Id);
        if (B3_IS_NULL(next.m_Id))
        {
            return false;
        }

        if (!owned)
        {
            ++replacement->m_Refs;
        }

        b3DestroyShape(attachment.m_Id, false);
        ReleaseMeshInstance(body, attachment);
        DeleteCollisionShape3D(attachment.m_Geometry);
        attachment = next;
        UpdateMass(body);
        return true;
    }

    bool ReplaceCollisionShapeAtIndex3D(HCollisionObject3D handle, uint32_t index, HCollisionShape3D geometry)
    {
        return ReplaceAttachment((Body*)handle, index, (Geometry*)geometry, true);
    }

    void ReplaceShape3D(HCollisionObject3D handle, HCollisionShape3D old, HCollisionShape3D replacement)
    {
        Body* body = (Body*)handle;
        for (uint32_t i = 0; i < body->m_Shapes.Size(); ++i)
        {
            if (body->m_Shapes[i].m_Geometry == old)
            {
                ReplaceAttachment(body, i, (Geometry*)replacement, false);
            }
        }
    }

    void ReplaceShape3D(HContext3D context, HCollisionShape3D old, HCollisionShape3D replacement)
    {
        for (uint32_t i = 0; i < context->m_Worlds.Size(); ++i)
        {
            for (uint32_t j = 0; j < context->m_Worlds[i]->m_Bodies.Size(); ++j)
            {
                Body* body = context->m_Worlds[i]->m_Bodies[j];
                if (body)
                {
                    ReplaceShape3D(body, old, replacement);
                }
            }
        }
    }

    bool MakeCollisionShapeOwned3D(HCollisionObject3D handle, uint32_t index, HCollisionShape3D* out)
    {
        Body* body = (Body*)handle;
        if (index >= body->m_Shapes.Size())
        {
            return false;
        }

        Attachment& attachment = body->m_Shapes[index];
        Geometry* geometry = attachment.m_Geometry;
        if (geometry->m_Type != SPHERE)
        {
            return false;
        }

        if (!attachment.m_Owned)
        {
            attachment.m_Geometry = (Geometry*)NewSphereShape3D(body->m_World->m_Context, geometry->m_Size.x);
            attachment.m_Owned = true;
            DeleteCollisionShape3D(geometry);
        }

        *out = attachment.m_Geometry;
        return true;
    }

    void RefreshCollisionShape3D(HWorld3D world, HCollisionObject3D handle)
    {
        Body* body = (Body*)handle;
        for (uint32_t i = 0; i < body->m_Shapes.Size(); ++i)
        {
            Attachment& attachment = body->m_Shapes[i];
            Attachment next = attachment;
            next.m_Id = CreateShape(body, next, attachment.m_Id);
            if (B3_IS_NON_NULL(next.m_Id))
            {
                b3DestroyShape(attachment.m_Id, false);
                ReleaseMeshInstance(body, attachment);
                attachment = next;
            }
        }

        UpdateMass(body);
    }

    void GetCollisionShapeRadius3D(HWorld3D world, HCollisionShape3D handle, float* r)
    {
        *r = ((Geometry*)handle)->m_Size.x;
    }

    void GetCollisionShapeHalfBoxExtents3D(HWorld3D world, HCollisionShape3D handle, float* v)
    {
        const b3Vec3& s = ((Geometry*)handle)->m_Size;
        v[0] = s.x;
        v[1] = s.y;
        v[2] = s.z;
    }

    void GetCollisionShapeCapsuleRadiusHeight3D(HWorld3D world, HCollisionShape3D handle, float* r, float* half)
    {
        *r = ((Geometry*)handle)->m_Size.x;
        *half = ((Geometry*)handle)->m_Size.y;
    }

    void SetCollisionShapeRadius3D(HWorld3D world, HCollisionShape3D handle, float r)
    {
        ((Geometry*)handle)->m_Size.x = r;
    }

    struct RayQuery
    {
        HWorld3D                  m_World;
        const RayCastRequest*     m_Request;
        dmArray<RayCastResponse>* m_Results;
        float                     m_Scale;
        b3Pos                     m_Origin;
        b3Vec3                    m_Translation;
    };

    static void StoreRayHit(RayQuery* q, Body* body, b3Pos point, b3Vec3 normal, float fraction)
    {
        RayCastResponse r;
        r.m_Hit = true;
        r.m_Position = Point3(Vector(point) / q->m_Scale);
        r.m_Normal = Vector(normal);
        r.m_Fraction = fraction;
        r.m_CollisionObjectUserData = body->m_Data.m_UserData;
        r.m_CollisionObjectGroup = body->m_Data.m_Group;
        dmArray<RayCastResponse>& results = *q->m_Results;
        if (!q->m_Request->m_ReturnAllResults && !results.Empty())
        {
            results[0] = r;
        }
        else
        {
            if (results.Full())
            {
                results.SetCapacity(dmMath::Max(8U, 2U * results.Capacity()));
            }

            results.Push(r);
        }
    }

    struct MeshRayQuery
    {
        RayQuery* m_Ray;
        Body*     m_Body;
        b3Vec3    m_LocalOrigin;
        b3Vec3    m_LocalTranslation;
        int       m_ClosestTriangle;
    };

    // Box3D disables floating-point contraction. Round the products separately so
    // shared edges and endpoints agree with the native mesh ray cast.
    static b3Vec3 MeshRayCross(b3Vec3 a, b3Vec3 b)
    {
        b3Vec3 positive = { a.y * b.z, a.z * b.x, a.x * b.y };
        b3Vec3 negative = { a.z * b.y, a.x * b.z, a.y * b.x };
        return b3Sub(positive, negative);
    }

    static float MeshRayDot(b3Vec3 a, b3Vec3 b)
    {
        b3Vec3 terms = b3Mul(a, b);
        return terms.x + terms.y + terms.z;
    }

    static void RayCastMeshTriangle(const MeshRayQuery& mesh, b3Vec3 a, b3Vec3 b, b3Vec3 c)
    {
        b3Vec3 ab = b3Sub(b, a);
        b3Vec3 ac = b3Sub(c, a);
        b3Vec3 face_normal = MeshRayCross(ab, ac);
        float denominator = MeshRayDot(face_normal, mesh.m_LocalTranslation);
        if (denominator >= 0.0f)
        {
            return;
        }

        float fraction = MeshRayDot(face_normal, b3Sub(a, mesh.m_LocalOrigin)) / denominator;
        if (fraction <= 0.0f || fraction >= 1.0f)
        {
            return;
        }

        // Match Box3D's edge test. Adjacent triangles use the same midpoint on their shared edge.
        const b3Vec3 vertices[] = { a, b, c, a };
        for (int i = 0; i < 3; ++i)
        {
            b3Vec3 edge = b3Sub(vertices[i + 1], vertices[i]);
            b3Vec3 midpoint = b3MulSV(0.5f, b3Add(vertices[i], vertices[i + 1]));
            if (MeshRayDot(MeshRayCross(edge, b3Sub(midpoint, mesh.m_LocalOrigin)), mesh.m_LocalTranslation) < 0.0f)
            {
                return;
            }
        }

        b3Pos point = b3OffsetPos(mesh.m_Ray->m_Origin, b3MulSV(fraction, mesh.m_Ray->m_Translation));
        b3Vec3 normal = b3Body_GetWorldVector(mesh.m_Body->m_Id, b3Normalize(face_normal));
        StoreRayHit(mesh.m_Ray, mesh.m_Body, point, normal, fraction);
    }

    static bool ClipMeshRayAxis(float origin, float delta, float lo, float hi, double& entry, double& exit)
    {
        if (delta == 0.0f)
        {
            return lo <= origin && origin <= hi;
        }

        double t1 = ((double)lo - origin) / delta;
        double t2 = ((double)hi - origin) / delta;
        entry = dmMath::Max(entry, dmMath::Min(t1, t2));
        exit = dmMath::Min(exit, dmMath::Max(t1, t2));
        return entry <= exit;
    }

    static void RayCastMeshNode(const b3Mesh& mesh, const b3MeshNode* node, const MeshRayQuery& query)
    {
        b3Vec3 a = b3Mul(mesh.scale, node->lowerBound);
        b3Vec3 b = b3Mul(mesh.scale, node->upperBound);
        b3AABB bounds = { b3Min(a, b), b3Max(a, b) };
        bounds = b3AABB_Inflate(bounds, B3_LINEAR_SLOP);
        const b3Vec3& origin = query.m_LocalOrigin;
        const b3Vec3& delta = query.m_LocalTranslation;
        double entry = 0.0, exit = 1.0;
        if (!ClipMeshRayAxis(origin.x, delta.x, bounds.lowerBound.x, bounds.upperBound.x, entry, exit) ||
            !ClipMeshRayAxis(origin.y, delta.y, bounds.lowerBound.y, bounds.upperBound.y, entry, exit) ||
            !ClipMeshRayAxis(origin.z, delta.z, bounds.lowerBound.z, bounds.upperBound.z, entry, exit))
        {
            return;
        }

        // Box3D stores internal nodes in preorder and uses axis 3 for triangle leaves.
        if (node->data.asLeaf.type != 3)
        {
            RayCastMeshNode(mesh, node + 1, query);
            RayCastMeshNode(mesh, node + node->data.asNode.childOffset, query);
            return;
        }

        const b3MeshTriangle* triangles = b3GetMeshTriangles(mesh.data);
        const b3Vec3* vertices = b3GetMeshVertices(mesh.data);
        bool ccw = mesh.scale.x * mesh.scale.y * mesh.scale.z > 0;
        for (uint32_t i = 0; i < node->data.asLeaf.triangleCount; ++i)
        {
            int index = node->triangleOffset + i;
            if (index != query.m_ClosestTriangle)
            {
                const b3MeshTriangle& triangle = triangles[index];
                b3Vec3 v1 = b3Mul(mesh.scale, vertices[triangle.index1]);
                b3Vec3 v2 = b3Mul(mesh.scale, vertices[triangle.index2]);
                b3Vec3 v3 = b3Mul(mesh.scale, vertices[triangle.index3]);
                RayCastMeshTriangle(query, v1, ccw ? v2 : v3, ccw ? v3 : v2);
            }
        }
    }

    static float RayHit(b3ShapeId id, b3Pos point, b3Vec3 normal, float fraction, uint64_t material, int triangle, int child, void* ctx)
    {
        RayQuery* q = (RayQuery*)ctx;
        Body* body = Owner(q->m_World, id);
        if (!body || fraction <= 0.0f || fraction >= 1.0f || body->m_Data.m_Type == COLLISION_OBJECT_TYPE_TRIGGER || body->m_Data.m_UserData == q->m_Request->m_IgnoredUserData)
        {
            return -1.0f;
        }

        StoreRayHit(q, body, point, normal, fraction);
        if (!q->m_Request->m_ReturnAllResults)
        {
            return fraction;
        }

        // The native world cast reports only the closest triangle in each mesh.
        if (b3Shape_GetType(id) == b3_meshShape)
        {
            b3Mesh mesh = b3Shape_GetMesh(id);
            if (mesh.data->triangleCount > 1)
            {
                MeshRayQuery query = { q, body, b3Body_GetLocalPoint(body->m_Id, q->m_Origin), b3Body_GetLocalVector(body->m_Id, q->m_Translation), triangle };
                RayCastMeshNode(mesh, b3GetMeshNodes(mesh.data), query);
            }
        }

        return 1.0f;
    }

    static int CompareRayHits(const void* lhs, const void* rhs)
    {
        float a = ((const RayCastResponse*)lhs)->m_Fraction;
        float b = ((const RayCastResponse*)rhs)->m_Fraction;
        return (a > b) - (a < b);
    }

    void RayCast3D(HWorld3D world, const RayCastRequest& request, dmArray<RayCastResponse>& results)
    {
        results.SetSize(0);
        float scale = world->m_Context->m_Params.m_Scale;
        RayQuery q = { world, &request, &results, scale, Vec(Vector3(request.m_From) * scale), Vec((request.m_To - request.m_From) * scale) };
        b3QueryFilter f = b3DefaultQueryFilter();
        f.maskBits = request.m_Mask;
        if (b3LengthSquared(q.m_Translation) > 0)
        {
            b3World_CastRay(world->m_Id, q.m_Origin, q.m_Translation, f, RayHit, &q);
        }

        if (results.Size() > 1)
        {
            qsort(results.Begin(), results.Size(), sizeof(RayCastResponse), CompareRayHits);
        }
    }

    bool RequestRayCast3D(HWorld3D world, const RayCastRequest& request)
    {
        if (world->m_Rays.Full() || lengthSqr(request.m_To - request.m_From) == 0.0f)
        {
            return false;
        }

        world->m_Rays.Push(request);
        // Asynchronous ray casts deliver one response per request.
        world->m_Rays.Back().m_ReturnAllResults = 0;
        return true;
    }

    struct ComponentEvents
    {
        const StepWorldContext* m_Step;
        Body*                   m_Source;
        CollisionCallback       m_Collision;
        ContactPointCallback    m_Contact;
        float                   m_InvScale;
        float                   m_MinImpulse;
    };

    static void ReportCollision(ComponentEvents& events, Body* a, Body* b)
    {
        Body* other = a == events.m_Source ? b : a;
        uint64_t sequence = a->m_World->m_CollisionSequence;
        if (events.m_Collision && other->m_CollisionSequence != sequence && (a->m_Data.m_EventCollision || b->m_Data.m_EventCollision))
        {
            other->m_CollisionSequence = sequence;
            if (!events.m_Collision(a->m_Data.m_UserData, a->m_Data.m_Group, b->m_Data.m_UserData, b->m_Data.m_Group, events.m_Step->m_CollisionUserData))
            {
                events.m_Collision = 0;
            }
        }
    }

    static void ReportPoint(ComponentEvents& events, Body* a, Body* b, b3Pos positionA, b3Pos positionB, b3Vec3 normal, float separation, float impulse, float approach)
    {
        ReportCollision(events, a, b);
        if (!events.m_Contact || !(a->m_Data.m_EventContact || b->m_Data.m_EventContact))
        {
            return;
        }

        ContactPoint point;
        point.m_PositionA = Point3(Vector(positionA) * events.m_InvScale);
        point.m_PositionB = Point3(Vector(positionB) * events.m_InvScale);
        point.m_Normal = Vector(normal);
        point.m_Distance = dmMath::Max(0.0f, -separation * events.m_InvScale);
        point.m_AppliedImpulse = impulse * events.m_InvScale;
        point.m_RelativeVelocity = Vector(b3Sub(b3Body_GetWorldPointVelocity(a->m_Id, positionA), b3Body_GetWorldPointVelocity(b->m_Id, positionB))) * events.m_InvScale;
        if (approach > 0)
        {
            point.m_RelativeVelocity += point.m_Normal * (approach * events.m_InvScale - dot(point.m_RelativeVelocity, point.m_Normal));
        }

        point.m_UserDataA = a->m_Data.m_UserData;
        point.m_UserDataB = b->m_Data.m_UserData;
        point.m_GroupA = a->m_Data.m_Group;
        point.m_GroupB = b->m_Data.m_Group;
        point.m_MassA = a->m_Data.m_Mass;
        point.m_MassB = b->m_Data.m_Mass;
        if (!events.m_Contact(point, events.m_Step->m_ContactPointUserData))
        {
            events.m_Contact = 0;
        }
    }

    static void ReportDynamicContacts(ComponentEvents& events, Body* body)
    {
        int capacity = b3Body_GetContactCapacity(body->m_Id);
        if (!capacity)
        {
            return;
        }

        dmArray<b3ContactData>& contacts = body->m_World->m_Contacts;
        if ((uint32_t)capacity > contacts.Capacity())
        {
            contacts.SetCapacity(capacity);
        }

        contacts.SetSize(b3Body_GetContactData(body->m_Id, contacts.Begin(), capacity));
        for (uint32_t i = 0; i < contacts.Size() && (events.m_Collision || events.m_Contact); ++i)
        {
            const b3ContactData& data = contacts[i];
            Body* a = Owner(body->m_World, data.shapeIdA);
            Body* b = Owner(body->m_World, data.shapeIdB);
            if (!a || !b)
            {
                continue;
            }

            Body* other = a == body ? b : a;
            if ((other->m_Data.m_Type == COLLISION_OBJECT_TYPE_DYNAMIC && other->m_Id.index1 < body->m_Id.index1) ||
                (!b3Body_IsAwake(a->m_Id) && !b3Body_IsAwake(b->m_Id)))
            {
                continue;
            }

            b3Pos centerA = b3Body_GetWorldCenter(a->m_Id);
            b3Pos centerB = b3Body_GetWorldCenter(b->m_Id);
            for (int j = 0; j < data.manifoldCount; ++j)
            {
                const b3Manifold& manifold = data.manifolds[j];
                if (events.m_MinImpulse > 0)
                {
                    float max_impulse = 0;
                    for (int k = 0; k < manifold.pointCount; ++k)
                    {
                        max_impulse = dmMath::Max(max_impulse, manifold.points[k].totalNormalImpulse);
                    }

                    if (max_impulse < events.m_MinImpulse)
                    {
                        continue;
                    }
                }

                for (int k = 0; k < manifold.pointCount; ++k)
                {
                    const b3ManifoldPoint& p = manifold.points[k];
                    // A speculative contact may have resolved before the final solver substep.
                    if (p.separation > 0 && p.totalNormalImpulse == 0)
                    {
                        continue;
                    }

                    ReportPoint(events, a, b, b3OffsetPos(centerA, p.anchorA), b3OffsetPos(centerB, p.anchorB), manifold.normal, p.separation, p.normalImpulse, -p.normalVelocity);
                }
            }
        }
    }

    static void ReportLocalManifold(ComponentEvents& events, Body* a, Body* b, b3WorldTransform frame, const b3LocalManifold& manifold)
    {
        if (!manifold.pointCount)
        {
            return;
        }

        b3Vec3 normal = b3RotateVector(frame.q, manifold.normal);
        for (int i = 0; i < manifold.pointCount; ++i)
        {
            const b3LocalManifoldPoint& p = manifold.points[i];
            if (p.separation > 0)
            {
                continue;
            }

            b3Pos mid = b3TransformWorldPoint(frame, p.point);
            b3Vec3 offset = b3MulSV(0.5f * p.separation, normal);
            ReportPoint(events, a, b, b3OffsetPos(mid, b3Neg(offset)), b3OffsetPos(mid, offset), normal, p.separation, 0, 0);
        }
    }

    struct ShapeQuery
    {
        ComponentEvents* m_Events;
        b3ShapeId        m_Shape;
    };

    struct MeshQuery
    {
        ComponentEvents* m_Events;
        Body*            m_MeshBody;
        b3ShapeId        m_Convex;
        b3Transform      m_MeshToConvex;
        b3WorldTransform m_Frame;
    };

    static bool ReportTriangle(b3Vec3 a, b3Vec3 b, b3Vec3 c, int, void* context)
    {
        MeshQuery& query = *(MeshQuery*)context;
        b3Vec3 triangle[] = { b3TransformPoint(query.m_MeshToConvex, a), b3TransformPoint(query.m_MeshToConvex, b), b3TransformPoint(query.m_MeshToConvex, c) };
        b3LocalManifoldPoint points[B3_MAX_MANIFOLD_POINTS];
        b3LocalManifold manifold = {};
        manifold.points = points;
        switch (b3Shape_GetType(query.m_Convex))
        {
            case b3_sphereShape:
            {
                b3Sphere sphere = b3Shape_GetSphere(query.m_Convex);
                b3CollideTriangleAndSphere(&manifold, B3_MAX_MANIFOLD_POINTS, triangle, &sphere);
                break;
            }
            case b3_capsuleShape:
            {
                b3Capsule capsule = b3Shape_GetCapsule(query.m_Convex);
                b3SimplexCache cache = {};
                b3CollideTriangleAndCapsule(&manifold, B3_MAX_MANIFOLD_POINTS, triangle, &capsule, &cache);
                break;
            }
            case b3_hullShape:
            {
                b3SATCache cache = {};
                b3CollideTriangleAndHull(&manifold, B3_MAX_MANIFOLD_POINTS, triangle[0], triangle[1], triangle[2], b3Shape_GetHull(query.m_Convex), &cache, false);
                break;
            }
            default:
            {
                return true;
            }
        }

        ReportLocalManifold(*query.m_Events, query.m_MeshBody, query.m_Events->m_Source, query.m_Frame, manifold);
        return query.m_Events->m_Collision || query.m_Events->m_Contact;
    }

    // Box3D solves contacts with a dynamic body. Defold also reports contacts between authored kinematic and static objects.
    static bool ReportKinematicContact(b3ShapeId id, void* context)
    {
        ShapeQuery& query = *(ShapeQuery*)context;
        ComponentEvents& events = *query.m_Events;
        Body* body = events.m_Source;
        Body* other = Owner(body->m_World, id);
        if (!other || other == body || other->m_Data.m_Type == COLLISION_OBJECT_TYPE_DYNAMIC || other->m_Data.m_Type == COLLISION_OBJECT_TYPE_TRIGGER ||
            (other->m_Data.m_Type == COLLISION_OBJECT_TYPE_KINEMATIC && other->m_Id.index1 < body->m_Id.index1))
        {
            return true;
        }

        bool report_collision = events.m_Collision && (body->m_Data.m_EventCollision || other->m_Data.m_EventCollision);
        bool report_contact = events.m_Contact && (body->m_Data.m_EventContact || other->m_Data.m_EventContact);
        if (!report_collision && !report_contact)
        {
            return true;
        }

        struct ContactShape
        {
            Body*       m_Body;
            b3ShapeId   m_Id;
            b3ShapeType m_Type;
        };
        ContactShape a = { body, query.m_Shape, b3Shape_GetType(query.m_Shape) };
        ContactShape b = { other, id, b3Shape_GetType(id) };
        // The narrow phase takes mesh before hull before capsule before sphere.
        if (b.m_Type == b3_meshShape || b.m_Type == b3_hullShape || (b.m_Type == b3_capsuleShape && a.m_Type == b3_sphereShape))
        {
            ContactShape swap = a;
            a = b;
            b = swap;
        }

        b3WorldTransform xfA = b3Body_GetTransform(a.m_Body->m_Id);
        b3WorldTransform xfB = b3Body_GetTransform(b.m_Body->m_Id);
        if (a.m_Type == b3_meshShape)
        {
            MeshQuery mesh_query = { &events, a.m_Body, b.m_Id, b3InvMulWorldTransforms(xfB, xfA), xfB };
            b3Mesh mesh = b3Shape_GetMesh(a.m_Id);
            b3AABB bounds = b3AABB_Transform(b3InvMulWorldTransforms(xfA, b3WorldTransform_identity), b3Shape_GetAABB(b.m_Id));
            b3QueryMesh(&mesh, bounds, ReportTriangle, &mesh_query);
        }
        else
        {
            b3Transform relative = b3InvMulWorldTransforms(xfA, xfB);
            b3LocalManifoldPoint points[B3_MAX_MANIFOLD_POINTS];
            b3LocalManifold manifold = {};
            manifold.points = points;
            b3SimplexCache simplex = {};
            if (b.m_Type == b3_sphereShape)
            {
                b3Sphere sphere = b3Shape_GetSphere(b.m_Id);
                if (a.m_Type == b3_hullShape)
                {
                    b3CollideHullAndSphere(&manifold, B3_MAX_MANIFOLD_POINTS, b3Shape_GetHull(a.m_Id), &sphere, relative, &simplex);
                }
                else if (a.m_Type == b3_capsuleShape)
                {
                    b3Capsule capsule = b3Shape_GetCapsule(a.m_Id);
                    b3CollideCapsuleAndSphere(&manifold, B3_MAX_MANIFOLD_POINTS, &capsule, &sphere, relative);
                }
                else
                {
                    b3Sphere first = b3Shape_GetSphere(a.m_Id);
                    b3CollideSpheres(&manifold, B3_MAX_MANIFOLD_POINTS, &first, &sphere, relative);
                }
            }
            else if (b.m_Type == b3_capsuleShape)
            {
                b3Capsule capsule = b3Shape_GetCapsule(b.m_Id);
                if (a.m_Type == b3_hullShape)
                {
                    b3CollideHullAndCapsule(&manifold, B3_MAX_MANIFOLD_POINTS, b3Shape_GetHull(a.m_Id), &capsule, relative, &simplex);
                }
                else
                {
                    b3Capsule first = b3Shape_GetCapsule(a.m_Id);
                    b3CollideCapsules(&manifold, B3_MAX_MANIFOLD_POINTS, &first, &capsule, relative);
                }
            }
            else
            {
                b3SATCache cache = {};
                b3CollideHulls(&manifold, B3_MAX_MANIFOLD_POINTS, b3Shape_GetHull(a.m_Id), b3Shape_GetHull(b.m_Id), relative, &cache);
            }

            ReportLocalManifold(events, a.m_Body, b.m_Body, xfA, manifold);
        }

        return events.m_Collision || events.m_Contact;
    }

    static void ReportSensorOverlap(ComponentEvents& events, Body* other)
    {
        Body* body = events.m_Source;
        if (events.m_MinImpulse == 0)
        {
            ReportCollision(events, body, other);
        }

        if (body->m_World->m_TriggerOverlaps.m_TriggerOverlapCapacity && (body->m_Data.m_EventTrigger || other->m_Data.m_EventTrigger))
        {
            OverlapCacheAddData data;
            data.m_ObjectA = (uint64_t)body;
            data.m_ObjectB = (uint64_t)other;
            data.m_UserDataA = body->m_Data.m_UserData;
            data.m_UserDataB = other->m_Data.m_UserData;
            data.m_GroupA = body->m_Data.m_Group;
            data.m_GroupB = other->m_Data.m_Group;
            data.m_TriggerEnteredCallback = events.m_Step->m_TriggerEnteredCallback;
            data.m_TriggerEnteredUserData = events.m_Step->m_TriggerEnteredUserData;
            OverlapCacheAdd(&body->m_World->m_TriggerOverlaps, data);
        }
    }

    static bool ReportSensorMesh(b3ShapeId id, void* context)
    {
        if (b3Shape_GetType(id) != b3_meshShape)
        {
            return true;
        }

        ShapeQuery& query = *(ShapeQuery*)context;
        Body* body = query.m_Events->m_Source;
        Body* other = Owner(body->m_World, id);
        if (!other)
        {
            return true;
        }

        b3Mesh mesh = b3Shape_GetMesh(id);
        b3Transform relative = b3InvMulWorldTransforms(b3Body_GetTransform(body->m_Id), b3Body_GetTransform(other->m_Id));
        bool overlaps;
        switch (b3Shape_GetType(query.m_Shape))
        {
            case b3_sphereShape:
            {
                b3Sphere sphere = b3Shape_GetSphere(query.m_Shape);
                b3ShapeProxy proxy = { &sphere.center, 1, sphere.radius };
                overlaps = b3OverlapMesh(&mesh, relative, &proxy);
                break;
            }
            case b3_capsuleShape:
            {
                b3Capsule capsule = b3Shape_GetCapsule(query.m_Shape);
                b3ShapeProxy proxy = { &capsule.center1, 2, capsule.radius };
                overlaps = b3OverlapMesh(&mesh, relative, &proxy);
                break;
            }
            case b3_hullShape:
            {
                const b3HullData* hull = b3Shape_GetHull(query.m_Shape);
                b3ShapeProxy proxy = { b3GetHullPoints(hull), hull->vertexCount, 0 };
                overlaps = b3OverlapMesh(&mesh, relative, &proxy);
                break;
            }
            default:
            {
                return true;
            }
        }

        if (overlaps)
        {
            ReportSensorOverlap(*query.m_Events, other);
        }

        return true;
    }

    static void ReportSensor(ComponentEvents& events, Body* body, b3ShapeId sensor)
    {
        HWorld3D world = body->m_World;
        // Box3D's sensor visitor list only contains convex shapes.
        if (world->m_MeshShapeCount)
        {
            b3Filter sensor_filter = b3Shape_GetFilter(sensor);
            b3QueryFilter filter = b3DefaultQueryFilter();
            filter.categoryBits = sensor_filter.categoryBits;
            filter.maskBits = sensor_filter.maskBits;
            ShapeQuery query = { &events, sensor };
            b3World_OverlapAABB(world->m_Id, b3Shape_GetAABB(sensor), filter, ReportSensorMesh, &query);
        }

        int capacity = b3Shape_GetSensorCapacity(sensor);
        if (!capacity)
        {
            return;
        }

        if ((uint32_t)capacity > world->m_Visitors.Capacity())
        {
            world->m_Visitors.SetCapacity(capacity);
        }

        world->m_Visitors.SetSize(b3Shape_GetSensorData(sensor, world->m_Visitors.Begin(), capacity));
        for (uint32_t i = 0; i < world->m_Visitors.Size(); ++i)
        {
            b3ShapeId visitor = world->m_Visitors[i];
            if (!b3Shape_IsValid(visitor))
            {
                continue;
            }

            Body* other = Owner(world, visitor);
            if (!other || (other->m_Data.m_Type == COLLISION_OBJECT_TYPE_TRIGGER && other->m_Id.index1 < body->m_Id.index1))
            {
                continue;
            }

            ReportSensorOverlap(events, other);
        }
    }

    static void ReportEvents(HWorld3D world, const StepWorldContext& step)
    {
        float scale = world->m_Context->m_Params.m_Scale;
        ComponentEvents events = { &step, 0, step.m_CollisionCallback, step.m_ContactPointCallback, 1.0f / scale, world->m_Context->m_Params.m_ContactImpulseLimit * scale };
        OverlapCacheReset(&world->m_TriggerOverlaps);
        for (uint32_t i = 0; i < world->m_Bodies.Size(); ++i)
        {
            Body* body = world->m_Bodies[i];
            if (!body || !b3Body_IsEnabled(body->m_Id))
            {
                continue;
            }

            events.m_Source = body;
            ++world->m_CollisionSequence;
            if (body->m_Data.m_Type == COLLISION_OBJECT_TYPE_TRIGGER)
            {
                for (uint32_t j = 0; j < body->m_Shapes.Size(); ++j)
                {
                    ReportSensor(events, body, body->m_Shapes[j].m_Id);
                }
            }
            else if (events.m_Collision || events.m_Contact)
            {
                if (body->m_Data.m_Type == COLLISION_OBJECT_TYPE_DYNAMIC)
                {
                    ReportDynamicContacts(events, body);
                }
                else if (body->m_Data.m_Type == COLLISION_OBJECT_TYPE_KINEMATIC && events.m_MinImpulse == 0)
                {
                    b3QueryFilter filter = b3DefaultQueryFilter();
                    filter.categoryBits = body->m_Data.m_Group;
                    filter.maskBits = body->m_Data.m_Mask;
                    for (uint32_t j = 0; j < body->m_Shapes.Size(); ++j)
                    {
                        ShapeQuery query = { &events, body->m_Shapes[j].m_Id };
                        b3World_OverlapAABB(world->m_Id, b3Shape_GetAABB(query.m_Shape), filter, ReportKinematicContact, &query);
                    }
                }
            }
        }

        OverlapCachePruneData data;
        data.m_TriggerExitedCallback = step.m_TriggerExitedCallback;
        data.m_TriggerExitedUserData = step.m_TriggerExitedUserData;
        OverlapCachePrune(&world->m_TriggerOverlaps, data);
    }

    static void SyncInputs(HWorld3D world, float dt)
    {
        if (!world->m_Params.m_GetWorldTransformCallback && !world->m_Params.m_GetWorldMatrixCallback)
        {
            return;
        }

        const float max_translation = dt * b3World_GetMaximumLinearSpeed(world->m_Id);
        const float min_rotation_dot = cosf(0.5f * B3_MAX_ROTATION);
        for (uint32_t i = 0; i < world->m_Bodies.Size(); ++i)
        {
            Body* body = world->m_Bodies[i];
            if (!body)
            {
                continue;
            }

            bool dynamic = body->m_Data.m_Type == COLLISION_OBJECT_TYPE_DYNAMIC;
            if (body->m_Data.m_Type == COLLISION_OBJECT_TYPE_STATIC || (dynamic && !world->m_Context->m_Params.m_AllowDynamicTransforms) || !b3Body_IsEnabled(body->m_Id))
            {
                continue;
            }

            b3Matrix3 basis;
            b3WorldTransform pose = ReadBodyTransform(body, &basis);
            b3WorldTransform old = b3Body_GetTransform(body->m_Id);
            float distance_squared = b3DistanceSquared(old.p, pose.p);
            float rotation_dot = fabsf(b3DotQuat(old.q, pose.q));
            bool kinematic = body->m_Data.m_Type == COLLISION_OBJECT_TYPE_KINEMATIC;
            if (distance_squared > 1e-12f || rotation_dot < 0.9999999f)
            {
                if (kinematic && distance_squared <= max_translation * max_translation && rotation_dot >= min_rotation_dot)
                {
                    if (world->m_KinematicTargets.Full())
                    {
                        world->m_KinematicTargets.SetCapacity(dmMath::Max(16U, world->m_KinematicTargets.Capacity() * 2U));
                    }

                    KinematicTarget target = { body->m_Id, pose };
                    world->m_KinematicTargets.Push(target);
                }
                else
                {
                    // A kinematic target beyond Box3D's step limits is a teleport.
                    b3Body_SetTransform(body->m_Id, pose.p, pose.q);
                }

                b3Body_SetAwake(body->m_Id, true);
            }

            if (kinematic)
            {
                b3Body_SetTargetTransform(body->m_Id, pose, dt, true);
            }

            if (world->m_Context->m_Params.m_AllowDynamicTransforms && !SameBasis(basis, body->m_ShapeBasis))
            {
                body->m_ShapeBasis = basis;
                RefreshCollisionShape3D(world, body);
            }
        }
    }

    static void DrawBounds(b3AABB box, b3HexColor color, void* user_data)
    {
        HContext3D context = (HContext3D)user_data;
        const Vector3 lo = Vector(box.lowerBound) / context->m_Params.m_Scale;
        const Vector3 hi = Vector(box.upperBound) / context->m_Params.m_Scale;
        Point3 corners[8], edges[24];
        for (int i = 0; i < 8; ++i)
        {
            corners[i] = Point3(i & 1 ? hi.getX() : lo.getX(), i & 2 ? hi.getY() : lo.getY(), i & 4 ? hi.getZ() : lo.getZ());
        }

        int n = 0;
        for (int i = 0; i < 8; ++i)
        {
            for (int bit = 1; bit <= 4; bit *= 2)
            {
                if (!(i & bit))
                {
                    edges[n++] = corners[i];
                    edges[n++] = corners[i | bit];
                }
            }
        }

        Vector4 rgba(((color >> 16) & 255) / 255.0f, ((color >> 8) & 255) / 255.0f, (color & 255) / 255.0f, context->m_Debug.m_Alpha);
        context->m_Debug.m_DrawLines(edges, n, rgba, context->m_Debug.m_UserData);
    }

    void StepWorld3D(HWorld3D world, const StepWorldContext& step)
    {
        if (step.m_DT > 0)
        {
            SyncInputs(world, step.m_DT);
            {
                DM_PROFILE("Box3D.Step");
                b3World_Step(world->m_Id, step.m_DT, world->m_Context->m_Substeps);
            }
            // Box3D approximates target motion. Keep the authored pose for contacts and ray casts.
            for (uint32_t i = 0; i < world->m_KinematicTargets.Size(); ++i)
            {
                const KinematicTarget& target = world->m_KinematicTargets[i];
                b3WorldTransform actual = b3Body_GetTransform(target.m_Body);
                if (b3DistanceSquared(actual.p, target.m_Pose.p) > 1e-12f || b3LengthSquared(b3InvMulQuat(actual.q, target.m_Pose.q).v) > 1e-12f)
                {
                    b3Body_SetTransform(target.m_Body, target.m_Pose.p, target.m_Pose.q);
                }
            }

            world->m_KinematicTargets.SetSize(0);
            b3BodyEvents moved = b3World_GetBodyEvents(world->m_Id);
            for (int i = 0; world->m_Params.m_SetWorldTransformCallback && i < moved.moveCount; ++i)
            {
                const b3BodyMoveEvent& e = moved.moveEvents[i];
                Body* body = GetComponentBody(world, e.bodyId);
                if (body && body->m_Data.m_Type == COLLISION_OBJECT_TYPE_DYNAMIC)
                {
                    world->m_Params.m_SetWorldTransformCallback(body->m_Data.m_UserData, Point3(Vector(e.transform.p) / world->m_Context->m_Params.m_Scale), Rotation(e.transform.q));
                }
            }

            ++world->m_Step;
            {
                DM_PROFILE("Box3D.Events");
                ReportEvents(world, step);
            }
        }

        for (uint32_t i = 0; i < world->m_Rays.Size(); ++i)
        {
            RayCastRequest& ray = world->m_Rays[i];
            dmArray<RayCastResponse> results;
            RayCast3D(world, ray, results);
            RayCastResponse miss;
            if (step.m_RayCastCallback)
            {
                step.m_RayCastCallback(results.Empty() ? miss : results[0], ray, step.m_RayCastUserData);
            }
        }

        world->m_Rays.SetSize(0);
        if (world->m_DrawDebug && world->m_Context->m_Debug.m_DrawLines)
        {
            b3DebugDraw draw = b3DefaultDebugDraw();
            draw.drawBounds = true;
            draw.drawShapes = false;
            draw.DrawBoundsFcn = DrawBounds;
            draw.context = world->m_Context;
            b3World_Draw(world->m_Id, &draw, UINT64_MAX);
        }
    }

    void SetDrawDebug3D(HWorld3D world, bool enabled)
    {
        world->m_DrawDebug = enabled;
    }

    void SetDebugCallbacks3D(HContext3D context, const DebugCallbacks& callbacks)
    {
        context->m_Debug = callbacks;
    }

}
