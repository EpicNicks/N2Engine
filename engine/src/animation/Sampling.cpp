#include "engine/animation/Sampling.hpp"

#include <algorithm>
#include <cmath>

#include <math/Quaternion.hpp>

namespace N2Engine::Animation
{
    std::array<float, 4> SampleChannel(const AnimationChannel &channel, const float time, std::size_t &key)
    {
        const std::vector<float> &times = channel.times;
        const bool rotation = channel.path == ChannelPath::Rotation;
        const bool cubic = channel.interpolation == Interpolation::CubicSpline;
        const std::size_t components = rotation ? 4 : 3;
        const std::size_t stride = components * (cubic ? 3 : 1);
        // Group 0 is the tangent into a key and 2 the one out of it (CubicSpline alone); the value is between them
        const auto at = [&](const std::size_t index, const std::size_t group)
        {
            return channel.values.data() + index * stride + group * components;
        };
        const auto valueOf = [&](const std::size_t index)
        {
            const float *const from = at(index, cubic ? 1 : 0);
            return std::array<float, 4>{from[0], from[1], from[2], rotation ? from[3] : 0.0f};
        };

        if (!(time > times.front()))
        {
            key = 0;
            return valueOf(0);
        }
        if (time >= times.back())
        {
            key = times.size() - 1;
            return valueOf(key);
        }
        // Between two keys. Playing on, it is the same two or the next.
        const auto holds = [&](const std::size_t index)
        {
            return index + 1 < times.size() && times[index] <= time && time < times[index + 1];
        };
        if (!holds(key))
        {
            key = holds(key + 1) ? key + 1 : static_cast<std::size_t>(std::ranges::upper_bound(times, time) - times.begin()) - 1;
        }
        const std::array<float, 4> from = valueOf(key);
        if (channel.interpolation == Interpolation::Step)
        {
            return from;
        }
        const std::array<float, 4> to = valueOf(key + 1);
        const float length = times[key + 1] - times[key];
        const float t = (time - times[key]) / length;
        std::array<float, 4> result{};
        if (cubic)
        {
            const float *const out = at(key, 2);
            const float *const in = at(key + 1, 0);
            const float t2 = t * t;
            const float t3 = t2 * t;
            float norm = 0.0f;
            for (std::size_t c = 0; c < components; ++c)
            {
                result[c] = (2.0f * t3 - 3.0f * t2 + 1.0f) * from[c] + length * (t3 - 2.0f * t2 + t) * out[c] +
                            (3.0f * t2 - 2.0f * t3) * to[c] + length * (t3 - t2) * in[c];
                norm += result[c] * result[c];
            }
            if (!std::isfinite(norm) || (rotation && !(norm > 0.0f)))
            {
                return from; // tangents so steep that the curve leaves the numbers
            }
            if (rotation)
            {
                norm = std::sqrt(norm);
                for (float &value : result)
                {
                    value /= norm;
                }
            }
            return result;
        }
        if (rotation)
        {
            const Math::Quaternion turned = Math::Quaternion::Slerp(Math::Quaternion(from[3], from[0], from[1], from[2]),
                                                                    Math::Quaternion(to[3], to[0], to[1], to[2]), t);
            return {turned.GetX(), turned.GetY(), turned.GetZ(), turned.GetW()};
        }
        for (std::size_t c = 0; c < components; ++c)
        {
            result[c] = from[c] + (to[c] - from[c]) * t;
        }
        return result;
    }
}
