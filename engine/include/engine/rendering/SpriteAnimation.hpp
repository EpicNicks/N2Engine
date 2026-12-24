#pragma once

#include <cstddef>
#include <map>
#include <string>

#include <math/Vector2.hpp>

#include "engine/serialization/ComponentSerializer.hpp"

namespace N2Engine::Rendering
{
    /// A sheet of frames of the same size: a texture cut in columns and rows. Frames are numbered from 0, from left to right and
    /// then from top to bottom. Every value is good: what makes no sense is cut to what does.
    struct SpriteSheet
    {
        static constexpr int kMaxSide = 1024;

        int columns = 1;
        int rows = 1;

        [[nodiscard]] int CellCount() const;

        /// A part of a texture, in uv with v up, as Sprite2D::SetRegion and UI::Image::SetRegion take it
        struct Region
        {
            Math::Vector2 offset{0.0f, 0.0f};
            Math::Vector2 size{1.0f, 1.0f};
        };
        [[nodiscard]] Region RegionOf(int frame) const;
    };

    /// A run of frames of a sheet
    struct SpriteClip
    {
        int firstFrame = 0;
        int frameCount = 0; ///< 0: to the end of the sheet
        float framesPerSecond = 12.0f;
        bool loop = true;
    };

    /**
     * Plays frames of a sprite sheet on its object (docs/tweens.html#sprites): it sets the part of the texture that the object's
     * Sprite2D shows, and its UI Image's when it has one. The texture, size and colour stay theirs.
     *
     * Runs in OnLateUpdate by scaled time, so what a script plays in OnUpdate shows in the same frame. Presentation only: which
     * frame it is at is not saved, not replicated and no part of a snapshot.
     */
    class SpriteAnimation final : public SerializableComponent
    {
    public:
        static constexpr bool IsSingleton = true;

        explicit SpriteAnimation(GameObject &gameObject);

        [[nodiscard]] std::string GetTypeName() const override { return "SpriteAnimation"; }

        void OnAttach() override;
        void OnLateUpdate() override;

        /// Plays the component's own frames from the first one. When they are playing already they just go on.
        void Play();
        /// Plays a clip that AddClip made. False, changing nothing, when there is none of that name.
        bool Play(const std::string &clip);
        /// Stays at the frame it is at. The next Play begins at the first one.
        void Stop();
        /// False once a clip that does not loop is at its end
        [[nodiscard]] bool IsPlaying() const { return _playing; }
        /// The frame it shows, counted in the whole sheet
        [[nodiscard]] int GetFrame() const;
        /// Goes to a frame of what it plays, or played last, counted in the whole sheet; one outside is cut to the nearest
        void SetFrame(int frame);
        /// The name of the clip it plays, or played last; empty for the component's own frames
        [[nodiscard]] const std::string &GetClipName() const { return _clipName; }

        /// Adds a clip or replaces the one of that name; one that is playing changes at once. Clips are not saved.
        void AddClip(const std::string &name, const SpriteClip &clip);

        /// One frame of `deltaTime` seconds (OnLateUpdate does it)
        void Step(float deltaTime);

        // Settings, all saved with the scene

        int columns = 1;
        int rows = 1;
        int firstFrame = 0;
        int frameCount = 0; ///< 0: to the end of the sheet
        float framesPerSecond = 12.0f;
        bool loop = true;
        bool playOnStart = true;

    private:
        /// What it plays, cut to the sheet: at least one frame
        [[nodiscard]] SpriteClip Current() const;
        void Begin(std::string clip);
        /// Puts the frame on the Sprite2D and the Image
        void Show() const;

        std::map<std::string, SpriteClip> _clips;
        std::string _clipName;
        double _position = 0.0;  // in frames since the first one of the clip
        bool _playing = false;
        bool _justBegun = false; // its time counts from the next frame
        bool _commanded = false; // Play or Stop came before OnAttach, or it has started already
    };
}
