// Animator from Lua (docs/animation.html#lua)

#include "engine/scripting/bindings/LuaBindings.hpp"

#include <cmath>
#include <memory>
#include <stdexcept>
#include <string>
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

        /// {fade = seconds, loop = boolean}; anything else in them is an error
        Animation::PlayOptions ReadPlayOptions(const sol::optional<sol::table> &options)
        {
            Animation::PlayOptions read;
            if (!options)
            {
                return read;
            }
            const sol::object fade = (*options)["fade"];
            if (fade.valid() && fade.get_type() != sol::type::lua_nil)
            {
                const double seconds = fade.get_type() == sol::type::number ? fade.as<double>() : -1.0;
                if (!(seconds >= 0.0 && seconds <= 1.0e6))
                {
                    throw std::runtime_error("Animator:Play: 'fade' must be a number of seconds, 0 or more");
                }
                read.fade = static_cast<float>(seconds);
            }
            const sol::object loop = (*options)["loop"];
            if (loop.valid() && loop.get_type() != sol::type::lua_nil)
            {
                if (loop.get_type() != sol::type::boolean)
                {
                    throw std::runtime_error("Animator:Play: 'loop' must be true or false");
                }
                read.loop = loop.as<bool>();
            }
            return read;
        }
    }

    void BindAnimation(LuaRuntime &runtime)
    {
        sol::state &lua = runtime.GetState();
        BindComponentType<Animator>(
            lua, "Animator",
            "Play", [](const AnimatorRef &c, const std::string &clip, const sol::optional<sol::table> &options)
            { return c.Pin()->Play(clip, ReadPlayOptions(options)); },
            "Stop", Forward<AnimatorRef, &Animator::Stop>(),
            "IsPlaying", Forward<AnimatorRef, &Animator::IsPlaying>(),
            "GetClip", [](const AnimatorRef &c) -> sol::optional<std::string>
            {
                const std::shared_ptr<Animation::AnimationClip> clip = c.Pin()->GetClip();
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
            "GetDuration", [](const AnimatorRef &c)
            {
                const std::shared_ptr<Animation::AnimationClip> clip = c.Pin()->GetClip();
                return clip ? clip->GetDuration() : 0.0f;
            },
            "SetTime", [](const AnimatorRef &c, const float seconds)
            {
                if (!std::isfinite(seconds))
                {
                    throw std::runtime_error("Animator:SetTime: seconds must be a finite number");
                }
                c.Pin()->SetTime(seconds);
            },
            "GetTime", Forward<AnimatorRef, &Animator::GetTime>(),
            "SetSpeed", [](const AnimatorRef &c, const float speed)
            {
                if (!(speed >= 0.0f && speed <= 100.0f))
                {
                    throw std::runtime_error("Animator:SetSpeed: value must be between 0 and 100");
                }
                c.Pin()->SetSpeed(speed);
            },
            "GetSpeed", Forward<AnimatorRef, &Animator::GetSpeed>(),
            "SetLoop", Forward<AnimatorRef, &Animator::SetLoop>(),
            "GetLoop", Forward<AnimatorRef, &Animator::GetLoop>(),
            "SetPlayOnStart", Forward<AnimatorRef, &Animator::SetPlayOnStart>(),
            "GetPlayOnStart", Forward<AnimatorRef, &Animator::GetPlayOnStart>());
    }
}
