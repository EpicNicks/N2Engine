#pragma once

#include <array>
#include <cstddef>
#include <span>

#include <renderer/common/RenderTypes.hpp>

#include "engine/Camera.hpp" // BoundingBox
#include "engine/rendering/Mesh.hpp"

namespace N2Engine::Animation
{
    /// The first three rows of an affine matrix (column vectors), row by row
    using JointMatrix = std::array<float, 12>;

    /**
     * Moves the vertices [begin, end) of `source` to `target` by the weighted sum of the joints' matrices, and returns the box
     * around them. Normals and tangents turn with the same matrix and keep length 1: right for turns and even scales, close for
     * others. Texture coordinates and colours are not touched. Every joint the weights name must be in `joints`.
     */
    [[nodiscard]] BoundingBox SkinVertices(std::span<const Renderer::Common::Vertex> source,
                                           std::span<const Rendering::SkinWeights> weights, std::span<const JointMatrix> joints,
                                           std::span<Renderer::Common::Vertex> target, std::size_t begin, std::size_t end);
}
