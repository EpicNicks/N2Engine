// Animator from Lua (docs/animation.html#lua)

#include "engine/scripting/bindings/LuaBindings.hpp"

#include <cmath>
#include <cstddef>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "engine/GameObjectScene.hpp"
#include "engine/animation/AnimationClip.hpp"
#include "engine/animation/Animator.hpp"
#include "engine/scripting/LuaRuntime.hpp"

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        using Animation::Animator;
        using AnimatorRef = ComponentRef<Animator>;

        /// A layer's number, 0 without one
        int LayerOf(const sol::optional<double> &layer, const char *const method)
        {
            const double number = layer.value_or(0.0);
            if (!(number >= 0.0 && number < Animator::kLayers) || number != std::floor(number))
            {
                throw std::runtime_error(std::format("Animator:{}: a layer is a whole number from 0 to {}", method,
                                                     Animator::kLayers - 1));
            }
            return static_cast<int>(number);
        }

        std::optional<float> SecondsIn(const sol::table &options, const char *const key, const char *const method)
        {
            const sol::object value = options[key];
            if (!value.valid() || value.get_type() == sol::type::lua_nil)
            {
                return std::nullopt;
            }
            const double seconds = value.get_type() == sol::type::number ? value.as<double>() : -1.0;
            if (!(seconds >= 0.0 && seconds <= 1.0e6))
            {
                throw std::runtime_error(std::format("Animator:{}: '{}' must be a number of seconds, 0 or more", method, key));
            }
            return static_cast<float>(seconds);
        }

        /// {fade = seconds, loop = boolean, layer = number, fadeOut = seconds}; anything else in them is an error
        Animation::PlayOptions ReadPlayOptions(const sol::optional<sol::table> &options, const char *const method)
        {
            Animation::PlayOptions read;
            if (!options)
            {
                return read;
            }
            read.fade = SecondsIn(*options, "fade", method).value_or(0.0f);
            read.fadeOut = SecondsIn(*options, "fadeOut", method);
            const sol::object loop = (*options)["loop"];
            if (loop.valid() && loop.get_type() != sol::type::lua_nil)
            {
                if (loop.get_type() != sol::type::boolean)
                {
                    throw std::runtime_error(std::format("Animator:{}: 'loop' must be true or false", method));
                }
                read.loop = loop.as<bool>();
            }
            const sol::object layer = (*options)["layer"];
            if (layer.valid() && layer.get_type() != sol::type::lua_nil)
            {
                read.layer = LayerOf(layer.get_type() == sol::type::number ? layer.as<double>() : -1.0, method);
            }
            return read;
        }

        /// {{clip, number}, ...}: the clips of a blend
        void ReadBlend(const sol::table &clips, std::vector<std::string> &names, std::vector<float> &at)
        {
            for (std::size_t i = 1; i <= clips.size(); ++i)
            {
                const sol::object entry = clips[i];
                const sol::object name = entry.is<sol::table>() ? entry.as<sol::table>()[1] : sol::object();
                const sol::object number = entry.is<sol::table>() ? entry.as<sol::table>()[2] : sol::object();
                if (!name.valid() || name.get_type() != sol::type::string || !number.valid() ||
                    number.get_type() != sol::type::number)
                {
                    throw std::runtime_error("Animator:PlayBlend: each clip is a table of its name and a number, like { \"Walk\", 2 }");
                }
                names.push_back(name.as<std::string>());
                at.push_back(number.as<float>());
            }
        }
    }

    void BindAnimation(LuaRuntime &runtime)
    {
        sol::state &lua = runtime.GetState();
        BindComponentType<Animator>(
            lua, "Animator",
            "Play", [](const AnimatorRef &c, const std::string &clip, const sol::optional<sol::table> &options)
            { return c.Pin()->Play(clip, ReadPlayOptions(options, "Play")); },
            "PlayBlend", [](const AnimatorRef &c, const sol::table &clips, const sol::optional<sol::table> &options)
            {
                std::vector<std::string> names;
                std::vector<float> at;
                ReadBlend(clips, names, at);
                return c.Pin()->PlayBlend(names, at, ReadPlayOptions(options, "PlayBlend"));
            },
            "SetBlend", [](const AnimatorRef &c, const float value, const sol::optional<double> &layer)
            {
                if (!std::isfinite(value))
                {
                    throw std::runtime_error("Animator:SetBlend: value must be a finite number");
                }
                c.Pin()->SetBlend(value, LayerOf(layer, "SetBlend"));
            },
            "GetBlend", [](const AnimatorRef &c, const sol::optional<double> &layer)
            { return c.Pin()->GetBlend(LayerOf(layer, "GetBlend")); },
            "Stop", Forward<AnimatorRef, &Animator::Stop>(),
            "StopLayer", [](const AnimatorRef &c, const double layer, const sol::optional<float> &fade)
            {
                if (fade && !(*fade >= 0.0f))
                {
                    throw std::runtime_error("Animator:StopLayer: fade must be a number of seconds, 0 or more");
                }
                c.Pin()->StopLayer(LayerOf(layer, "StopLayer"), fade.value_or(0.0f));
            },
            "IsPlaying", [](const AnimatorRef &c, const sol::optional<double> &layer)
            { return c.Pin()->IsPlaying(LayerOf(layer, "IsPlaying")); },
            "GetClip", [](const AnimatorRef &c, const sol::optional<double> &layer) -> sol::optional<std::string>
            {
                const std::shared_ptr<Animation::AnimationClip> clip = c.Pin()->GetClip(LayerOf(layer, "GetClip"));
                return clip ? sol::optional<std::string>(clip->GetName()) : sol::nullopt;
            },
            "GetClipNames", [](const AnimatorRef &c)
            {
                std::vector<std::string> names;
                for (const auto &clip : c.Pin()->GetClips())
                {
                    if (clip)
                    {
                        names.push_back(clip->GetName());
                    }
                }
                return sol::as_table(std::move(names));
            },
            "GetDuration", [](const AnimatorRef &c, const sol::optional<double> &layer)
            { return c.Pin()->GetDuration(LayerOf(layer, "GetDuration")); },
            "SetTime", [](const AnimatorRef &c, const float seconds, const sol::optional<double> &layer)
            {
                if (!std::isfinite(seconds))
                {
                    throw std::runtime_error("Animator:SetTime: seconds must be a finite number");
                }
                c.Pin()->SetTime(seconds, LayerOf(layer, "SetTime"));
            },
            "GetTime", [](const AnimatorRef &c, const sol::optional<double> &layer)
            { return c.Pin()->GetTime(LayerOf(layer, "GetTime")); },
            "SetLayerMask", [](const AnimatorRef &c, const double layer, const sol::optional<sol::table> &names)
            {
                std::vector<std::string> mask;
                for (std::size_t i = 1; names && i <= names->size(); ++i)
                {
                    const sol::object name = (*names)[i];
                    if (name.get_type() != sol::type::string)
                    {
                        throw std::runtime_error("Animator:SetLayerMask: names must be a list of strings");
                    }
                    mask.push_back(name.as<std::string>());
                }
                c.Pin()->SetLayerMask(LayerOf(layer, "SetLayerMask"), std::move(mask));
            },
            "SetLayerWeight", [](const AnimatorRef &c, const double layer, const float weight)
            {
                if (!(weight >= 0.0f && weight <= 1.0f))
                {
                    throw std::runtime_error("Animator:SetLayerWeight: weight must be between 0 and 1");
                }
                c.Pin()->SetLayerWeight(LayerOf(layer, "SetLayerWeight"), weight);
            },
            "GetLayerWeight", [](const AnimatorRef &c, const double layer)
            { return c.Pin()->GetLayerWeight(LayerOf(layer, "GetLayerWeight")); },
            "AddEvent", [](const AnimatorRef &c, const std::string &clip, const float seconds, const std::string &name)
            {
                if (!c.Pin()->AddEvent(clip, seconds, name))
                {
                    throw std::runtime_error(std::format("Animator:AddEvent: seconds must be 0 or more, and there may be {} events",
                                                         Animator::kMostEvents));
                }
            },
            "ClearEvents", Forward<AnimatorRef, &Animator::ClearEvents>(),
            "SetSpeed", [](const AnimatorRef &c, const float speed)
            {
                if (!(speed >= 0.0f && speed <= 100.0f))
                {
                    throw std::runtime_error("Animator:SetSpeed: value must be between 0 and 100");
                }
                c.Pin()->SetSpeed(speed);
            },
            "GetSpeed", Forward<AnimatorRef, &Animator::GetSpeed>(),
            "IsSimulated", Forward<AnimatorRef, &Animator::IsSimulated>(),
            "SetLoop", Forward<AnimatorRef, &Animator::SetLoop>(),
            "GetLoop", Forward<AnimatorRef, &Animator::GetLoop>(),
            "SetPlayOnStart", Forward<AnimatorRef, &Animator::SetPlayOnStart>(),
            "GetPlayOnStart", Forward<AnimatorRef, &Animator::GetPlayOnStart>());
    }
}
