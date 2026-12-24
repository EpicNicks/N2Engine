#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <math/Quaternion.hpp>
#include <math/Vector3.hpp>

#include "engine/animation/AnimationClip.hpp"
#include "engine/serialization/ComponentSerializer.hpp"

namespace N2Engine
{
    class Scene;
}

namespace N2Engine::Animation
{
    /// How Animator::Play begins a clip
    struct PlayOptions
    {
        /// Seconds over which it goes from what it plays now to the new clip
        float fade = 0.0f;
        /// Whether the clip starts again at its end; without a value, as Animator::SetLoop says
        std::optional<bool> loop{};
    };

    /**
     * Plays a model's animations on the objects under its own (docs/animation.html): each clip moves the objects whose names
     * and places in the hierarchy are those of the clip's nodes, so what hangs on a bone follows it. Model::Instantiate gives
     * the root of a model with animations one that has them all.
     *
     * It moves the objects after every Update and before any LateUpdate, by the frame's scaled delta time. So a script sees
     * the finished pose, and may change it, in LateUpdate. It is what players see and no part of the simulation: nothing of
     * it is replicated or in a rollback snapshot.
     *
     * Without the module (N2ENGINE_USE_ANIMATION) it keeps its settings and Play does nothing.
     */
    class Animator final : public SerializableComponent
    {
    public:
        /// Clips that are faded at once. One more drops the oldest.
        static constexpr std::size_t kMostFades = 8;

        explicit Animator(GameObject &gameObject);
        ~Animator() override;

        [[nodiscard]] std::string GetTypeName() const override;
        void OnAttach() override;
        void OnDestroy() override;

        /// Whether this build has the module
        [[nodiscard]] static bool IsInBuild();

        /**
         * Plays the clip of GetClips() with this name from its beginning; false, with a warning, when there is none. The one
         * that is playing already plays on, so this may be called every frame. One that has ended starts again.
         */
        bool Play(std::string_view clipName, const PlayOptions &options = {});
        /// Any clip, also one of another model whose skeleton has the same names. False, with a warning, for a null one.
        bool Play(std::shared_ptr<AnimationClip> clip, const PlayOptions &options = {});
        /// Stops, and puts the objects back where they were before the first Play
        void Stop();

        /// Whether a clip plays that has not come to its end
        [[nodiscard]] bool IsPlaying() const;
        /// What was played last, also after its end; null after Stop
        [[nodiscard]] std::shared_ptr<AnimationClip> GetClip() const;
        /// Where that clip is, in seconds; 0 when there is none
        [[nodiscard]] float GetTime() const;
        /// Within the clip's length: past it, a loop goes round and another stands at the end
        void SetTime(float seconds);

        [[nodiscard]] const std::vector<std::shared_ptr<AnimationClip>> &GetClips() const { return _clips; }
        void SetClips(std::vector<std::shared_ptr<AnimationClip>> clips) { _clips = std::move(clips); }
        /// How fast time passes for the clips; 0 holds them. It doesn't change how long a fade takes.
        [[nodiscard]] float GetSpeed() const { return _speed; }
        void SetSpeed(float speed);
        [[nodiscard]] bool GetLoop() const { return _loop; }
        /// For the clips played from now on
        void SetLoop(const bool loop) { _loop = loop; }
        /// Whether it plays the first of its clips when the scene starts
        [[nodiscard]] bool GetPlayOnStart() const { return _playOnStart; }
        void SetPlayOnStart(const bool play) { _playOnStart = play; }

        /// Lets `deltaTime` seconds pass and moves the objects. UpdateAll calls it.
        void Step(float deltaTime);
        /// Steps every active Animator of the scene. Scene::LateUpdate calls it before any component's.
        static void UpdateAll(const Scene &scene, float deltaTime);

        static constexpr bool IsSingleton = true;

    private:
        struct Pose
        {
            Math::Vector3 position{0.0f, 0.0f, 0.0f};
            Math::Quaternion rotation = Math::Quaternion::Identity;
            Math::Vector3 scale{1.0f, 1.0f, 1.0f};
        };
        /// An object it moves
        struct Bone
        {
            std::weak_ptr<GameObject> object;
            Pose rest; // where it was before the first clip
        };
        /// A clip that plays
        struct Track
        {
            std::shared_ptr<AnimationClip> clip;
            std::vector<std::size_t> bones; // for each channel, into _bones, or kNoBone
            std::vector<std::size_t> keys;  // for each channel, where SampleChannel was last
            float time = 0.0f;
            float fade = 0.0f;
            float faded = 0.0f;
            bool loop = true;
            bool isNew = true; // the first step shows the clip's beginning, and begins the fade
            bool held = false; // SetTime: the next step shows that moment
        };
        static constexpr std::size_t kNoBone = static_cast<std::size_t>(-1);

        /// Finds the objects a clip moves
        [[nodiscard]] std::vector<std::size_t> Bind(const AnimationClip &clip);
        [[nodiscard]] std::size_t BoneOf(GameObject &object);
        static void MoveTo(Track &track, float time);

        std::vector<std::shared_ptr<AnimationClip>> _clips;
        bool _playOnStart = false;
        bool _loop = true;
        float _speed = 1.0f;

        std::vector<Bone> _bones;
        std::unordered_map<const GameObject *, std::size_t> _boneOf;
        std::vector<Track> _tracks; // the last is what was played last; each covers those before it by its fade
        std::vector<Pose> _pose;
        std::vector<Pose> _trackPose;
        bool _listed = false;
    };
}
