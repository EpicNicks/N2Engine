#include "engine/rendering/SpriteAnimation.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

#include "engine/GameObjectScene.hpp"
#include "engine/Time.hpp"
#include "engine/rendering/Sprite2D.hpp"
#include "engine/ui/Image.hpp"

namespace N2Engine::Rendering
{
    int SpriteSheet::CellCount() const
    {
        return std::clamp(columns, 1, kMaxSide) * std::clamp(rows, 1, kMaxSide);
    }

    SpriteSheet::Region SpriteSheet::RegionOf(const int frame) const
    {
        const int across = std::clamp(columns, 1, kMaxSide);
        const int down = std::clamp(rows, 1, kMaxSide);
        const int cell = std::clamp(frame, 0, across * down - 1);
        const auto width = static_cast<float>(across);
        const auto height = static_cast<float>(down);
        Region region;
        region.size = Math::Vector2(1.0f / width, 1.0f / height);
        region.offset = Math::Vector2(static_cast<float>(cell % across) / width,
                                      static_cast<float>(down - 1 - cell / across) / height);
        return region;
    }

    SpriteAnimation::SpriteAnimation(GameObject &gameObject) : SerializableComponent(gameObject)
    {
        RegisterMember("columns", columns).Range(1, SpriteSheet::kMaxSide).Tooltip("How many frames stand side by side in the texture");
        RegisterMember("rows", rows).Range(1, SpriteSheet::kMaxSide).Tooltip("How many rows of frames the texture has");
        RegisterMember("firstFrame", firstFrame).Range(0, SpriteSheet::kMaxSide * SpriteSheet::kMaxSide - 1)
            .Tooltip("Frames are numbered from 0, left to right, then top to bottom");
        RegisterMember("frameCount", frameCount).Range(0, SpriteSheet::kMaxSide * SpriteSheet::kMaxSide)
            .Tooltip("How many frames to play; 0: all to the end of the sheet");
        RegisterMember("framesPerSecond", framesPerSecond).Range(0.0, 1000.0).Tooltip("0 stands still");
        RegisterMember("loop", loop).Tooltip("Off: it stops at the last frame");
        RegisterMember("playOnStart", playOnStart).Tooltip("Off: a script calls Play");
    }

    void SpriteAnimation::OnAttach()
    {
        // Also after its object was moved in the hierarchy, or a script has said what to do already
        if (playOnStart && !_commanded)
        {
            Play();
        }
        _commanded = true;
    }

    void SpriteAnimation::OnLateUpdate()
    {
        if (std::exchange(_justBegun, false))
        {
            Show(); // again: the Sprite2D may be newer than the Play
            return;
        }
        Step(Time::GetDeltaTime());
    }

    SpriteClip SpriteAnimation::Current() const
    {
        SpriteClip clip{firstFrame, frameCount, framesPerSecond, loop};
        if (const auto it = _clips.find(_clipName); it != _clips.end())
        {
            clip = it->second;
        }
        const int cells = SpriteSheet{columns, rows}.CellCount();
        clip.firstFrame = std::clamp(clip.firstFrame, 0, cells - 1);
        const int rest = cells - clip.firstFrame;
        clip.frameCount = clip.frameCount <= 0 ? rest : std::min(clip.frameCount, rest);
        if (!std::isfinite(clip.framesPerSecond) || clip.framesPerSecond < 0.0f)
        {
            clip.framesPerSecond = 0.0f;
        }
        return clip;
    }

    void SpriteAnimation::Begin(std::string clip)
    {
        _commanded = true;
        if (_playing && _clipName == clip)
        {
            return;
        }
        _clipName = std::move(clip);
        _position = 0.0;
        _playing = true;
        _justBegun = true;
        Show();
    }

    void SpriteAnimation::Play()
    {
        Begin({});
    }

    bool SpriteAnimation::Play(const std::string &clip)
    {
        if (!_clips.contains(clip))
        {
            return false;
        }
        Begin(clip);
        return true;
    }

    void SpriteAnimation::Stop()
    {
        _commanded = true;
        _playing = false;
        _justBegun = false;
    }

    int SpriteAnimation::GetFrame() const
    {
        const SpriteClip clip = Current();
        const double last = clip.frameCount - 1;
        return clip.firstFrame + static_cast<int>(std::min(std::floor(_position), last));
    }

    void SpriteAnimation::SetFrame(const int frame)
    {
        const SpriteClip clip = Current();
        _position = std::clamp(frame, clip.firstFrame, clip.firstFrame + clip.frameCount - 1) - clip.firstFrame;
        Show();
    }

    void SpriteAnimation::AddClip(const std::string &name, const SpriteClip &clip)
    {
        if (!name.empty()) // the empty name is the component's own frames
        {
            _clips.insert_or_assign(name, clip);
        }
    }

    void SpriteAnimation::Step(const float deltaTime)
    {
        if (!_playing)
        {
            return;
        }
        const SpriteClip clip = Current();
        if (std::isfinite(deltaTime) && deltaTime > 0.0f)
        {
            _position += static_cast<double>(deltaTime) * clip.framesPerSecond;
        }
        // Also when the clip got shorter meanwhile
        if (_position >= clip.frameCount)
        {
            if (clip.loop)
            {
                _position = std::fmod(_position, clip.frameCount);
            }
            else
            {
                _position = clip.frameCount - 1;
                _playing = false;
            }
        }
        Show();
    }

    void SpriteAnimation::Show() const
    {
        const SpriteSheet::Region region = SpriteSheet{columns, rows}.RegionOf(GetFrame());
        if (auto *sprite = GetGameObject().GetComponent<Sprite2D>())
        {
            sprite->SetRegion(region.offset, region.size);
        }
        if (auto *image = GetGameObject().GetComponent<UI::Image>())
        {
            image->SetRegion(region.offset, region.size);
        }
    }
}
