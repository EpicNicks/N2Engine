#include "engine/animation/Skinning.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace N2Engine::Animation
{
    namespace
    {
        void Turn(const JointMatrix &m, const float (&from)[3], float (&to)[3])
        {
            const float x = m[0] * from[0] + m[1] * from[1] + m[2] * from[2];
            const float y = m[4] * from[0] + m[5] * from[1] + m[6] * from[2];
            const float z = m[8] * from[0] + m[9] * from[1] + m[10] * from[2];
            const float square = x * x + y * y + z * z;
            // A mesh without normals or tangents has zeros
            const float scale = square > 0.0f ? 1.0f / std::sqrt(square) : 0.0f;
            to[0] = x * scale;
            to[1] = y * scale;
            to[2] = z * scale;
        }
    }

    BoundingBox SkinVertices(const std::span<const Renderer::Common::Vertex> source,
                             const std::span<const Rendering::SkinWeights> weights, const std::span<const JointMatrix> joints,
                             const std::span<Renderer::Common::Vertex> target, const std::size_t begin, const std::size_t end)
    {
        constexpr float kMost = std::numeric_limits<float>::max();
        float low[3] = {kMost, kMost, kMost};
        float high[3] = {-kMost, -kMost, -kMost};
        for (std::size_t i = begin; i < end; ++i)
        {
            const Rendering::SkinWeights &vertex = weights[i];
            JointMatrix m{};
            for (std::size_t influence = 0; influence < 4; ++influence)
            {
                const float weight = vertex.weights[influence];
                if (weight == 0.0f)
                {
                    continue;
                }
                const JointMatrix &joint = joints[vertex.joints[influence]];
                for (std::size_t c = 0; c < m.size(); ++c)
                {
                    m[c] += weight * joint[c];
                }
            }
            const Renderer::Common::Vertex &from = source[i];
            Renderer::Common::Vertex &to = target[i];
            const float (&p)[3] = from.position;
            for (std::size_t row = 0; row < 3; ++row)
            {
                const float value = m[row * 4] * p[0] + m[row * 4 + 1] * p[1] + m[row * 4 + 2] * p[2] + m[row * 4 + 3];
                to.position[row] = value;
                low[row] = std::min(low[row], value);
                high[row] = std::max(high[row], value);
            }
            Turn(m, from.normal, to.normal);
            // The tangent's fourth number is the side the bitangent is on, which stays
            const float tangent[3] = {from.tangent[0], from.tangent[1], from.tangent[2]};
            float turned[3];
            Turn(m, tangent, turned);
            std::copy_n(turned, 3, to.tangent);
        }
        return {Math::Vector3(low[0], low[1], low[2]), Math::Vector3(high[0], high[1], high[2])};
    }
}
