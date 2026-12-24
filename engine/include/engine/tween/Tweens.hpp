#pragma once

#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "engine/tween/Easing.hpp"

namespace N2Engine
{
    class GameObject;
    class Scene;
}

namespace N2Engine::Tweening
{
    struct TweenSettings
    {
        static constexpr int kEndless = -1;

        float duration = 1.0f; ///< seconds that one play takes; 0 sets the last value at once
        float delay = 0.0f;    ///< seconds before the first play
        Ease ease = Ease::Linear;
        int loops = 1;         ///< how many times it plays; kEndless: until it is stopped
        bool yoyo = false;     ///< every second play goes backwards
    };

    struct TweenState;

    /// One tween, for whoever wants to stop it or know whether it runs. It keeps nothing alive.
    class TweenHandle
    {
    public:
        TweenHandle() = default;
        explicit TweenHandle(const std::shared_ptr<TweenState> &state) : _state(state) {}

        /// True until it has completed, failed or been stopped, also during its delay and while its object is inactive
        [[nodiscard]] bool IsRunning() const;
        /// Ends it where it is: the value stays, and its completion callback is not called. Does nothing once it is over.
        void Stop() const;

    private:
        std::weak_ptr<TweenState> _state;
    };

    /// Coroutine wait: until a tween is over, whatever ended it
    class WaitForTween
    {
    public:
        explicit WaitForTween(TweenHandle tween) : _tween(std::move(tween)) {}
        bool Wait() { return _tween.IsRunning(); }

    private:
        TweenHandle _tween;
    };

    /**
     * The tweens of one scene (docs/tweens.html): values that change over time by an easing curve. Every tween belongs to a
     * GameObject of the scene. It ends without a word when that object is destroyed or leaves the scene, and stands still while
     * the object is inactive.
     *
     * Scene::AdvanceTweens advances them once a frame, by scaled time, before the fixed ticks and before OnUpdate. So the time of
     * a tween counts from the frame after the one it was started in, wherever that was. They run in the order they were started.
     *
     * Presentation only: no part of a snapshot, a replay's state or replication.
     */
    class Tweens
    {
    public:
        /// Sets the value for an eased progress: 0 is the beginning and 1 the end; some curves go outside. False ends the tween.
        using Apply = std::function<bool(GameObject &target, float progress)>;

        explicit Tweens(const Scene &scene) : _scene(scene) {}
        Tweens(const Tweens &) = delete;
        Tweens &operator=(const Tweens &) = delete;

        /// Starts a tween of an object of this scene. Nothing is applied before the next Advance. What is wrong with the settings
        /// otherwise, or that the object is in another scene or in none.
        std::expected<TweenHandle, std::string> Start(GameObject &target, const TweenSettings &settings, Apply apply,
                                                      std::function<void()> onComplete = {});
        /// Ends the tweens of an object, as TweenHandle::Stop does. Those of its children go on.
        void StopAll(const GameObject &target);
        /// Ends all of them
        void Clear();

        /// One frame of `deltaTime` seconds. An exception out of a callback is logged and ends that tween only.
        void Advance(float deltaTime);

        /// How many are running
        [[nodiscard]] std::size_t Count() const;

    private:
        void Step(TweenState &tween, float deltaTime) const;

        const Scene &_scene;
        std::vector<std::shared_ptr<TweenState>> _tweens; // in the order they were started
        bool _advancing = false;                          // the list only grows meanwhile
    };
}
