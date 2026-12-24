#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <math/Matrix.hpp>

#include "engine/base/Asset.hpp"

namespace N2Engine::Animation
{
    /**
     * The skeleton a model's mesh is bound to: the model's nodes that move it, and for each the matrix from mesh space to
     * that node's own space when the two were bound. A sub-asset of a Model ("skin/<name>"), and never changed once made.
     *
     * A vertex's place is the sum, over the joints its SkinWeights name, of
     * weight * jointToWorld * inverseBindMatrix * position. Nothing in the engine moves vertices this way yet.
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

        explicit Skin(std::vector<Joint> joints) : _joints(std::move(joints)) {}

        static constexpr std::string_view ResourceTypeName = "Skin";
        [[nodiscard]] std::string GetResourceType() const override { return std::string(ResourceTypeName); }

        /// In the order SkinWeights::joints counts them
        [[nodiscard]] const std::vector<Joint> &GetJoints() const { return _joints; }

    private:
        std::vector<Joint> _joints;
    };
}
