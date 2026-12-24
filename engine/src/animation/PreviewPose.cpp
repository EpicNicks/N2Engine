#include "engine/animation/PreviewPose.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

#include "engine/GameObject.hpp"
#include "engine/Positionable.hpp"
#include "engine/animation/NodeTree.hpp"

namespace N2Engine::Animation
{
    PreviewPose::PreviewPose(const GameObject &root, const AnimationClip &clip, const float time)
    {
        const std::vector<GameObject *> objects = FindObjects(*clip.GetNodes(), root);
        const float at = std::isfinite(time) ? std::clamp(time, 0.0f, clip.GetDuration()) : 0.0f;
        // All places first: an object can have three channels
        for (GameObject *const object : objects)
        {
            if (const Positionable *const place = object ? object->GetPositionable() : nullptr)
            {
                _places.push_back({object->shared_from_this(), place->GetLocalPosition(), place->GetLocalRotation(),
                                   place->GetLocalScale()});
            }
        }
        for (const AnimationChannel &channel : clip.GetChannels())
        {
            GameObject *const object = objects[channel.node];
            Positionable *const place = object ? object->GetPositionable() : nullptr;
            if (!place)
            {
                continue;
            }
            std::size_t key = 0;
            const std::array<float, 4> value = SampleChannel(channel, at, key);
            switch (channel.path)
            {
            case ChannelPath::Translation: place->SetLocalPosition(Math::Vector3(value[0], value[1], value[2])); break;
            case ChannelPath::Rotation: place->SetLocalRotation(Math::Quaternion(value[3], value[0], value[1], value[2])); break;
            case ChannelPath::Scale: place->SetLocalScale(Math::Vector3(value[0], value[1], value[2])); break;
            }
        }
    }

    PreviewPose::~PreviewPose()
    {
        for (const Place &place : _places)
        {
            if (Positionable *const target = place.object->GetPositionable())
            {
                target->SetLocalPositionAndRotation(place.position, place.rotation);
                target->SetLocalScale(place.scale);
            }
        }
    }
}
