#pragma once

#include <memory>
#include <span>
#include <string>

#include <AL/al.h>

#include "engine/serialization/ComponentSerializer.hpp"

namespace N2Engine::Audio
{
    class AudioClip;

    class AudioSource : public SerializableComponent
    {
    public:
        explicit AudioSource(GameObject& gameObject);
        ~AudioSource() override;

        [[nodiscard]] std::string GetTypeName() const override;

        // Playback (Unity's semantics)
        /// Plays the clip from the beginning, also when it's already playing or paused (a restart, which
        /// doesn't count against the group's limit twice). Refused if the group is full of other sounds.
        void Play();
        /// Play, started on the exact output sample of the DSP time dspTime (AudioSystem::GetDspTime) instead of now.
        /// A time already reached plays at once. Sources scheduled for the same time start on the same sample and stay
        /// aligned (music stems). Natively IsPlaying is true from the call; on the web the start waits for the first
        /// AudioSystem::Update at or after the time. Play, Stop or Pause before then cancels it.
        void PlayScheduled(double dspTime);
        /// Playback position in seconds into the clip (0 without a source); for a looping clip, within the current loop
        [[nodiscard]] float GetTime() const;
        /// Moves a playing or paused source's position (clamped to the clip's length); Play and PlayScheduled always
        /// start from the beginning
        void SetTime(float seconds);
        /// Pauses where it is; UnPause resumes from there, Play starts over
        void Pause();
        /// Resumes a paused source from where it was paused (if its group has room); does nothing otherwise
        void UnPause();
        void Stop();
        [[nodiscard]] bool IsPlaying() const;
        [[nodiscard]] bool IsPaused() const;

        // Properties
        void SetClip(std::shared_ptr<AudioClip> clip);
        [[nodiscard]] std::shared_ptr<AudioClip> GetClip() const { return _clip; }

        void SetVolume(float volume);
        [[nodiscard]] float GetVolume() const { return _volume; }

        void SetPitch(float pitch);
        [[nodiscard]] float GetPitch() const { return _pitch; }

        void SetLoop(bool loop);
        [[nodiscard]] bool GetLoop() const { return _loop; }

        void SetSpatial(bool spatial);
        [[nodiscard]] bool GetSpatial() const { return _spatial; }

        void SetMixerGroup(const std::string& group);
        [[nodiscard]] const std::string& GetMixerGroup() const { return _mixerGroup; }

        /// Whether it starts playing its clip when enabled
        void SetPlayOnAwake(bool playOnAwake) { _playOnAwake = playOnAwake; }
        [[nodiscard]] bool GetPlayOnAwake() const { return _playOnAwake; }

        /// Re-applies volume and pitch with the mixer group's current settings (AudioSystem calls this
        /// when a group changes, so it reaches sounds that are already playing)
        void ApplyMixing();

        /// The OpenAL source id while it has one (0 otherwise); for diagnostics and tests
        [[nodiscard]] ALuint GetSourceHandle() const { return _source; }
        /// AudioSystem calls this on Shutdown: the OpenAL context is going away, so the id is meaningless
        void ForgetSource() { _source = 0; }

        // 3D audio settings
        void SetMinDistance(float distance);
        void SetMaxDistance(float distance);
        void SetRolloffFactor(float factor);
        [[nodiscard]] float GetMinDistance() const { return _minDistance; }
        [[nodiscard]] float GetMaxDistance() const { return _maxDistance; }
        [[nodiscard]] float GetRolloffFactor() const { return _rolloffFactor; }

        // Lifecycle
        void OnEnable() override;
        void OnDisable() override;
        void OnDestroy() override;
        void OnLateUpdate() override;
        /// Fields set by name (the editor, replication, a native plugin) reach a source that is playing
        void OnEditorFieldsChanged(std::span<const std::string> changed) override;

        static constexpr bool IsSingleton = false;

    private:
        void EnsureSource();
        /// Everything Play does before starting: checks, a source, the clip bound and mixing applied. False: don't start
        bool PrepareToPlay();
        /// Whether the mixer group's maxConcurrent leaves room for this source to play
        [[nodiscard]] bool HasRoomInGroup() const;
        void UpdateVolume();
        void UpdatePosition();

        ALuint _source = 0;
        std::shared_ptr<AudioClip> _clip;

        float _volume = 1.0f;
        float _pitch = 1.0f;
        bool _loop = false;
        bool _spatial = true;
        bool _playOnAwake = false;

        float _minDistance = 1.0f;
        float _maxDistance = 100.0f;
        float _rolloffFactor = 1.0f;

        std::string _mixerGroup = "SFX";
    };
}