#pragma once

#include <array>
#include <cstddef>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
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
        /// Which layer it plays on, 0 to Animator::kLayers - 1: a higher one covers those below it
        int layer = 0;
        /// For a clip that doesn't loop: it fades out over its last so many seconds, and leaves its layer
        std::optional<float> fadeOut{};
    };

    /**
     * Plays a model's animations on the objects under its own (docs/animation.html): each clip moves the objects whose names
     * and places in the hierarchy are those of the clip's nodes, so what hangs on a bone follows it. Model::Instantiate gives
     * the root of a model with animations one that has them all.
     *
     * It moves the objects after every Update and before any LateUpdate, by the frame's scaled delta time. So a script sees
     * the finished pose, and may change it, in LateUpdate. Layers let a clip move a part of the body over another. It is what players see and no part of the simulation: nothing of
     * it is replicated or in a rollback snapshot.
     *
     * Without the module (N2ENGINE_USE_ANIMATION) it keeps its settings and Play does nothing.
     */
    class Animator final : public SerializableComponent
    {
    public:
        /// Clips that are faded at once on a layer. One more drops the oldest.
        static constexpr std::size_t kMostFades = 8;
        static constexpr int kLayers = 8;
        static constexpr std::size_t kMostEvents = 1024;

        /// A name that Component::OnAnimationEvent gets when a clip passes a moment
        struct Event
        {
            std::string clip;
            float time = 0.0f;
            std::string name;
        };

        explicit Animator(GameObject &gameObject);
        ~Animator() override;

        [[nodiscard]] std::string GetTypeName() const override;
        void OnAttach() override;
        void OnDestroy() override;

        /// Whether this build has the module
        [[nodiscard]] static bool IsInBuild();

        /**
         * Plays the clip of GetClips() with this name from its beginning; false, with a warning, when there is none. The one
         * that is playing on that layer already plays on, so this may be called every frame. One that has ended starts again.
         */
        bool Play(std::string_view clipName, const PlayOptions &options = {});
        /// Any clip, also one of another model whose skeleton has the same names. False, with a warning, for a null one.
        bool Play(std::shared_ptr<AnimationClip> clip, const PlayOptions &options = {});
        /**
         * Plays several clips as one, mixed by a number (SetBlend), such as standing, walking and running by speed. `at` is the
         * number at which each clip shows alone, in rising order; between two it is a mix of both, and past the ends the end
         * one. They keep step: each is as far through itself as the others. False, with a warning, for a name that is not
         * there or numbers that don't rise. The same ones again play on.
         */
        bool PlayBlend(const std::vector<std::string> &clipNames, const std::vector<float> &at, const PlayOptions &options = {});
        /// The number that mixes the clips of what PlayBlend played last on the layer; 0 until it is set
        void SetBlend(float value, int layer = 0);
        [[nodiscard]] float GetBlend(int layer = 0) const;

        /// Stops every layer, and puts the objects back where they were before the first Play
        void Stop();
        /// Stops one layer, over `fade` seconds: the layers below show again, or where the objects were before the first Play
        void StopLayer(int layer, float fade = 0.0f);

        /// Whether a clip plays on the layer that has not come to its end
        [[nodiscard]] bool IsPlaying(int layer = 0) const;
        /// What was played last on the layer, also after its end; null after Stop. Of a blend, the clip that shows most.
        [[nodiscard]] std::shared_ptr<AnimationClip> GetClip(int layer = 0) const;
        /// How long that is, in seconds: of a blend, the clips' lengths mixed as they are. 0 when there is none.
        [[nodiscard]] float GetDuration(int layer = 0) const;
        /// Where it is, in seconds; 0 when there is none
        [[nodiscard]] float GetTime(int layer = 0) const;
        /// Within the clip's length: past it, a loop goes round and another stands at the end. No events are sent for it.
        void SetTime(float seconds, int layer = 0);

        /// The layer moves only the objects with these names and everything under them; none: all of them. Not saved.
        void SetLayerMask(int layer, std::vector<std::string> names);
        /// How much the layer covers those below, 0 to 1 (at first). Not saved.
        void SetLayerWeight(int layer, float weight);
        [[nodiscard]] float GetLayerWeight(int layer) const;

        /// Sends `name` to the components of this object each time a clip of that name passes `seconds`; saved with the component.
        /// False for a time below 0 or not finite, or with kMostEvents already.
        bool AddEvent(std::string clipName, float seconds, std::string name);
        void ClearEvents() { _events.clear(); }
        [[nodiscard]] const std::vector<Event> &GetEvents() const { return _events; }

        [[nodiscard]] const std::vector<std::shared_ptr<AnimationClip>> &GetClips() const { return _clips; }
        /// Of a simulated one, other clips than before stop what it plays. Not during a rollback session: snapshots name a clip by
        /// its place in the list.
        void SetClips(std::vector<std::shared_ptr<AnimationClip>> clips);
        /// How fast time passes for the clips; 0 holds them. It doesn't change how long a fade takes.
        [[nodiscard]] float GetSpeed() const { return _speed; }
        void SetSpeed(float speed);
        [[nodiscard]] bool GetLoop() const { return _loop; }
        /// For the clips played from now on
        void SetLoop(const bool loop) { _loop = loop; }
        /// Whether it plays the first of its clips when the scene starts
        [[nodiscard]] bool GetPlayOnStart() const { return _playOnStart; }
        void SetPlayOnStart(const bool play) { _playOnStart = play; }

        /**
         * Whether it is a part of the simulation: it steps once per fixed tick, before any OnFixedUpdate, instead of once per
         * frame, and on the root of a net object rollback snapshots and the state hash cover it. It then plays only clips of
         * GetClips(), and the objects go back to where they were when it was attached (docs/animation.html#simulated).
         */
        [[nodiscard]] bool IsSimulated() const { return _simulated; }
        /// Before it plays anything
        void SetSimulated(bool simulated);

        /// For rollback: whether a snapshot and the state hash cover what it plays. False in a build without the module.
        [[nodiscard]] bool HasSimulationState() const { return _simulated && IsInBuild(); }
        /// Whether an attached Animator has one
        [[nodiscard]] static bool AnySimulationState();
        /// Appends what it plays, its layers' masks and weights, its speed and its loop, and what the objects show when that is not
        /// yet the same (a Play since the last step). Not the clips, nor the events.
        void SaveSimulationState(std::vector<std::byte> &out) const;
        /// Takes back what SaveSimulationState wrote, and moves the objects there. Changes nothing when it can't.
        [[nodiscard]] std::expected<void, std::string> LoadSimulationState(std::span<const std::byte> bytes);
        /// Back to how it was right after it was attached
        [[nodiscard]] std::expected<void, std::string> ResetSimulationState();

        /// Lets `deltaTime` seconds pass and moves the objects; the names of the events it passed, in order. UpdateAll calls it.
        std::vector<std::string> Step(float deltaTime);
        /// Steps every active Animator of the scene, then sends their events: with `simulated` those that are part of the
        /// simulation (Scene::FixedUpdate), else the others (Scene::LateUpdate), in both before any component's.
        static void UpdateAll(const Scene &scene, float deltaTime, bool simulated = false);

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
        /// Where the objects go, and how much of each is said: 0 for one that nothing moves
        struct Shape
        {
            std::vector<Pose> poses;
            std::vector<float> cover;
        };
        struct Part
        {
            std::shared_ptr<AnimationClip> clip;
            std::vector<std::size_t> bones; // for each channel, into _bones, or kNoBone
            std::vector<std::size_t> keys;  // for each channel, where SampleChannel was last
            float at = 0.0f;
        };
        /// What one Play began: a clip, or several that are mixed. Without any it fades to the layers below (StopLayer).
        struct Track
        {
            std::vector<Part> parts;
            float blend = 0.0f;
            float length = 0.0f; // seconds, mixed
            float time = 0.0f;
            float fade = 0.0f;
            float faded = 0.0f;
            std::optional<float> fadeOut;
            bool loop = true;
            bool isNew = true; // the first step shows the beginning, and begins the fade
            bool held = false; // SetTime: the next step shows that moment
        };
        /// The two parts a blend is between, and how much the second shows
        struct Mix
        {
            std::size_t first = 0;
            std::size_t second = 0;
            float weight = 0.0f;
        };
        struct Layer
        {
            std::vector<Track> tracks; // the last is what was played last; each covers those before it by its fade
            std::vector<std::string> mask;
            std::vector<bool> masked; // for each of _bones, whether the layer moves it; made when the counts differ
            float weight = 1.0f;
        };
        static constexpr std::size_t kNoBone = static_cast<std::size_t>(-1);

        /// Finds the objects a clip moves
        [[nodiscard]] std::vector<std::size_t> Bind(const AnimationClip &clip);
        [[nodiscard]] std::size_t BoneOf(GameObject &object);
        [[nodiscard]] static Mix MixOf(const Track &track);
        /// Mixes the length anew, and keeps how far through it is
        static void Measure(Track &track);
        static void MoveTo(Track &track, float time);
        /// The layer's track that was played last; null when the layer has none, or stops, or doesn't exist
        [[nodiscard]] const Track *Top(int layer) const;
        [[nodiscard]] Track *Top(int layer) { return const_cast<Track *>(std::as_const(*this).Top(layer)); }
        [[nodiscard]] bool HasTracks() const;
        [[nodiscard]] Part MakePart(std::shared_ptr<AnimationClip> clip, float at);
        bool Begin(Track track, const PlayOptions &options);
        void Advance(Layer &layer, float passed, std::vector<std::string> &events);
        void Collect(const Track &track, float passed, std::vector<std::string> &events) const;
        /// _speed, which a file can set to anything, within its range
        [[nodiscard]] float Speed() const;
        void SaveLayers(std::vector<std::byte> &out) const;
        /// Moves an object: of a simulated one to the bit, whatever stood there before
        void Place(const Bone &bone, const Pose &pose) const;
        void Sample(Track &track);
        void Mask(Layer &layer) const;
        void PutBack();
        /// Simulated: notes where the objects of all clips are, once, so that every peer goes back to the same place
        void Capture();
        /// Moves the objects to what the layers say now
        void MoveObjects();

        std::vector<std::shared_ptr<AnimationClip>> _clips;
        bool _playOnStart = false;
        bool _loop = true;
        float _speed = 1.0f;

        std::vector<Bone> _bones;
        std::unordered_map<const GameObject *, std::size_t> _boneOf;
        std::array<Layer, kLayers> _layers;
        std::vector<Event> _events;
        bool _simulated = false;
        bool _captured = false;
        std::vector<std::byte> _attached; // the simulation state right after OnAttach
        std::vector<std::byte> _shown;    // simulated: the layers that the objects show; empty while they are at rest
        // Scratch of Step
        std::vector<Pose> _pose;
        Shape _layerShape;
        Shape _trackShape;
        Shape _partShape;
        bool _listed = false;
    };
}
