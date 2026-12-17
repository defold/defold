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
#include <float.h>
#include <stdlib.h>
#include "iblc_private.h"

namespace dmIblc
{
    // Integrate the nine real SH basis polynomials over each panorama texel.
    // With y = cos(theta), the solid angle is d(phi) d(y). Separating longitude
    // and latitude avoids per-pixel trigonometry and integrates even a 2x1 sky.
    struct Longitude
    {
        double m_Cos, m_Sin, m_Cos2, m_Sin2;
    };

    Result ProjectDiffuseSH(const Image& panorama, float* coefficients)
    {
        const double pi = 3.14159265358979323846;
        const double step = 2.0 * pi / panorama.m_Width;
        Longitude* columns = (Longitude*)malloc(panorama.m_Width * sizeof(Longitude));
        if (!columns)
        {
            return RESULT_OUT_OF_MEMORY;
        }

        const double first = 2 * sin(step * 0.5);
        const double second = sin(step);
        for (uint32_t x = 0; x < panorama.m_Width; ++x)
        {
            double phi = (x + 0.5) * step - pi;
            columns[x].m_Cos = first * cos(phi);
            columns[x].m_Sin = first * sin(phi);
            columns[x].m_Cos2 = second * cos(2 * phi);
            columns[x].m_Sin2 = second * sin(2 * phi);
        }

        double sum[9][3] = {};
        for (uint32_t row = 0; row < panorama.m_Height; ++row)
        {
            double moments[3][5] = {};
            const float* pixel = panorama.m_Data + row * panorama.m_Width * 4;
            for (uint32_t x = 0; x < panorama.m_Width; ++x, pixel += 4)
            {
                for (uint32_t c = 0; c < 3; ++c)
                {
                    moments[c][0] += pixel[c];
                    moments[c][1] += pixel[c] * columns[x].m_Cos;
                    moments[c][2] += pixel[c] * columns[x].m_Sin;
                    moments[c][3] += pixel[c] * columns[x].m_Cos2;
                    moments[c][4] += pixel[c] * columns[x].m_Sin2;
                }
            }

            // Integrals over the row of 1, y, y^2, radius, y*radius and radius^2.
            double a = pi * row / panorama.m_Height, b = pi * (row + 1) / panorama.m_Height;
            double top = cos(a), bottom = cos(b), ra = sin(a), rb = sin(b);
            double dy = top - bottom;
            double y = (top * top - bottom * bottom) / 2;
            double yy = (top * top * top - bottom * bottom * bottom) / 3;
            double r = (b - a + ra * top - rb * bottom) / 2;
            double yr = (rb * rb * rb - ra * ra * ra) / 3;
            double rr = dy - yy;
            for (uint32_t c = 0; c < 3; ++c)
            {
                const double* m = moments[c];
                double dc = m[0] * step;
                sum[0][c] += dc * dy;
                sum[1][c] += dc * y;
                sum[2][c] += m[2] * r;
                sum[3][c] += m[1] * r;
                sum[4][c] += m[1] * yr;
                sum[5][c] += m[2] * yr;
                sum[6][c] += 1.5 * (dc - m[3]) * rr - dc * dy;
                sum[7][c] += 0.5 * m[4] * rr;
                sum[8][c] += 0.5 * (dc + m[3]) * rr - dc * yy;
            }
        }

        free(columns);
        // Squared basis normalization times the Lambertian E/pi band weights
        // (1, 2/3, 1/4). The shader only evaluates the polynomials in iblc.h.
        const double scale[] = { 1, 2, 2, 2, 15.0 / 4, 15.0 / 4, 5.0 / 16, 15.0 / 4, 15.0 / 16 };
        for (uint32_t i = 0; i < 9; ++i)
        {
            for (uint32_t c = 0; c < 3; ++c)
            {
                double value = sum[i][c] * scale[i] / (4 * pi);
                if (fabs(value) > FLT_MAX)
                {
                    return RESULT_IMAGE_ERROR;
                }

                coefficients[i * 3 + c] = (float)value;
            }
        }

        return RESULT_OK;
    }

}
