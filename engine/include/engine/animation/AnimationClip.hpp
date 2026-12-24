#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/base/Asset.hpp"

namespace N2Engine::Animation
{
    /// The part of a node's local transform a channel moves
    enum class ChannelPath : std::uint8_t
    {
        Translation,
        Rotation,
        Scale
    };

    /// What a channel's value is between two keys
    enum class Interpolation : std::uint8_t
    {
        Step,       ///< the earlier key's
        Linear,     ///< on the line between them (for a rotation, on the shorter arc)
        CubicSpline ///< glTF's cubic Hermite spline
    };

    /// One part of one node's transform over time
    struct AnimationChannel
    {
        /// An index into Model::GetNodes()
        std::size_t node = 0;
        ChannelPath path = ChannelPath::Translation;
        Interpolation interpolation = Interpolation::Linear;
        /// Seconds: at least one, none negative, each later than the one before
        std::vector<float> times;
        /// Per key 3 numbers, or 4 for a rotation (a unit quaternion, x, y, z, w: Math::Quaternion takes w first). With
        /// CubicSpline three such groups per key: the tangent into it, the value, and the tangent out of it.
        std::vector<float> values;
    };

    /// The names and the shape of a model's hierarchy, which its clips share: how a clip finds the objects it moves. Model::GetNodes()
    /// in the same order.
    struct ClipNodes
    {
        struct Node
        {
            /// The name Model::Instantiate gives the node's object
            std::string name;
            std::vector<std::size_t> children;
        };
        std::vector<Node> nodes;
        std::vector<std::size_t> roots;
    };

    /**
     * An animation from a model's file: how its nodes' local transforms change over time. A sub-asset of a Model
     * ("animation/<name>"), and never changed once made. An Animator plays it.
     */
    class AnimationClip final : public Base::Asset
    {
    public:
        /// `nodes` is never null, and has every node the channels name
        AnimationClip(std::string name, const float duration, std::vector<AnimationChannel> channels,
                      std::shared_ptr<const ClipNodes> nodes)
            : _name(std::move(name)), _duration(duration), _channels(std::move(channels)), _nodes(std::move(nodes))
        {
        }

        static constexpr std::string_view ResourceTypeName = "AnimationClip";
        [[nodiscard]] std::string GetResourceType() const override { return std::string(ResourceTypeName); }

        /// The name in the file; may be empty
        [[nodiscard]] const std::string &GetName() const { return _name; }
        /// Seconds. A channel may end before it, and then holds its last key.
        [[nodiscard]] float GetDuration() const { return _duration; }
        /// At least one, and at most one for each node and path
        [[nodiscard]] const std::vector<AnimationChannel> &GetChannels() const { return _channels; }
        [[nodiscard]] const std::shared_ptr<const ClipNodes> &GetNodes() const { return _nodes; }

    private:
        std::string _name;
        float _duration = 0.0f;
        std::vector<AnimationChannel> _channels;
        std::shared_ptr<const ClipNodes> _nodes;
    };
}
