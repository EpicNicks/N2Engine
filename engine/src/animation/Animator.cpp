#include "engine/animation/Animator.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <format>
#include <utility>

#include "engine/GameObjectScene.hpp"
#include "engine/Logger.hpp"
#include "engine/Positionable.hpp"
#include "engine/animation/Sampling.hpp"
#include "engine/common/ScriptUtils.hpp"
#include "engine/network/NetworkObject.hpp"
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

        /// From JSON that may be anything: a wrong entry is left out
        std::vector<Animator::Event> ReadEvents(const nlohmann::json &json)
        {
            std::vector<Animator::Event> events;
            if (!json.is_array())
            {
                return events;
            }
            for (const nlohmann::json &entry : json)
            {
                if (!entry.is_object() || events.size() == Animator::kMostEvents)
                {
                    continue;
                }
                const auto clip = entry.find("clip");
                const auto time = entry.find("time");
                const auto name = entry.find("name");
                if (clip == entry.end() || !clip->is_string() || time == entry.end() || !time->is_number() || name == entry.end() ||
                    !name->is_string())
                {
                    continue;
                }
                const float seconds = time->get<float>();
                if (std::isfinite(seconds) && seconds >= 0.0f)
                {
                    events.push_back({clip->get<std::string>(), seconds, name->get<std::string>()});
                }
            }
            return events;
        }

        /// Sends an event to each of the object's components that is still there; stops when the object is gone or off
        void Send(GameObject &object, const std::string &event)
        {
            std::vector<std::pair<Component *, std::weak_ptr<const bool>>> components;
            for (const auto &component : object.GetAllComponents())
            {
                components.emplace_back(component.get(), component->GetLifetimeToken());
            }
            for (const auto &[component, lifetime] : components)
            {
                if (object.IsDestroyed() || !object.IsActiveInHierarchy())
                {
                    return;
                }
                if (!lifetime.expired() && !component->IsDestroyed() && component->IsActive())
                {
                    component->OnAnimationEvent(event);
                }
            }
        }
    }

    Animator::Animator(GameObject &gameObject) : SerializableComponent(gameObject)
    {
        RegisterAssetRefList(NAMEOF(_clips), _clips);
        RegisterMember(NAMEOF(_playOnStart), _playOnStart).Tooltip("Plays the first clip when the scene starts");
        RegisterMember(NAMEOF(_loop), _loop).Tooltip("A clip starts again at its end, unless it was played otherwise");
        RegisterMember(NAMEOF(_speed), _speed).Range(0.0, 100.0).Tooltip("How fast time passes for the clips; 0 holds them");
        RegisterMember(NAMEOF(_simulated), _simulated)
            .Tooltip("Plays in the fixed step and is part of rollback, for a game that decides by the pose");
        RegisterOptionalState(
            "_events",
            [this]
            {
                nlohmann::json json;
                for (const Event &event : _events)
                {
                    json.push_back({{"clip", event.clip}, {"time", event.time}, {"name", event.name}});
                }
                return json;
            },
            [this](const nlohmann::json &json) { _events = ReadEvents(json); });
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
        if (_simulated)
        {
            Capture();
        }
        if (_playOnStart && !_clips.empty() && _clips.front() && !HasTracks())
        {
            Play(_clips.front());
        }
        if (HasSimulationState() && _attached.empty())
        {
            SaveSimulationState(_attached);
        }
    }

    void Animator::SetClips(std::vector<std::shared_ptr<AnimationClip>> clips)
    {
        const bool others = clips != _clips;
        if (_simulated && others)
        {
            Stop();
        }
        _clips = std::move(clips);
        _captured = false;
        if (others && !_attached.empty())
        {
            _attached.clear();
            SaveSimulationState(_attached);
        }
    }

    void Animator::SetSimulated(const bool simulated)
    {
        if (simulated != _simulated)
        {
            Stop();
            _simulated = simulated;
            _captured = false;
            _bones.clear();
            _boneOf.clear();
        }
    }

    bool Animator::AnySimulationState()
    {
        return std::ranges::any_of(Animators(), &Animator::HasSimulationState);
    }

    void Animator::OnDestroy()
    {
        _listed = false;
        std::erase(Animators(), this);
    }

    void Animator::UpdateAll(const Scene &scene, const float deltaTime, const bool simulated)
    {
        // No script or other component runs while the objects are moved, so the list stays as it is. The events, which may do
        // anything, come after it.
        std::vector<std::pair<std::weak_ptr<GameObject>, std::string>> sent;
        for (Animator *const animator : Animators())
        {
            if (animator->_simulated != simulated || !animator->HasTracks() || animator->GetGameObject().GetScene() != &scene || !animator->IsActive())
            {
                continue;
            }
            for (std::string &event : animator->Step(deltaTime))
            {
                sent.emplace_back(animator->GetGameObject().weak_from_this(), std::move(event));
            }
        }
        if (simulated && sent.size() > 1)
        {
            // Peers may have attached their objects in another order, so the net ids say who comes first
            std::ranges::stable_sort(sent, {}, [](const auto &one)
            {
                const std::shared_ptr<GameObject> object = one.first.lock();
                const auto *const net = object ? object->GetComponent<Network::NetworkObject>() : nullptr;
                return net ? net->GetNetworkId().value : 0;
            });
        }
        for (const auto &[object, event] : sent)
        {
            if (const std::shared_ptr<GameObject> receiver = object.lock(); receiver && receiver->GetScene() == &scene)
            {
                Send(*receiver, event);
            }
        }
    }

    float Animator::Speed() const { return std::isfinite(_speed) ? std::clamp(_speed, 0.0f, 100.0f) : 1.0f; }

    void Animator::SetSpeed(const float speed)
    {
        _speed = speed;
        _speed = Speed();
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

    const Animator::Track *Animator::Top(const int layer) const
    {
        if (layer < 0 || layer >= kLayers)
        {
            return nullptr;
        }
        const std::vector<Track> &tracks = _layers[static_cast<std::size_t>(layer)].tracks;
        return tracks.empty() || tracks.back().parts.empty() ? nullptr : &tracks.back();
    }

    bool Animator::HasTracks() const
    {
        return std::ranges::any_of(_layers, [](const Layer &layer) { return !layer.tracks.empty(); });
    }

    std::shared_ptr<AnimationClip> Animator::GetClip(const int layer) const
    {
        const Track *const track = Top(layer);
        if (!track)
        {
            return nullptr;
        }
        const Mix mix = MixOf(*track);
        return track->parts[mix.weight < 0.5f ? mix.first : mix.second].clip;
    }

    float Animator::GetDuration(const int layer) const
    {
        const Track *const track = Top(layer);
        return track ? track->length : 0.0f;
    }

    float Animator::GetTime(const int layer) const
    {
        const Track *const track = Top(layer);
        return track ? track->time : 0.0f;
    }

    bool Animator::IsPlaying(const int layer) const
    {
        const Track *const track = Top(layer);
        return track && (track->loop || track->time < track->length);
    }

    void Animator::SetTime(const float seconds, const int layer)
    {
        if (Track *const track = Top(layer); track && std::isfinite(seconds))
        {
            MoveTo(*track, seconds);
            track->held = true;
        }
    }

    float Animator::GetBlend(const int layer) const
    {
        const Track *const track = Top(layer);
        return track ? track->blend : 0.0f;
    }

    void Animator::SetBlend(const float value, const int layer)
    {
        if (Track *const track = Top(layer); track && std::isfinite(value))
        {
            track->blend = value;
            Measure(*track);
        }
    }

    void Animator::SetLayerMask(const int layer, std::vector<std::string> names)
    {
        if (layer >= 0 && layer < kLayers)
        {
            Layer &changed = _layers[static_cast<std::size_t>(layer)];
            changed.mask = std::move(names);
            changed.masked.clear();
        }
    }

    void Animator::SetLayerWeight(const int layer, const float weight)
    {
        if (layer >= 0 && layer < kLayers && std::isfinite(weight))
        {
            _layers[static_cast<std::size_t>(layer)].weight = std::clamp(weight, 0.0f, 1.0f);
        }
    }

    float Animator::GetLayerWeight(const int layer) const
    {
        return layer >= 0 && layer < kLayers ? _layers[static_cast<std::size_t>(layer)].weight : 0.0f;
    }

    bool Animator::AddEvent(std::string clipName, const float seconds, std::string name)
    {
        if (!(seconds >= 0.0f) || !std::isfinite(seconds) || _events.size() >= kMostEvents)
        {
            return false;
        }
        _events.push_back({std::move(clipName), seconds, std::move(name)});
        return true;
    }

    Animator::Mix Animator::MixOf(const Track &track)
    {
        const std::vector<Part> &parts = track.parts;
        const auto above = static_cast<std::size_t>(
            std::ranges::find_if(parts, [&](const Part &part) { return part.at > track.blend; }) - parts.begin());
        if (above == 0 || above == parts.size())
        {
            const std::size_t end = above == 0 ? 0 : above - 1;
            return {end, end, 0.0f};
        }
        const float from = parts[above - 1].at;
        return {above - 1, above, (track.blend - from) / (parts[above].at - from)};
    }

    void Animator::Measure(Track &track)
    {
        const Mix mix = MixOf(track);
        const float first = track.parts[mix.first].clip->GetDuration();
        const float length = first + (track.parts[mix.second].clip->GetDuration() - first) * mix.weight;
        track.time = track.length > 0.0f ? track.time * (length / track.length) : 0.0f;
        track.length = length;
    }

    void Animator::MoveTo(Track &track, const float time)
    {
        const float duration = track.length;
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
    namespace
    {
        /// Two weights that should add up to 1 may miss it by a rounding
        constexpr float kWhole = 1.0f - 1.0e-6f;

        std::optional<float> FadeOutOf(const PlayOptions &options)
        {
            return options.fadeOut && std::isfinite(*options.fadeOut) ? std::optional(std::max(*options.fadeOut, 0.0f)) : std::nullopt;
        }

        template <typename Pose>
        void MoveTowards(Pose &pose, const Pose &to, const float weight)
        {
            if (weight >= kWhole)
            {
                pose = to;
                return;
            }
            pose.position = pose.position + (to.position - pose.position) * weight;
            pose.rotation = Math::Quaternion::Slerp(pose.rotation, to.rotation, weight);
            pose.scale = pose.scale + (to.scale - pose.scale) * weight;
        }

        /// Puts `over` on `shape` by `weight`: an object that only one of them moves is moved by that one, but by less
        template <typename Shape>
        void Cover(Shape &shape, const Shape &over, const float weight)
        {
            for (std::size_t b = 0; b < shape.poses.size(); ++b)
            {
                const float added = over.cover[b] * weight;
                const float kept = shape.cover[b] * (1.0f - weight);
                if (added > 0.0f)
                {
                    MoveTowards(shape.poses[b], over.poses[b], kept > 0.0f ? added / (added + kept) : 1.0f);
                }
                shape.cover[b] = added + kept;
            }
        }

        template <typename Shape>
        void Empty(Shape &shape, const std::size_t bones)
        {
            shape.poses.resize(bones);
            shape.cover.assign(bones, 0.0f);
        }
    }

    Animator::Part Animator::MakePart(std::shared_ptr<AnimationClip> clip, const float at)
    {
        Part part;
        part.bones = Bind(*clip);
        part.keys.assign(part.bones.size(), 0);
        part.clip = std::move(clip);
        part.at = at;
        return part;
    }

    bool Animator::Begin(Track track, const PlayOptions &options)
    {
        track.loop = options.loop.value_or(_loop);
        track.fade = std::isfinite(options.fade) ? std::max(options.fade, 0.0f) : 0.0f;
        track.fadeOut = FadeOutOf(options);
        Measure(track);
        std::vector<Track> &tracks = _layers[static_cast<std::size_t>(options.layer)].tracks;
        if (tracks.size() == kMostFades)
        {
            tracks.erase(tracks.begin());
        }
        tracks.push_back(std::move(track));
        return true;
    }

    bool Animator::Play(std::shared_ptr<AnimationClip> clip, const PlayOptions &options)
    {
        if (!clip || options.layer < 0 || options.layer >= kLayers)
        {
            Logger::Warn(std::format("Animator on '{}': no clip to play, or no layer {}", GetGameObject().GetName(), options.layer));
            return false;
        }
        if (_simulated && std::ranges::find(_clips, clip) == _clips.end())
        {
            Logger::Warn(std::format("Animator on '{}': it is simulated, so it plays only clips of its own, not '{}'",
                                     GetGameObject().GetName(), clip->GetName()));
            return false;
        }
        Capture();
        if (Track *const top = Top(options.layer);
            top && IsPlaying(options.layer) && top->parts.size() == 1 && top->parts.front().clip == clip)
        {
            top->loop = options.loop.value_or(_loop);
            top->fadeOut = FadeOutOf(options);
            return true;
        }
        Track track;
        track.parts.push_back(MakePart(std::move(clip), 0.0f));
        return Begin(std::move(track), options);
    }

    bool Animator::PlayBlend(const std::vector<std::string> &clipNames, const std::vector<float> &at, const PlayOptions &options)
    {
        const std::string &object = GetGameObject().GetName();
        bool rises = !at.empty() && at.size() == clipNames.size() && options.layer >= 0 && options.layer < kLayers;
        for (std::size_t i = 0; rises && i < at.size(); ++i)
        {
            rises = std::isfinite(at[i]) && (i == 0 || at[i] > at[i - 1]);
        }
        if (!rises)
        {
            Logger::Warn(std::format("Animator on '{}': a blend needs a layer from 0 to {}, and a number for each clip, in rising order",
                                     object, kLayers - 1));
            return false;
        }
        std::vector<std::shared_ptr<AnimationClip>> clips;
        for (const std::string &name : clipNames)
        {
            const auto found = std::ranges::find_if(_clips, [&](const auto &clip) { return clip && clip->GetName() == name; });
            if (found == _clips.end())
            {
                Logger::Warn(std::format("Animator on '{}': it has no clip named '{}'", object, name));
                return false;
            }
            clips.push_back(*found);
        }
        Track *const top = Top(options.layer);
        if (top && IsPlaying(options.layer) && top->parts.size() == clips.size())
        {
            bool same = true;
            for (std::size_t i = 0; i < clips.size(); ++i)
            {
                same = same && top->parts[i].clip == clips[i] && top->parts[i].at == at[i];
            }
            if (same)
            {
                top->loop = options.loop.value_or(_loop);
                top->fadeOut = FadeOutOf(options);
                return true;
            }
        }
        Capture();
        Track track;
        for (std::size_t i = 0; i < clips.size(); ++i)
        {
            track.parts.push_back(MakePart(std::move(clips[i]), at[i]));
        }
        return Begin(std::move(track), options);
    }

    void Animator::Stop()
    {
        for (Layer &layer : _layers)
        {
            layer.tracks.clear();
        }
        PutBack();
    }

    void Animator::StopLayer(const int layer, const float fade)
    {
        if (layer < 0 || layer >= kLayers)
        {
            return;
        }
        std::vector<Track> &tracks = _layers[static_cast<std::size_t>(layer)].tracks;
        if (tracks.empty())
        {
            return;
        }
        if (!(fade > 0.0f) || !std::isfinite(fade))
        {
            tracks.clear();
            if (!HasTracks())
            {
                PutBack();
            }
            return;
        }
        if (tracks.back().parts.empty())
        {
            return; // it stops already
        }
        if (tracks.size() == kMostFades)
        {
            tracks.erase(tracks.begin());
        }
        Track nothing;
        nothing.fade = fade;
        tracks.push_back(std::move(nothing));
    }

    void Animator::PutBack()
    {
        for (const Bone &bone : _bones)
        {
            Place(bone, bone.rest);
        }
        _shown.clear();
        if (_simulated)
        {
            return; // it goes back to the same place each time
        }
        _bones.clear();
        _boneOf.clear();
        for (Layer &layer : _layers)
        {
            layer.masked.clear();
        }
    }

    void Animator::Place(const Bone &bone, const Pose &pose) const
    {
        const std::shared_ptr<GameObject> object = bone.object.lock();
        Positionable *const place = object ? object->GetPositionable() : nullptr;
        if (place && _simulated)
        {
            place->SetLocalExactly(pose.position, pose.rotation, pose.scale);
        }
        else if (place)
        {
            place->SetLocalPositionAndRotation(pose.position, pose.rotation);
            place->SetLocalScale(pose.scale);
        }
    }

    void Animator::Capture()
    {
        if (!_simulated || std::exchange(_captured, true))
        {
            return;
        }
        for (const std::shared_ptr<AnimationClip> &clip : _clips)
        {
            if (clip)
            {
                (void)Bind(*clip);
            }
        }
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
        const std::vector<GameObject *> objects = FindObjects(*clip.GetNodes(), GetGameObject());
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

    void Animator::Collect(const Track &track, const float passed, std::vector<std::string> &events) const
    {
        const float next = track.time + passed;
        if (!track.isNew && !track.loop && track.time >= track.length)
        {
            return; // it stands at its end
        }
        const Mix mix = MixOf(track);
        const AnimationClip &clip = *track.parts[mix.weight < 0.5f ? mix.first : mix.second].clip;
        // Times of the clip, which in a blend goes faster or slower than itself
        const float scale = track.length > 0.0f ? clip.GetDuration() / track.length : 0.0f;
        const float begin = track.time * scale;
        const bool over = !track.isNew && next >= track.length; // past the clip's end, or at it
        const bool wraps = over && track.loop && track.length > 0.0f;
        const bool wholeRound = wraps && passed >= track.length;
        // Worked out as the next step works out its beginning, so that an event is in one of the two, whatever is rounded
        const float end = (wraps ? std::fmod(next, track.length) : next) * scale;
        std::vector<std::pair<float, const std::string *>> found;
        for (const Event &event : _events)
        {
            if (event.clip != clip.GetName() || event.time > clip.GetDuration())
            {
                continue;
            }
            // Once in a step at most, however long that was
            const float at = event.time;
            if (track.isNew ? at == begin : at > begin && (over || at <= end)) // the first step is the beginning alone
            {
                found.emplace_back(at, &event.name);
            }
            else if (wraps && (at <= end || wholeRound))
            {
                found.emplace_back(at + clip.GetDuration(), &event.name);
            }
        }
        std::ranges::stable_sort(found, {}, &std::pair<float, const std::string *>::first);
        for (const auto &[at, name] : found)
        {
            events.push_back(*name);
        }
    }

    void Animator::Advance(Layer &layer, const float passed, std::vector<std::string> &events)
    {
        std::vector<Track> &tracks = layer.tracks;
        std::size_t covered = 0; // the tracks before it do not show any more
        std::optional<float> leaves;
        for (std::size_t i = 0; i < tracks.size(); ++i)
        {
            Track &track = tracks[i];
            const bool last = i + 1 == tracks.size();
            if (!track.parts.empty() && !track.held)
            {
                const float moved = track.isNew ? 0.0f : passed * Speed();
                if (last && !_events.empty())
                {
                    Collect(track, moved, events);
                }
                MoveTo(track, track.time + moved);
            }
            if (last && track.fadeOut && !track.loop && track.length - track.time <= *track.fadeOut * Speed())
            {
                leaves = track.fadeOut;
            }
            if (!track.isNew)
            {
                track.faded += passed;
            }
            track.isNew = track.held = false;
            if (track.faded >= track.fade)
            {
                covered = i;
            }
        }
        tracks.erase(tracks.begin(), tracks.begin() + static_cast<std::ptrdiff_t>(covered));
        if (tracks.size() == 1 && tracks.front().parts.empty())
        {
            tracks.clear(); // it has stopped
        }
        if (leaves)
        {
            if (tracks.size() == kMostFades)
            {
                tracks.erase(tracks.begin());
            }
            Track nothing;
            nothing.fade = std::max(*leaves, 0.0f);
            tracks.push_back(std::move(nothing));
        }
    }

    void Animator::Sample(Track &track)
    {
        const Mix mix = MixOf(track);
        const auto sample = [&](Part &part, Shape &shape)
        {
            Empty(shape, _bones.size());
            const std::vector<AnimationChannel> &channels = part.clip->GetChannels();
            const float time = track.length > 0.0f ? track.time * (part.clip->GetDuration() / track.length) : 0.0f;
            for (std::size_t c = 0; c < channels.size(); ++c)
            {
                const std::size_t index = part.bones[c];
                if (index == kNoBone)
                {
                    continue;
                }
                Pose &bone = shape.poses[index];
                if (shape.cover[index] == 0.0f)
                {
                    bone = _bones[index].rest; // for what the clip leaves out, such as the scale
                    shape.cover[index] = 1.0f;
                }
                const std::array<float, 4> value = SampleChannel(channels[c], time, part.keys[c]);
                switch (channels[c].path)
                {
                case ChannelPath::Translation: bone.position = Math::Vector3(value[0], value[1], value[2]); break;
                case ChannelPath::Rotation: bone.rotation = Math::Quaternion(value[3], value[0], value[1], value[2]); break;
                case ChannelPath::Scale: bone.scale = Math::Vector3(value[0], value[1], value[2]); break;
                }
            }
        };
        sample(track.parts[mix.first], _trackShape);
        if (mix.weight > 0.0f)
        {
            sample(track.parts[mix.second], _partShape);
            Cover(_trackShape, _partShape, mix.weight);
        }
    }

    void Animator::Mask(Layer &layer) const
    {
        layer.masked.assign(_bones.size(), layer.mask.empty());
        if (layer.mask.empty())
        {
            return;
        }
        for (std::size_t b = 0; b < _bones.size(); ++b)
        {
            for (std::shared_ptr<GameObject> object = _bones[b].object.lock(); object && object.get() != &GetGameObject();
                 object = object->GetParent())
            {
                if (std::ranges::find(layer.mask, object->GetName()) != layer.mask.end())
                {
                    layer.masked[b] = true;
                    break;
                }
            }
        }
    }

    std::vector<std::string> Animator::Step(const float deltaTime)
    {
        std::vector<std::string> events;
        if (!HasTracks())
        {
            return events;
        }
        const float passed = std::isfinite(deltaTime) ? std::max(deltaTime, 0.0f) : 0.0f;
        for (Layer &layer : _layers)
        {
            if (!layer.tracks.empty())
            {
                Advance(layer, passed, events);
            }
        }
        if (HasTracks())
        {
            MoveObjects();
            if (_simulated)
            {
                _shown.clear();
                SaveLayers(_shown);
            }
        }
        else
        {
            PutBack();
        }
        return events;
    }

    void Animator::MoveObjects()
    {
        // What no clip moves is where it was before the first one
        _pose.resize(_bones.size());
        std::ranges::transform(_bones, _pose.begin(), &Bone::rest);
        for (Layer &layer : _layers)
        {
            if (layer.tracks.empty())
            {
                continue;
            }
            if (layer.masked.size() != _bones.size())
            {
                Mask(layer);
            }
            Empty(_layerShape, _bones.size());
            for (Track &track : layer.tracks)
            {
                if (track.parts.empty())
                {
                    Empty(_trackShape, _bones.size());
                }
                else
                {
                    Sample(track);
                }
                Cover(_layerShape, _trackShape, track.faded < track.fade ? track.faded / track.fade : 1.0f);
            }
            for (std::size_t b = 0; b < _bones.size(); ++b)
            {
                const float weight = layer.masked[b] ? _layerShape.cover[b] * layer.weight : 0.0f;
                if (weight > 0.0f)
                {
                    MoveTowards(_pose[b], _layerShape.poses[b], weight);
                }
            }
        }
        for (std::size_t b = 0; b < _bones.size(); ++b)
        {
            Place(_bones[b], _pose[b]);
        }
    }

    namespace
    {
        // The bytes are little-endian and don't depend on the build: they are hashed and sent to a peer that joins
        void PutU32(std::vector<std::byte> &out, const std::uint32_t value)
        {
            for (int i = 0; i < 4; ++i)
            {
                out.push_back(static_cast<std::byte>((value >> (8 * i)) & 0xFFu));
            }
        }
        void PutF32(std::vector<std::byte> &out, const float value) { PutU32(out, std::bit_cast<std::uint32_t>(value)); }

        class StateReader
        {
        public:
            explicit StateReader(const std::span<const std::byte> bytes) : _bytes(bytes) {}
            [[nodiscard]] bool Ok() const { return _ok; }
            [[nodiscard]] std::size_t Left() const { return _bytes.size() - _at; }
            std::uint32_t U32()
            {
                if (!_ok || Left() < 4)
                {
                    _ok = false;
                    return 0;
                }
                std::uint32_t value = 0;
                for (int i = 0; i < 4; ++i)
                {
                    value |= std::to_integer<std::uint32_t>(_bytes[_at++]) << (8 * i);
                }
                return value;
            }
            /// A finite number of 0 or more, or any finite one
            float F32(const bool anySign = false)
            {
                const float value = std::bit_cast<float>(U32());
                _ok = _ok && std::isfinite(value) && (anySign || value >= 0.0f);
                return _ok ? value : 0.0f;
            }
            /// How many things of at least `size` bytes follow
            std::size_t Count(const std::size_t size)
            {
                const std::size_t count = U32();
                _ok = _ok && count <= Left() / size;
                return _ok ? count : 0;
            }
            std::string Text()
            {
                const std::size_t size = Count(1);
                std::string text(reinterpret_cast<const char *>(_bytes.data() + _at), size);
                _at += size;
                return text;
            }

        private:
            std::span<const std::byte> _bytes;
            std::size_t _at = 0;
            bool _ok = true;
        };

        constexpr std::uint32_t kStateLoop = 1;
        constexpr std::uint32_t kStateNew = 2;
        constexpr std::uint32_t kStateHeld = 4;
        constexpr std::uint32_t kStateFadeOut = 8;

        // What the objects show: what the layers say, the layers that follow, or nothing yet
        constexpr std::uint32_t kShowsLayers = 0;
        constexpr std::uint32_t kShowsOthers = 1;
        constexpr std::uint32_t kShowsRest = 2;
    }

    void Animator::SaveSimulationState(std::vector<std::byte> &out) const
    {
        PutF32(out, Speed());
        PutU32(out, _loop ? 1 : 0);
        const std::size_t layers = out.size();
        SaveLayers(out);
        const std::span<const std::byte> now = std::span(out).subspan(layers);
        if (_shown.empty())
        {
            PutU32(out, HasTracks() ? kShowsRest : kShowsLayers);
        }
        else if (std::ranges::equal(now, _shown))
        {
            PutU32(out, kShowsLayers);
        }
        else
        {
            PutU32(out, kShowsOthers);
            out.insert(out.end(), _shown.begin(), _shown.end());
        }
    }

    void Animator::SaveLayers(std::vector<std::byte> &out) const
    {
        for (const Layer &layer : _layers)
        {
            PutF32(out, layer.weight);
            PutU32(out, static_cast<std::uint32_t>(layer.mask.size()));
            for (const std::string &name : layer.mask)
            {
                PutU32(out, static_cast<std::uint32_t>(name.size()));
                const auto bytes = std::as_bytes(std::span(name));
                out.insert(out.end(), bytes.begin(), bytes.end());
            }
            PutU32(out, static_cast<std::uint32_t>(layer.tracks.size()));
            for (const Track &track : layer.tracks)
            {
                PutU32(out, (track.loop ? kStateLoop : 0) | (track.isNew ? kStateNew : 0) | (track.held ? kStateHeld : 0) |
                                (track.fadeOut ? kStateFadeOut : 0));
                for (const float value : {track.blend, track.length, track.time, track.fade, track.faded, track.fadeOut.value_or(0.0f)})
                {
                    PutF32(out, value);
                }
                PutU32(out, static_cast<std::uint32_t>(track.parts.size()));
                for (const Part &part : track.parts)
                {
                    // Play let only these in. One that SetClips took out since is not found on a load.
                    PutU32(out, static_cast<std::uint32_t>(std::ranges::find(_clips, part.clip) - _clips.begin()));
                    PutF32(out, part.at);
                }
            }
        }
    }

    std::expected<void, std::string> Animator::LoadSimulationState(const std::span<const std::byte> bytes)
    {
        Capture();
        const auto wrong = [this]
        {
            return std::unexpected(std::format("Animator on '{}': the saved state does not fit its clips", GetGameObject().GetName()));
        };
        StateReader reader(bytes);
        const float speed = reader.F32();
        const bool loop = reader.U32() != 0;
        const auto readLayers = [&](std::array<Layer, kLayers> &layers)
        {
            for (Layer &layer : layers)
            {
                layer.weight = reader.F32();
                const std::size_t names = reader.Count(4);
                for (std::size_t i = 0; i < names; ++i)
                {
                    layer.mask.push_back(reader.Text());
                }
                const std::size_t tracks = reader.Count(32);
                if (!reader.Ok() || tracks > kMostFades || layer.weight > 1.0f)
                {
                    return false;
                }
                for (std::size_t i = 0; i < tracks; ++i)
                {
                    Track track;
                    const std::uint32_t flags = reader.U32();
                    track.loop = (flags & kStateLoop) != 0;
                    track.isNew = (flags & kStateNew) != 0;
                    track.held = (flags & kStateHeld) != 0;
                    track.blend = reader.F32(true);
                    track.length = reader.F32();
                    track.time = reader.F32();
                    track.fade = reader.F32();
                    track.faded = reader.F32();
                    const float fadeOut = reader.F32(true);
                    if ((flags & kStateFadeOut) != 0)
                    {
                        track.fadeOut = fadeOut;
                    }
                    const std::size_t parts = reader.Count(8);
                    for (std::size_t p = 0; p < parts; ++p)
                    {
                        const std::size_t clip = reader.U32();
                        const float at = reader.F32(true);
                        if (!reader.Ok() || clip >= _clips.size() || !_clips[clip] || (p > 0 && !(at > track.parts.back().at)))
                        {
                            return false;
                        }
                        track.parts.push_back(MakePart(_clips[clip], at));
                    }
                    layer.tracks.push_back(std::move(track));
                }
            }
            return reader.Ok();
        };
        std::array<Layer, kLayers> layers;
        std::array<Layer, kLayers> shown;
        const bool read = readLayers(layers);
        const std::uint32_t shows = reader.U32();
        if (!read || shows > kShowsRest || (shows == kShowsOthers && !readLayers(shown)))
        {
            return wrong();
        }
        if (!reader.Ok() || reader.Left() != 0)
        {
            return wrong();
        }
        _speed = speed;
        _loop = loop;
        // The objects first: they may show the layers of the last step, before a Play that came after it
        _layers = shows == kShowsOthers ? std::move(shown) : std::move(layers);
        if (shows != kShowsRest && HasTracks())
        {
            MoveObjects();
            _shown.clear();
            SaveLayers(_shown);
        }
        else
        {
            PutBack();
        }
        if (shows == kShowsOthers)
        {
            _layers = std::move(layers);
        }
        return {};
    }

    std::expected<void, std::string> Animator::ResetSimulationState() { return LoadSimulationState(_attached); }
#else
    namespace
    {
        bool NotInBuild()
        {
            static bool warned = false;
            if (!std::exchange(warned, true))
            {
                Logger::Warn("Animator: this build has no animation module (N2ENGINE_USE_ANIMATION, build.modules)");
            }
            return false;
        }
    }

    bool Animator::Play(std::shared_ptr<AnimationClip>, const PlayOptions &) { return NotInBuild(); }

    bool Animator::PlayBlend(const std::vector<std::string> &, const std::vector<float> &, const PlayOptions &) { return NotInBuild(); }

    void Animator::Stop() {}

    void Animator::StopLayer(int, float) {}

    std::vector<std::string> Animator::Step(float) { return {}; }

    void Animator::Capture() {}

    void Animator::SaveLayers(std::vector<std::byte> &) const {}

    void Animator::SaveSimulationState(std::vector<std::byte> &) const {}

    std::expected<void, std::string> Animator::LoadSimulationState(std::span<const std::byte>) { return {}; }

    std::expected<void, std::string> Animator::ResetSimulationState() { return {}; }
#endif
}
