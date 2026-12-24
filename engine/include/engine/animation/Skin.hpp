#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <math/Matrix.hpp>

#include "engine/animation/NodeTree.hpp"
#include "engine/base/Asset.hpp"

namespace N2Engine::Animation
{
    /**
     * The skeleton a model's mesh is bound to: the model's nodes that move it, and for each the matrix from mesh space to
     * that node's own space when the two were bound. A sub-asset of a Model ("skin/<name>"), and never changed once made.
     *
     * A vertex's place is the sum, over the joints its SkinWeights name, of
     * weight * jointToWorld * inverseBindMatrix * position. A SkinnedMesh moves them there.
     */
    class Skin final : public Base::Asset
    {
    public:
        struct Joint
        {
            /// An index into Model::GetNodes()
            std::size_t node = 0;
            Math::Matrix<float, 4, 4> inverseBindMatrix;
        };

        /// `nodes` is never null, and has every joint's node
        Skin(std::vector<Joint> joints, std::shared_ptr<const NodeTree> nodes)
            : _joints(std::move(joints)), _nodes(std::move(nodes))
        {
        }

        static constexpr std::string_view ResourceTypeName = "Skin";
        [[nodiscard]] std::string GetResourceType() const override { return std::string(ResourceTypeName); }

        /// In the order SkinWeights::joints counts them
        [[nodiscard]] const std::vector<Joint> &GetJoints() const { return _joints; }
        [[nodiscard]] const std::shared_ptr<const NodeTree> &GetNodes() const { return _nodes; }

    private:
        std::vector<Joint> _joints;
        std::shared_ptr<const NodeTree> _nodes;
    };
}
