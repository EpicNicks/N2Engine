#include "engine/tween/Easing.hpp"

#include <algorithm>
#include <cmath>

#include <math/DeterministicMath.hpp>

namespace N2Engine::Tweening
{
    namespace
    {
        constexpr double kPi = 3.14159265358979323846;
        constexpr double kLn2 = 0.69314718055994530942;

        double OutBounce(const double t)
        {
            constexpr double n = 7.5625;
            constexpr double d = 2.75;
            if (t < 1.0 / d)
            {
                return n * t * t;
            }
            if (t < 2.0 / d)
            {
                const double u = t - 1.5 / d;
                return n * u * u + 0.75;
            }
            if (t < 2.5 / d)
            {
                const double u = t - 2.25 / d;
                return n * u * u + 0.9375;
            }
            const double u = t - 2.625 / d;
            return n * u * u + 0.984375;
        }

        /// The In curve of a group (the order of Ease, from Sine on) for a t strictly between 0 and 1. Out and InOut are made of it.
        double In(const int group, const double t)
        {
            switch (group)
            {
            case 0: // Sine
                return 1.0 - Math::Cos(t * kPi / 2.0);
            case 1: // Quad
                return t * t;
            case 2: // Cubic
                return t * t * t;
            case 3: // Quart
                return t * t * t * t;
            case 4: // Quint
                return t * t * t * t * t;
            case 5: // Expo: 2^(10(t - 1))
                return Math::Exp(10.0 * kLn2 * (t - 1.0));
            case 6: // Circ
                return 1.0 - std::sqrt(std::max(0.0, 1.0 - t * t));
            case 7: // Back: about a tenth beyond
                return t * t * (2.70158 * t - 1.70158);
            case 8: // Elastic: a period of 0.3
                return -Math::Exp(10.0 * kLn2 * (t - 1.0)) * Math::Sin((t - 1.075) * 2.0 * kPi / 0.3);
            case 9: // Bounce
                return 1.0 - OutBounce(1.0 - t);
            default:
                return t;
            }
        }
    }

    float ApplyEase(const Ease ease, const float t)
    {
        if (!(t > 0.0f))
        {
            return 0.0f;
        }
        if (t >= 1.0f)
        {
            return 1.0f;
        }
        if (ease == Ease::Linear)
        {
            return t;
        }
        const int index = static_cast<int>(ease) - 1;
        const int group = index / 3;
        const double at = t;
        double eased = 0.0;
        switch (index % 3)
        {
        case 0:
            eased = In(group, at);
            break;
        case 1:
            eased = 1.0 - In(group, 1.0 - at);
            break;
        default:
            // The middle belongs to neither half: In is for less than 1
            eased = at == 0.5 ? 0.5 : (at < 0.5 ? In(group, 2.0 * at) / 2.0 : 1.0 - In(group, 2.0 - 2.0 * at) / 2.0);
            break;
        }
        return static_cast<float>(eased);
    }

    double Interpolate(const double from, const double to, const float t)
    {
        // The ends are not left to rounding: from + (to - from) * 1 need not be `to`
        return t == 0.0f ? from : (t == 1.0f ? to : from + (to - from) * static_cast<double>(t));
    }

    namespace
    {
        float Part(const float from, const float to, const float t)
        {
            return static_cast<float>(Interpolate(static_cast<double>(from), static_cast<double>(to), t));
        }
    }

    Math::Vector2 Interpolate(const Math::Vector2 &from, const Math::Vector2 &to, const float t)
    {
        return Math::Vector2(Part(from.x, to.x, t), Part(from.y, to.y, t));
    }

    Math::Vector3 Interpolate(const Math::Vector3 &from, const Math::Vector3 &to, const float t)
    {
        return Math::Vector3(Part(from.x, to.x, t), Part(from.y, to.y, t), Part(from.z, to.z, t));
    }

    Common::Color Interpolate(const Common::Color &from, const Common::Color &to, const float t)
    {
        return Common::Color(Part(from.r, to.r, t), Part(from.g, to.g, t), Part(from.b, to.b, t), Part(from.a, to.a, t));
    }

    Math::Quaternion Interpolate(const Math::Quaternion &from, const Math::Quaternion &to, const float t)
    {
        return t == 0.0f ? from : (t == 1.0f ? to : Math::Quaternion::Slerp(from, to, t));
    }
}
