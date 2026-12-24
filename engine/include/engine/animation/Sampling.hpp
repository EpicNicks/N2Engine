#pragma once

#include <array>
#include <cstddef>

#include "engine/animation/AnimationClip.hpp"

namespace N2Engine::Animation
{
    /**
     * A channel's value at `time` (seconds): x, y, z, and w for a rotation, which is a unit quaternion. Before the first key
     * it is the first key's value, after the last the last's. `key` is where the search for the key starts and is left at the
     * one found: keep it between calls and a clip that plays on finds it at once.
     */
    [[nodiscard]] std::array<float, 4> SampleChannel(const AnimationChannel &channel, float time, std::size_t &key);
}
