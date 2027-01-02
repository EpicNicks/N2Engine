// The Lua side of tweens and sprite animation (docs/tweens.html): the Tween table, whose functions return Tween handles, and the
// SpriteAnimation component. The tweens themselves are in engine/src/tween.

#include "engine/scripting/bindings/LuaBindings.hpp"

#include <cmath>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include <math/Quaternion.hpp>
#include <math/Vector2.hpp>
#include <math/Vector3.hpp>

#include "LuaEnumNames.hpp"
#include "engine/GameObjectScene.hpp"
#include "engine/Positionable.hpp"
#include "engine/common/Color.hpp"
#include "engine/example/renderers/CubeRenderer.hpp"
#include "engine/example/renderers/QuadRenderer.hpp"
#include "engine/example/renderers/SphereRenderer.hpp"
#include "engine/rendering/MeshRenderer2D.hpp"
#include "engine/rendering/Sprite2D.hpp"
#include "engine/rendering/SpriteAnimation.hpp"
#include "engine/rendering/TextRenderer.hpp"
#include "engine/scripting/LuaRuntime.hpp"
#include "engine/scripting/ScriptCallback.hpp"
#include "engine/tween/Tweens.hpp"
#include "engine/ui/Image.hpp"
#include "engine/ui/UIText.hpp"

namespace N2Engine::Scripting::Bindings
{
    namespace
    {
        using Common::Color;
        using Math::Quaternion;
        using Math::Vector2;
        using Math::Vector3;
        using Tweening::Interpolate;
        using Tweening::TweenHandle;
        using Tweening::Tweens;
        using Tweening::TweenSettings;

        [[noreturn]] void Raise(const std::string_view caller, const std::string_view message)
        {
            throw std::runtime_error(std::format("{}: {}", caller, message));
        }

        bool IsFinite(const double v) { return std::isfinite(v); }
        bool IsFinite(const Vector2 &v) { return std::isfinite(v.x) && std::isfinite(v.y); }
        bool IsFinite(const Vector3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
        bool IsFinite(const Color &v)
        {
            return std::isfinite(v.r) && std::isfinite(v.g) && std::isfinite(v.b) && std::isfinite(v.a);
        }
        bool IsFinite(const Quaternion &v)
        {
            return std::isfinite(v.GetW()) && std::isfinite(v.GetX()) && std::isfinite(v.GetY()) && std::isfinite(v.GetZ());
        }

        /// A value of a tween that a script gave
        template <typename T>
        T Checked(T value, const std::string_view caller, const std::string_view name)
        {
            if (!IsFinite(value))
            {
                Raise(caller, std::format("{} must be finite", name));
            }
            return value;
        }

        /// A Lua function that a tween calls, and the script it belongs to
        class ScriptFunction
        {
        public:
            explicit ScriptFunction(sol::main_protected_function function)
                : _function(std::make_shared<sol::main_protected_function>(std::move(function))), _owner(ScriptLifetimeScope::Current())
            {
            }

            /// False when its script is gone, or when it failed, which is logged with `name` in front
            template <typename... Args>
            bool Call(const std::string &name, const Args &...args) const
            {
                if (_owner && !*_owner)
                {
                    return false;
                }
                // What it starts or subscribes belongs to the same script
                const ScriptLifetimeScope scope(_owner);
                // Copies of the arguments: a script may keep what it gets
                return CallScriptFunction(*_function, name, Args(args)...) == ScriptCallResult::Ok;
            }

        private:
            std::shared_ptr<sol::main_protected_function> _function; // shared: copying one makes a registry reference
            std::shared_ptr<const bool> _owner;
        };

        struct Options
        {
            TweenSettings settings;
            sol::object from;
            std::function<void()> onComplete;
        };

        /// The table that ends every call: { ease, delay, loops, yoyo, from, onComplete }, or nil
        Options ReadOptions(const float duration, const sol::optional<sol::object> &given, const bool takesFrom,
                            const std::string_view caller)
        {
            Options options;
            options.settings.duration = duration;
            if (!given || given->get_type() == sol::type::lua_nil || given->get_type() == sol::type::none)
            {
                return options;
            }
            if (given->get_type() != sol::type::table)
            {
                Raise(caller, "the options must be a table, such as { ease = \"OutQuad\" }");
            }
            const auto number = [caller](const sol::object &value, const std::string &key)
            {
                if (value.get_type() != sol::type::number)
                {
                    Raise(caller, std::format("{} must be a number", key));
                }
                return value.as<double>();
            };
            for (const auto &[name, value] : given->as<sol::table>())
            {
                const std::string key = name.get_type() == sol::type::string ? name.as<std::string>() : "?";
                if (key == "ease")
                {
                    if (value.get_type() != sol::type::string)
                    {
                        Raise(caller, "ease must be the name of a curve, such as \"OutQuad\"");
                    }
                    options.settings.ease = ParseName<Tweening::Ease>(value.as<std::string>(), caller);
                }
                else if (key == "delay")
                {
                    options.settings.delay = static_cast<float>(number(value, key));
                }
                else if (key == "loops")
                {
                    const double loops = number(value, key);
                    if (loops != std::floor(loops) || std::abs(loops) > 1.0e9) // also when it is not finite
                    {
                        Raise(caller, "loops must be a whole number: 1 or more, or -1 for no end");
                    }
                    options.settings.loops = static_cast<int>(loops);
                }
                else if (key == "yoyo")
                {
                    if (value.get_type() != sol::type::boolean)
                    {
                        Raise(caller, "yoyo must be true or false");
                    }
                    options.settings.yoyo = value.as<bool>();
                }
                else if (key == "from" && takesFrom)
                {
                    options.from = value;
                }
                else if (key == "onComplete")
                {
                    if (value.get_type() != sol::type::function)
                    {
                        Raise(caller, "onComplete must be a function");
                    }
                    options.onComplete = [function = ScriptFunction(value.as<sol::main_protected_function>())]
                    { function.Call("Tween onComplete"); };
                }
                else
                {
                    Raise(caller, std::format("unknown option '{}'. There are ease, delay, loops, yoyo{} and onComplete", key,
                                              takesFrom ? ", from" : ""));
                }
            }
            return options;
        }

        /// @param setNow a `from` was given: the object shows it at once, not first in the next frame or after the delay
        TweenHandle StartTween(GameObject &target, const TweenSettings &settings, const Tweens::Apply &apply, const bool setNow,
                               std::function<void()> onComplete, const std::string_view caller)
        {
            const Scene *const scene = target.GetScene();
            if (scene == nullptr)
            {
                Raise(caller, std::format("the GameObject '{}' is in no scene", target.GetName()));
            }
            auto started = scene->GetTweens().Start(target, settings, apply, std::move(onComplete));
            if (!started)
            {
                Raise(caller, started.error());
            }
            if (setNow)
            {
                apply(target, 0.0f);
            }
            return *started;
        }

        GameObject::Ptr Target(const GameObjectRef *const object, const std::string_view caller)
        {
            if (object == nullptr)
            {
                Raise(caller, "expected a GameObject, got nil");
            }
            return object->Pin();
        }

        /// options.from as a T, if it was given
        template <typename T>
        std::optional<T> ReadFrom(const Options &options, const std::string_view type, const std::string_view caller)
        {
            if (!options.from.valid())
            {
                return std::nullopt;
            }
            if (!options.from.is<T>())
            {
                Raise(caller, std::format("from must be a {}", type));
            }
            return Checked(options.from.as<T>(), caller, "from");
        }

        // ===== Positions, rotations and scales =====

        /// Tween.Position and the like, of a getter and a setter of Positionable. Where it starts from is read when it starts to
        /// move, after the delay.
        template <auto Get, auto Set, typename T>
        auto PlaceTween(const char *const caller, const char *const type)
        {
            return [caller, type](const GameObjectRef *const object, const T &to, const float duration,
                                  const sol::optional<sol::object> given)
            {
                const GameObject::Ptr target = Target(object, caller);
                if (!target->HasPositionable())
                {
                    Raise(caller, std::format("the GameObject '{}' has no Positionable", target->GetName()));
                }
                Options options = ReadOptions(duration, given, true, caller);
                auto apply = [from = ReadFrom<T>(options, type, caller), to = Checked(T(to), caller, "the value")](
                                 GameObject &moved, const float progress) mutable
                {
                    Positionable *const place = moved.GetPositionable();
                    if (place == nullptr)
                    {
                        return false;
                    }
                    if (!from)
                    {
                        from.emplace((place->*Get)());
                    }
                    (place->*Set)(Interpolate(*from, to, progress));
                    return true;
                };
                return StartTween(*target, options.settings, apply, options.from.valid(), std::move(options.onComplete), caller);
            };
        }

        // ===== Colours =====

        /// The colour of a component, whatever its type
        struct ColorAccess
        {
            GameObject::Ptr object;
            std::function<std::optional<Color>()> get; // nullopt once the component is gone
            std::function<void(const Color &)> set;
        };

        template <typename C>
        bool AccessColor(const sol::object &component, ColorAccess &access)
        {
            if (!component.is<ComponentRef<C>>())
            {
                return false;
            }
            const auto ref = component.as<ComponentRef<C>>();
            const auto pinned = ref.Pin();
            access.object = pinned->GetGameObject().shared_from_this();
            access.get = [ref] { return ref.IsValid() ? std::optional<Color>(ref.Pin()->GetColor()) : std::nullopt; };
            access.set = [ref](const Color &color) { ref.Pin()->SetColor(color); };
            return true;
        }

        ColorAccess ColorOf(const sol::object &component, const std::string_view caller)
        {
            ColorAccess access;
            if (!AccessColor<Rendering::Sprite2D>(component, access) && !AccessColor<UI::Image>(component, access) &&
                !AccessColor<UI::UIText>(component, access) && !AccessColor<Rendering::TextRenderer>(component, access) &&
                !AccessColor<Rendering::MeshRenderer2D>(component, access) && !AccessColor<Example::CubeRenderer>(component, access) &&
                !AccessColor<Example::SphereRenderer>(component, access) && !AccessColor<Example::QuadRenderer>(component, access))
            {
                Raise(caller, "expected a component with a colour: Sprite2D, Image, UIText, TextRenderer, MeshRenderer2D, CubeRenderer, "
                              "SphereRenderer or QuadRenderer");
            }
            return access;
        }

        TweenHandle TweenColor(const sol::object &component, const Color &to, const float duration,
                               const sol::optional<sol::object> &given)
        {
            constexpr std::string_view caller = "Tween.Color";
            ColorAccess access = ColorOf(component, caller);
            Options options = ReadOptions(duration, given, true, caller);
            auto apply = [get = std::move(access.get), set = std::move(access.set), from = ReadFrom<Color>(options, "Color", caller),
                          to = Checked(Color(to), caller, "the colour")](GameObject &, const float progress) mutable
            {
                const std::optional<Color> now = get();
                if (!now)
                {
                    return false;
                }
                if (!from)
                {
                    from.emplace(*now);
                }
                set(Interpolate(*from, to, progress));
                return true;
            };
            return StartTween(*access.object, options.settings, apply, options.from.valid(), std::move(options.onComplete), caller);
        }

        /// The alpha alone, so that something else can change the colour meanwhile
        TweenHandle TweenAlpha(const sol::object &component, const float to, const float duration,
                               const sol::optional<sol::object> &given)
        {
            constexpr std::string_view caller = "Tween.Alpha";
            ColorAccess access = ColorOf(component, caller);
            Options options = ReadOptions(duration, given, true, caller);
            auto apply = [get = std::move(access.get), set = std::move(access.set), from = ReadFrom<double>(options, "number", caller),
                          to = Checked(static_cast<double>(to), caller, "the alpha")](GameObject &, const float progress) mutable
            {
                const std::optional<Color> now = get();
                if (!now)
                {
                    return false;
                }
                if (!from)
                {
                    from = static_cast<double>(now->a);
                }
                set(Color(now->r, now->g, now->b, static_cast<float>(Interpolate(*from, to, progress))));
                return true;
            };
            return StartTween(*access.object, options.settings, apply, options.from.valid(), std::move(options.onComplete), caller);
        }

        // ===== Any value =====

        /// Tweens from `from` to `to` when both are a T
        template <typename T>
        std::optional<TweenHandle> TweenBetween(GameObject &target, const sol::object &from, const sol::object &to, Options &options,
                                                const ScriptFunction &setter, const std::string_view caller)
        {
            if (!from.is<T>() || !to.is<T>())
            {
                return std::nullopt;
            }
            auto apply = [first = Checked(from.as<T>(), caller, "from"), last = Checked(to.as<T>(), caller, "to"),
                          setter](GameObject &, const float progress)
            { return setter.Call("Tween.Value", Interpolate(first, last, progress)); };
            return StartTween(target, options.settings, apply, false, std::move(options.onComplete), caller);
        }

        TweenHandle TweenValue(const GameObjectRef *const object, const sol::object &from, const sol::object &to, const float duration,
                               const sol::object &setter, const sol::optional<sol::object> &given)
        {
            constexpr std::string_view caller = "Tween.Value";
            const GameObject::Ptr target = Target(object, caller);
            if (setter.get_type() != sol::type::function)
            {
                Raise(caller, "the fifth argument must be a function that takes the value");
            }
            Options options = ReadOptions(duration, given, false, caller);
            const ScriptFunction call(setter.as<sol::main_protected_function>());
            std::optional<TweenHandle> tween = TweenBetween<double>(*target, from, to, options, call, caller);
            tween = tween ? tween : TweenBetween<Vector2>(*target, from, to, options, call, caller);
            tween = tween ? tween : TweenBetween<Vector3>(*target, from, to, options, call, caller);
            tween = tween ? tween : TweenBetween<Color>(*target, from, to, options, call, caller);
            tween = tween ? tween : TweenBetween<Quaternion>(*target, from, to, options, call, caller);
            if (!tween)
            {
                Raise(caller, "from and to must both be numbers, or both a Vector2, Vector3, Color or Quaternion");
            }
            return *tween;
        }

        void BindSpriteAnimation(sol::state &lua)
        {
            using Rendering::SpriteAnimation;
            using Ref = ComponentRef<SpriteAnimation>;
            BindComponentType<SpriteAnimation>(
                lua, "SpriteAnimation",
                // Play() plays the component's own frames, Play("run") a clip
                "Play", [](const Ref &c, const sol::optional<std::string> clip)
                {
                    const auto animation = c.Pin();
                    if (!clip)
                    {
                        animation->Play();
                    }
                    else if (!animation->Play(*clip))
                    {
                        Raise("SpriteAnimation:Play", std::format("there is no clip '{}' (AddClip makes one)", *clip));
                    }
                },
                "Stop", Forward<Ref, &SpriteAnimation::Stop>(),
                "IsPlaying", Forward<Ref, &SpriteAnimation::IsPlaying>(),
                "GetFrame", Forward<Ref, &SpriteAnimation::GetFrame>(),
                "SetFrame", Forward<Ref, &SpriteAnimation::SetFrame>(),
                "GetClip", [](const Ref &c) -> sol::optional<std::string>
                {
                    const std::string name = c.Pin()->GetClipName();
                    return name.empty() ? sol::nullopt : sol::optional<std::string>(name);
                },
                // AddClip(name, firstFrame, frameCount, framesPerSecond?, loop?): the last two are the component's unless given
                "AddClip", [](const Ref &c, const std::string &name, const int first, const int count, const sol::optional<float> speed,
                              const sol::optional<bool> loop)
                {
                    if (name.empty())
                    {
                        Raise("SpriteAnimation:AddClip", "the clip needs a name");
                    }
                    const auto animation = c.Pin();
                    Rendering::SpriteClip clip;
                    clip.firstFrame = first;
                    clip.frameCount = count;
                    clip.framesPerSecond = speed.value_or(animation->framesPerSecond);
                    clip.loop = loop.value_or(animation->loop);
                    animation->AddClip(name, clip);
                },
                "SetSheet", [](const Ref &c, const int columns, const int rows)
                {
                    const auto animation = c.Pin();
                    animation->columns = columns;
                    animation->rows = rows;
                },
                "GetSheet", [](const Ref &c)
                {
                    const auto animation = c.Pin();
                    return std::make_tuple(animation->columns, animation->rows);
                },
                "SetFrames", [](const Ref &c, const int first, const int count)
                {
                    const auto animation = c.Pin();
                    animation->firstFrame = first;
                    animation->frameCount = count;
                },
                "GetFrames", [](const Ref &c)
                {
                    const auto animation = c.Pin();
                    return std::make_tuple(animation->firstFrame, animation->frameCount);
                },
                "SetFramesPerSecond", [](const Ref &c, const float speed) { c.Pin()->framesPerSecond = speed; },
                "GetFramesPerSecond", [](const Ref &c) { return c.Pin()->framesPerSecond; },
                "SetLoop", [](const Ref &c, const bool loop) { c.Pin()->loop = loop; },
                "GetLoop", [](const Ref &c) { return c.Pin()->loop; },
                "SetPlayOnStart", [](const Ref &c, const bool play) { c.Pin()->playOnStart = play; },
                "GetPlayOnStart", [](const Ref &c) { return c.Pin()->playOnStart; });
        }
    }

    void BindTweens(LuaRuntime &runtime)
    {
        auto &lua = runtime.GetState();
        // One type for both: Tween.Position(...) starts one, and what it returns is a Tween
        lua.new_usertype<TweenHandle>(
            "Tween", sol::no_constructor,
            "Position", PlaceTween<&Positionable::GetPosition, &Positionable::SetPosition, Vector3>("Tween.Position", "Vector3"),
            "LocalPosition",
            PlaceTween<&Positionable::GetLocalPosition, &Positionable::SetLocalPosition, Vector3>("Tween.LocalPosition", "Vector3"),
            "Rotation", PlaceTween<&Positionable::GetRotation, &Positionable::SetRotation, Quaternion>("Tween.Rotation", "Quaternion"),
            "LocalRotation",
            PlaceTween<&Positionable::GetLocalRotation, &Positionable::SetLocalRotation, Quaternion>("Tween.LocalRotation", "Quaternion"),
            "Scale", PlaceTween<&Positionable::GetScale, &Positionable::SetScale, Vector3>("Tween.Scale", "Vector3"),
            "LocalScale", PlaceTween<&Positionable::GetLocalScale, &Positionable::SetLocalScale, Vector3>("Tween.LocalScale", "Vector3"),
            // Lambdas, not the functions themselves: sol turns an exception out of a lambda into a Lua error
            "Color", [](const sol::object &component, const Color &to, const float duration, const sol::optional<sol::object> options)
            { return TweenColor(component, to, duration, options); },
            "Alpha", [](const sol::object &component, const float to, const float duration, const sol::optional<sol::object> options)
            { return TweenAlpha(component, to, duration, options); },
            "Value", [](const GameObjectRef *const object, const sol::object &from, const sol::object &to, const float duration,
                        const sol::object &setter, const sol::optional<sol::object> options)
            { return TweenValue(object, from, to, duration, setter, options); },
            "StopAll", [](const GameObjectRef *const object)
            {
                const GameObject::Ptr target = Target(object, "Tween.StopAll");
                if (const Scene *const scene = target->GetScene())
                {
                    scene->GetTweens().StopAll(*target);
                }
            },
            // The curve alone, for a value the script changes itself
            "Ease", [](const std::string &name, const float t)
            { return Tweening::ApplyEase(ParseName<Tweening::Ease>(name, "Tween.Ease"), t); },
            "Stop", [](const TweenHandle &tween) { tween.Stop(); },
            "IsRunning", [](const TweenHandle &tween) { return tween.IsRunning(); });

        BindSpriteAnimation(lua);
    }
}
