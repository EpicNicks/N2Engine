#pragma once

#include <cmath>
#include <cstddef>

#include <math/Vector4.hpp>
#include <renderer/common/RenderTypes.hpp>

#include "engine/Camera.hpp"
#include "engine/ecs/BuiltIn.hpp"

// What drawing entities needs of one instance's matrix (Crowd, EntityLooks). Inline: it runs for every entity and frame.
namespace N2Engine::Rendering::InstanceModel
{
    /// The matrix of a place, for a rotation of any length, as systems let it drift. False, with a matrix of zeros, when a
    /// number of it is not finite: there is nothing to see, and nothing that spoils a box or the renderer's arithmetic.
    inline bool Write(const ECS::Position &at, const ECS::Rotation &q, const ECS::Scale &scale,
                      Renderer::Common::MeshInstance &instance)
    {
        const float square = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
        const float s = square > 0.0f ? 2.0f / square : 0.0f;
        const float rotation[9] = {
            1.0f - s * (q.y * q.y + q.z * q.z), s * (q.x * q.y - q.z * q.w), s * (q.x * q.z + q.y * q.w),
            s * (q.x * q.y + q.z * q.w), 1.0f - s * (q.x * q.x + q.z * q.z), s * (q.y * q.z - q.x * q.w),
            s * (q.x * q.z - q.y * q.w), s * (q.y * q.z + q.x * q.w), 1.0f - s * (q.x * q.x + q.y * q.y)};
        const float scaling[3] = {scale.x, scale.y, scale.z};
        const float place[3] = {at.x, at.y, at.z};
        bool finite = true;
        for (std::size_t row = 0; row < 3; ++row)
        {
            float *out = instance.model + row * 4;
            for (std::size_t column = 0; column < 3; ++column)
            {
                out[column] = rotation[row * 3 + column] * scaling[column];
                finite = finite && std::isfinite(out[column]);
            }
            out[3] = place[row];
            finite = finite && std::isfinite(place[row]);
        }
        if (!finite)
        {
            for (float &number : instance.model)
            {
                number = 0.0f;
            }
        }
        return finite;
    }

    inline void SetColor(Renderer::Common::MeshInstance &instance, const ECS::Tint &tint)
    {
        instance.color[0] = tint.r;
        instance.color[1] = tint.g;
        instance.color[2] = tint.b;
        instance.color[3] = tint.a;
    }

    /// The box in the world around a box (its middle and half its size) in the mesh's space
    inline void WorldBox(const Renderer::Common::MeshInstance &instance, const float (&centre)[3], const float (&half)[3],
                         float (&middle)[3], float (&reach)[3])
    {
        for (std::size_t row = 0; row < 3; ++row)
        {
            const float *m = instance.model + row * 4;
            middle[row] = m[0] * centre[0] + m[1] * centre[1] + m[2] * centre[2] + m[3];
            reach[row] = std::abs(m[0]) * half[0] + std::abs(m[1]) * half[1] + std::abs(m[2]) * half[2];
        }
    }

    /// False when nothing of the box is in view
    inline bool MayBeInView(const Frustum &frustum, const float (&middle)[3], const float (&reach)[3])
    {
        for (const Math::Vector4 &plane : frustum.planes)
        {
            const float towards = plane.x * middle[0] + plane.y * middle[1] + plane.z * middle[2];
            const float extent = std::abs(plane.x) * reach[0] + std::abs(plane.y) * reach[1] + std::abs(plane.z) * reach[2];
            // Rounding must not hide what just touches the edge; a NaN hides nothing (the comparison is false)
            const float slack = 1e-5f * (std::abs(towards) + std::abs(plane.w) + extent);
            if (towards + plane.w + extent < -slack)
            {
                return false;
            }
        }
        return true;
    }
}
