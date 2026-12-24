#include "engine/tween/Tweens.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <format>
#include <utility>

#include "engine/GameObject.hpp"
#include "engine/Logger.hpp"

namespace N2Engine::Tweening
{
    struct TweenState
    {
        std::weak_ptr<GameObject> target;
        TweenSettings settings;
        Tweens::Apply apply;
        std::function<void()> onComplete;
        double elapsed = 0.0; // with the delay
        bool ended = false;
    };

    bool TweenHandle::IsRunning() const
    {
        const auto state = _state.lock();
        return state && !state->ended;
    }

    void TweenHandle::Stop() const
    {
        if (const auto state = _state.lock())
        {
            state->ended = true;
        }
    }

    std::expected<TweenHandle, std::string> Tweens::Start(GameObject &target, const TweenSettings &settings, Apply apply,
                                                          std::function<void()> onComplete)
    {
        if (!std::isfinite(settings.duration) || settings.duration < 0.0f)
        {
            return std::unexpected("the duration must be a finite number of seconds >= 0");
        }
        if (!std::isfinite(settings.delay) || settings.delay < 0.0f)
        {
            return std::unexpected("the delay must be a finite number of seconds >= 0");
        }
        if (settings.loops < 1 && settings.loops != TweenSettings::kEndless)
        {
            return std::unexpected("loops must be 1 or more, or -1 for no end");
        }
        if (settings.loops == TweenSettings::kEndless && settings.duration == 0.0f)
        {
            return std::unexpected("a tween without an end (loops = -1) needs a duration above 0");
        }
        if (target.GetScene() != &_scene)
        {
            return std::unexpected(std::format("the GameObject '{}' is not in the scene", target.GetName()));
        }
        auto state = std::make_shared<TweenState>();
        state->target = target.weak_from_this();
        state->settings = settings;
        state->apply = std::move(apply);
        state->onComplete = std::move(onComplete);
        _tweens.push_back(state);
        return TweenHandle(state);
    }

    void Tweens::StopAll(const GameObject &target)
    {
        for (const auto &tween : _tweens)
        {
            if (tween->target.lock().get() == &target)
            {
                tween->ended = true;
            }
        }
    }

    void Tweens::Clear()
    {
        for (const auto &tween : _tweens)
        {
            tween->ended = true; // for the handles, and for a pass that is under way
        }
        if (!_advancing)
        {
            _tweens.clear();
        }
    }

    std::size_t Tweens::Count() const
    {
        return static_cast<std::size_t>(std::ranges::count_if(_tweens, [](const auto &tween) { return !tween->ended; }));
    }

    void Tweens::Advance(const float deltaTime)
    {
        if (_advancing || _tweens.empty())
        {
            return; // a callback that ticks the scene: the outer pass goes on
        }
        _advancing = true;
        const float seconds = std::isfinite(deltaTime) && deltaTime > 0.0f ? deltaTime : 0.0f;
        const std::size_t count = _tweens.size(); // those that a callback starts count from the next frame
        for (std::size_t i = 0; i < count; ++i)
        {
            const std::shared_ptr<TweenState> tween = _tweens[i]; // a copy: a callback can grow the list
            if (tween->ended)
            {
                continue;
            }
            try
            {
                Step(*tween, seconds);
            }
            catch (const std::exception &e)
            {
                tween->ended = true;
                Logger::Error(std::format("Tween callback threw and its tween was stopped: {}", e.what()));
            }
            catch (...)
            {
                tween->ended = true;
                Logger::Error("Tween callback threw a non-standard exception and its tween was stopped");
            }
        }
        _advancing = false;
        std::erase_if(_tweens, [](const auto &tween) { return tween->ended; });
    }

    void Tweens::Step(TweenState &tween, const float deltaTime) const
    {
        const std::shared_ptr<GameObject> target = tween.target.lock();
        if (!target || target->IsDestroyed() || target->GetScene() != &_scene)
        {
            tween.ended = true;
            return;
        }
        if (!target->IsActiveInHierarchy())
        {
            return;
        }
        const TweenSettings &settings = tween.settings;
        const double delay = settings.delay;
        const double duration = settings.duration;
        tween.elapsed += static_cast<double>(deltaTime);
        double time = tween.elapsed - delay;
        if (time < 0.0)
        {
            return;
        }

        const bool endless = settings.loops == TweenSettings::kEndless;
        const bool finished = !endless && time >= duration * settings.loops;
        float progress = settings.yoyo && settings.loops % 2 == 0 ? 0.0f : 1.0f; // where the last play ends
        if (!finished)
        {
            // Not finished, so the duration is above 0. Two plays are a whole round, and taking the rounds away keeps an endless
            // tween as smooth after a day as at first.
            if (endless)
            {
                time = std::fmod(time, 2.0 * duration);
                tween.elapsed = delay + time;
            }
            const double plays = time / duration;
            const double play = std::floor(plays);
            const auto part = static_cast<float>(plays - play);
            progress = settings.yoyo && std::fmod(play, 2.0) != 0.0 ? 1.0f - part : part;
        }

        if (!tween.apply(*target, ApplyEase(settings.ease, progress)))
        {
            tween.ended = true;
            return;
        }
        if (finished && !tween.ended) // its own callback may have stopped it
        {
            tween.ended = true;
            if (tween.onComplete)
            {
                tween.onComplete();
            }
        }
    }
}
