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

#ifndef DM_PHYSICS_BOX2D_POLYGON_H
#define DM_PHYSICS_BOX2D_POLYGON_H

#include <float.h>
#include <dlib/log.h>

#if defined(DM_PHYSICS_BOX2D_V3)
#include <box2d/collision.h>
#else
#include <Box2D/Common/b2Math.h>
#endif

namespace dmPhysics
{
#if defined(DM_PHYSICS_BOX2D_V3)
    static const uint32_t MAX_POLYGON_VERTICES = B2_MAX_POLYGON_VERTICES;
#else
    static const uint32_t MAX_POLYGON_VERTICES = b2_maxPolygonVertices;
#endif

    // Match the reference point used by each Box2D centroid calculation, including its rounding.
    static bool ValidatePolygon2D(const b2Vec2* vertices, uint32_t count)
    {
#if defined(DM_PHYSICS_BOX2D_V3)
        const b2Vec2 origin = vertices[0];
#else
        const b2Vec2 origin(0.0f, 0.0f);
#endif
        float area = 0.0f;
        for (uint32_t i = 0; i < count; ++i)
        {
            const b2Vec2& a = vertices[i];
            const b2Vec2& b = vertices[i + 1 < count ? i + 1 : 0];
            const b2Vec2 edge = b - a;
            if (b2Dot(edge, edge) <= FLT_EPSILON * FLT_EPSILON)
            {
                dmLogError("Invalid 2D convex shape. Adjacent vertices coincide or are too close together.");
                return false;
            }

            area += 0.5f * b2Cross(a - origin, b - origin);
        }

        if (area > FLT_EPSILON)
        {
            return true;
        }

        if (area < -FLT_EPSILON)
        {
            dmLogError("Invalid 2D convex shape. List the vertices in counterclockwise order in the XY plane.");
        }
        else
        {
            dmLogError("Invalid 2D convex shape. The polygon area is zero or too small after scaling.");
        }

        return false;
    }

    static bool PreparePolygonVertices2D(b2Vec2* out, const float* vertices, uint32_t count, float scale)
    {
        if (count < 3 || count > MAX_POLYGON_VERTICES)
        {
            dmLogError("Invalid 2D polygon vertex count %u. Expected 3 to %u vertices.", count, MAX_POLYGON_VERTICES);
            return false;
        }

        for (uint32_t i = 0; i < count; ++i)
        {
            out[i].x = vertices[2 * i] * scale;
            out[i].y = vertices[2 * i + 1] * scale;
        }

        return ValidatePolygon2D(out, count);
    }

}

#endif // DM_PHYSICS_BOX2D_POLYGON_H
