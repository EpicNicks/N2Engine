#pragma once

#include <cstdint>

#include <math/Quaternion.hpp>
#include <math/Vector2.hpp>
#include <math/Vector3.hpp>

#include "engine/common/Color.hpp"
#include "engine/serialization/FieldInfo.hpp"

namespace N2Engine::Tweening
{
    /// How a tween gets from its beginning to its end (docs/tweens.html#easing). In starts slowly, Out ends slowly, InOut does
    /// both. Back and Elastic go past the end on the way. After Linear in groups of three, in this order: ApplyEase counts on it.
    enum class Ease : std::uint8_t
    {
        Linear,
        InSine, OutSine, InOutSine,
        InQuad, OutQuad, InOutQuad,
        InCubic, OutCubic, InOutCubic,
        InQuart, OutQuart, InOutQuart,
        InQuint, OutQuint, InOutQuint,
        InExpo, OutExpo, InOutExpo,
        InCirc, OutCirc, InOutCirc,
        InBack, OutBack, InOutBack,
        InElastic, OutElastic, InOutElastic,
        InBounce, OutBounce, InOutBounce
    };

    N2_SERIALIZE_ENUM(Ease, {
                      {Ease::Linear, "Linear"},
                      {Ease::InSine, "InSine"}, {Ease::OutSine, "OutSine"}, {Ease::InOutSine, "InOutSine"},
                      {Ease::InQuad, "InQuad"}, {Ease::OutQuad, "OutQuad"}, {Ease::InOutQuad, "InOutQuad"},
                      {Ease::InCubic, "InCubic"}, {Ease::OutCubic, "OutCubic"}, {Ease::InOutCubic, "InOutCubic"},
                      {Ease::InQuart, "InQuart"}, {Ease::OutQuart, "OutQuart"}, {Ease::InOutQuart, "InOutQuart"},
                      {Ease::InQuint, "InQuint"}, {Ease::OutQuint, "OutQuint"}, {Ease::InOutQuint, "InOutQuint"},
                      {Ease::InExpo, "InExpo"}, {Ease::OutExpo, "OutExpo"}, {Ease::InOutExpo, "InOutExpo"},
                      {Ease::InCirc, "InCirc"}, {Ease::OutCirc, "OutCirc"}, {Ease::InOutCirc, "InOutCirc"},
                      {Ease::InBack, "InBack"}, {Ease::OutBack, "OutBack"}, {Ease::InOutBack, "InOutBack"},
                      {Ease::InElastic, "InElastic"}, {Ease::OutElastic, "OutElastic"}, {Ease::InOutElastic, "InOutElastic"},
                      {Ease::InBounce, "InBounce"}, {Ease::OutBounce, "OutBounce"}, {Ease::InOutBounce, "InOutBounce"}
                      })

    /// The eased progress for a progress `t`, which is cut to 0..1 (NaN is 0). Exactly 0 at 0 and exactly 1 at 1.
    [[nodiscard]] float ApplyEase(Ease ease, float t);

    /// What is `t` of the way from `from` to `to`; t may lie outside 0..1. Exactly `from` at 0 and exactly `to` at 1.
    [[nodiscard]] double Interpolate(double from, double to, float t);
    [[nodiscard]] Math::Vector2 Interpolate(const Math::Vector2 &from, const Math::Vector2 &to, float t);
    [[nodiscard]] Math::Vector3 Interpolate(const Math::Vector3 &from, const Math::Vector3 &to, float t);
    [[nodiscard]] Common::Color Interpolate(const Common::Color &from, const Common::Color &to, float t);
    /// The shorter way round
    [[nodiscard]] Math::Quaternion Interpolate(const Math::Quaternion &from, const Math::Quaternion &to, float t);
}
