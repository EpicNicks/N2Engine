#pragma once

#include <memory>
#include <vector>

#include "engine/animation/Sampling.hpp"
#include "math/Quaternion.hpp"
#include "math/Vector3.hpp"

namespace N2Engine
{
    class GameObject;
}

namespace N2Engine::Animation
{
    /**
     * Puts the objects under `root` where a clip has them at one moment, for as long as this lives, and then back exactly where
     * they were. For a picture of a scene that is edited: nothing of the clip may reach what is saved, so nothing else may
     * change the objects meanwhile.
     */
    class PreviewPose
    {
    public:
        /// `time` in seconds, held within the clip
        PreviewPose(const GameObject &root, const AnimationClip &clip, float time);
        ~PreviewPose();
        PreviewPose(const PreviewPose &) = delete;
        PreviewPose &operator=(const PreviewPose &) = delete;

    private:
        struct Place
        {
            std::shared_ptr<GameObject> object;
            Math::Vector3 position;
            Math::Quaternion rotation;
            Math::Vector3 scale;
        };
        std::vector<Place> _places;
    };
}
