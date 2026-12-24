#include "engine/animation/Animator.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"
#include "engine/animation/Sampling.hpp"
#include "engine/common/ScriptUtils.hpp"
#include "engine/sceneManagement/Scene.hpp"

namespace N2Engine::Animation
{
    namespace
    {
        /// Every attached Animator, in the order in which they attached
        std::vector<Animator *> &Animators()
        {
            static std::vector<Animator *> animators;
            return animators;
        }
    }

    Animator::Animator(GameObject &gameObject) : SerializableComponent(gameObject)
    {
        RegisterAssetRefList(NAMEOF(_clips), _clips);
        RegisterMember(NAMEOF(_playOnStart), _playOnStart).Tooltip("Plays the first clip when the scene starts");
        RegisterMember(NAMEOF(_loop), _loop).Tooltip("A clip starts again at its end, unless it was played otherwise");
        RegisterMember(NAMEOF(_speed), _speed).Range(0.0, 100.0).Tooltip("How fast time passes for the clips; 0 holds them");
    }

    Animator::~Animator() { std::erase(Animators(), this); }

    std::string Animator::GetTypeName() const { return NAMEOF(Animator); }

    bool Animator::IsInBuild()
    {
#if N2ENGINE_ANIMATION_ENABLED
        return true;
#else
        return false;
#endif
    }

    void Animator::OnAttach()
    {
        if (!_listed)
        {
            _listed = true;
            Animators().push_back(this);
        }
        if (_playOnStart && !_clips.empty() && _clips.front() && _tracks.empty())
        {
            Play(_clips.front());
        }
    }

    void Animator::OnDestroy()
    {
        _listed = false;
        std::erase(Animators(), this);
    }

    void Animator::UpdateAll(const Scene &scene, const float deltaTime)
    {
        // Nothing here runs a script or another component, so the list stays as it is
        for (Animator *const animator : Animators())
        {
            if (!animator->_tracks.empty() && animator->GetGameObject().GetScene() == &scene && animator->IsActive())
            {
                animator->Step(deltaTime);
            }
        }
    }

    void Animator::SetSpeed(const float speed)
    {
        _speed = std::isfinite(speed) ? std::clamp(speed, 0.0f, 100.0f) : 1.0f;
    }

    bool Animator::Play(const std::string_view clipName, const PlayOptions &options)
    {
        const auto found = std::ranges::find_if(_clips, [&](const auto &clip) { return clip && clip->GetName() == clipName; });
        if (found == _clips.end())
        {
            Logger::Warn(std::format("Animator on '{}': it has no clip named '{}'", GetGameObject().GetName(), clipName));
            return false;
        }
        return Play(*found, options);
    }

    std::shared_ptr<AnimationClip> Animator::GetClip() const { return _tracks.empty() ? nullptr : _tracks.back().clip; }

    float Animator::GetTime() const { return _tracks.empty() ? 0.0f : _tracks.back().time; }

    bool Animator::IsPlaying() const
    {
        return !_tracks.empty() && (_tracks.back().loop || _tracks.back().time < _tracks.back().clip->GetDuration());
    }

    void Animator::SetTime(const float seconds)
    {
        if (!_tracks.empty() && std::isfinite(seconds))
        {
            MoveTo(_tracks.back(), seconds);
            _tracks.back().held = true;
        }
    }

    void Animator::MoveTo(Track &track, const float time)
    {
        const float duration = track.clip->GetDuration();
        if (!(duration > 0.0f))
        {
            track.time = 0.0f;
        }
        else if (track.loop)
        {
            track.time = std::fmod(time, duration);
            if (track.time < 0.0f)
            {
                track.time += duration;
            }
        }
        else
        {
            track.time = std::clamp(time, 0.0f, duration);
        }
    }

#if N2ENGINE_ANIMATION_ENABLED
    bool Animator::Play(std::shared_ptr<AnimationClip> clip, const PlayOptions &options)
    {
        if (!clip)
        {
            Logger::Warn(std::format("Animator on '{}': no clip to play", GetGameObject().GetName()));
            return false;
        }
        if (IsPlaying() && _tracks.back().clip == clip)
        {
            _tracks.back().loop = options.loop.value_or(_loop);
            return true;
        }
        Track track;
        track.loop = options.loop.value_or(_loop);
        track.fade = std::isfinite(options.fade) && !_tracks.empty() ? std::max(options.fade, 0.0f) : 0.0f;
        track.bones = Bind(*clip);
        track.keys.assign(track.bones.size(), 0);
        track.clip = std::move(clip);
        if (_tracks.size() == kMostFades)
        {
            _tracks.erase(_tracks.begin());
        }
        _tracks.push_back(std::move(track));
        return true;
    }

    void Animator::Stop()
    {
        _tracks.clear();
        for (const Bone &bone : _bones)
        {
            if (const std::shared_ptr<GameObject> object = bone.object.lock(); object && object->GetPositionable())
            {
                object->GetPositionable()->SetLocalPositionAndRotation(bone.rest.position, bone.rest.rotation);
                object->GetPositionable()->SetLocalScale(bone.rest.scale);
            }
        }
        _bones.clear();
        _boneOf.clear();
    }

    std::size_t Animator::BoneOf(GameObject &object)
    {
        const auto [entry, added] = _boneOf.try_emplace(&object, _bones.size());
        // An address whose object is gone may have a new one
        if (!added && _bones[entry->second].object.lock().get() == &object)
        {
            return entry->second;
        }
        const Positionable &place = *object.GetPositionable();
        entry->second = _bones.size();
        _bones.push_back({object.weak_from_this(), {place.GetLocalPosition(), place.GetLocalRotation(), place.GetLocalScale()}});
        return entry->second;
    }

    std::vector<std::size_t> Animator::Bind(const AnimationClip &clip)
    {
        const ClipNodes &tree = *clip.GetNodes();
        std::vector<GameObject *> objects(tree.nodes.size(), nullptr);
        // Down the tree and the objects together. Among siblings of one name the first node is the first object.
        std::vector<std::pair<const std::vector<std::size_t> *, GameObject *>> open = {{&tree.roots, &GetGameObject()}};
        while (!open.empty())
        {
            const auto [nodes, parent] = open.back();
            open.pop_back();
            std::unordered_map<std::string_view, std::vector<GameObject *>> named;
            const auto &children = parent->GetChildren();
            for (auto child = children.rbegin(); child != children.rend(); ++child)
            {
                named[(*child)->GetName()].push_back(child->get());
            }
            for (const std::size_t node : *nodes)
            {
                const auto found = named.find(tree.nodes[node].name);
                if (found == named.end() || found->second.empty())
                {
                    continue;
                }
                objects[node] = found->second.back();
                found->second.pop_back();
                open.emplace_back(&tree.nodes[node].children, objects[node]);
            }
        }
        std::vector<std::size_t> bones;
        bones.reserve(clip.GetChannels().size());
        for (const AnimationChannel &channel : clip.GetChannels())
        {
            GameObject *const object = objects[channel.node];
            bones.push_back(object && object->GetPositionable() ? BoneOf(*object) : kNoBone);
        }
        if (!bones.empty() && std::ranges::all_of(bones, [](const std::size_t bone) { return bone == kNoBone; }))
        {
            Logger::Warn(std::format("Animator on '{}': no object under it has the name and place of one that the clip '{}' moves",
                                     GetGameObject().GetName(), clip.GetName()));
        }
        return bones;
    }

    void Animator::Step(const float deltaTime)
    {
        if (_tracks.empty())
        {
            return;
        }
        const float passed = std::isfinite(deltaTime) ? std::max(deltaTime, 0.0f) : 0.0f;
        std::size_t covered = 0; // the tracks before it do not show any more
        for (std::size_t i = 0; i < _tracks.size(); ++i)
        {
            Track &track = _tracks[i];
            if (!track.isNew)
            {
                if (!track.held)
                {
                    MoveTo(track, track.time + passed * _speed);
                }
                track.faded += passed;
            }
            track.isNew = track.held = false;
            if (track.faded >= track.fade)
            {
                covered = i;
            }
        }
        _tracks.erase(_tracks.begin(), _tracks.begin() + static_cast<std::ptrdiff_t>(covered));

        // What a clip does not move is where it was before the first one
        for (std::size_t i = 0; i < _tracks.size(); ++i)
        {
            Track &track = _tracks[i];
            std::vector<Pose> &pose = i == 0 ? _pose : _trackPose;
            pose.resize(_bones.size());
            std::ranges::transform(_bones, pose.begin(), &Bone::rest);
            const std::vector<AnimationChannel> &channels = track.clip->GetChannels();
            for (std::size_t c = 0; c < channels.size(); ++c)
            {
                if (track.bones[c] == kNoBone)
                {
                    continue;
                }
                const std::array<float, 4> value = SampleChannel(channels[c], track.time, track.keys[c]);
                Pose &bone = pose[track.bones[c]];
                switch (channels[c].path)
                {
                case ChannelPath::Translation: bone.position = Math::Vector3(value[0], value[1], value[2]); break;
                case ChannelPath::Rotation: bone.rotation = Math::Quaternion(value[3], value[0], value[1], value[2]); break;
                case ChannelPath::Scale: bone.scale = Math::Vector3(value[0], value[1], value[2]); break;
                }
            }
            if (i == 0)
            {
                continue;
            }
            const float weight = track.faded / track.fade; // below 1, or it would cover the others
            for (std::size_t b = 0; b < _bones.size(); ++b)
            {
                _pose[b].position = _pose[b].position + (pose[b].position - _pose[b].position) * weight;
                _pose[b].rotation = Math::Quaternion::Slerp(_pose[b].rotation, pose[b].rotation, weight);
                _pose[b].scale = _pose[b].scale + (pose[b].scale - _pose[b].scale) * weight;
            }
        }

        for (std::size_t b = 0; b < _bones.size(); ++b)
        {
            const std::shared_ptr<GameObject> object = _bones[b].object.lock();
            Positionable *const place = object ? object->GetPositionable() : nullptr;
            if (place)
            {
                place->SetLocalPositionAndRotation(_pose[b].position, _pose[b].rotation);
                place->SetLocalScale(_pose[b].scale);
            }
        }
    }
#else
    bool Animator::Play(std::shared_ptr<AnimationClip>, const PlayOptions &)
    {
        static bool warned = false;
        if (!std::exchange(warned, true))
        {
            Logger::Warn("Animator: this build has no animation module (N2ENGINE_USE_ANIMATION, build.modules)");
        }
        return false;
    }

    void Animator::Stop() {}

    void Animator::Step(float) {}
#endif
}
