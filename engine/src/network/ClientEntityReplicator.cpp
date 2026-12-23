#include "engine/network/EntityReplication.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <format>
#include <unordered_map>
#include <utility>

#include "EntityWire.hpp"
#include "engine/Logger.hpp"
#include "engine/ecs/BuiltIn.hpp"
#include "engine/ecs/Entities.hpp"
#include "engine/network/ReplicationCodec.hpp"

namespace N2Engine::Network
{
    using namespace EntityWire;
    using ECS::Entity;

    namespace
    {
        std::int32_t Since(const std::uint32_t then, const std::uint32_t now) { return static_cast<std::int32_t>(now - then); }

        /// Where an entity is: in the world, or relative to its Parent
        struct Place
        {
            ECS::Position position{};
            ECS::Rotation rotation{};
            ECS::Scale scale{};
        };

        struct Sample
        {
            std::uint32_t tick = 0;
            bool jump = false; ///< it did not come here from the one before
            Place place{};
        };

        float Between(const float a, const float b, const float t) { return a + (b - a) * t; }

        Place Between(const Place &a, const Place &b, const float t)
        {
            Place place;
            place.position = {Between(a.position.x, b.position.x, t), Between(a.position.y, b.position.y, t),
                              Between(a.position.z, b.position.z, t)};
            place.scale = {Between(a.scale.x, b.scale.x, t), Between(a.scale.y, b.scale.y, t), Between(a.scale.z, b.scale.z, t)};
            // The shorter way round. A straight line between turns, made as long as a turn again: they are a few degrees apart
            const ECS::Rotation &p = a.rotation;
            ECS::Rotation q = b.rotation;
            if (p.x * q.x + p.y * q.y + p.z * q.z + p.w * q.w < 0.0f)
            {
                q = {-q.x, -q.y, -q.z, -q.w};
            }
            const ECS::Rotation turn{Between(p.x, q.x, t), Between(p.y, q.y, t), Between(p.z, q.z, t), Between(p.w, q.w, t)};
            const float length = std::sqrt(turn.x * turn.x + turn.y * turn.y + turn.z * turn.z + turn.w * turn.w);
            place.rotation = length > 1e-6f ? ECS::Rotation{turn.x / length, turn.y / length, turn.z / length, turn.w / length}
                                            : b.rotation;
            return place;
        }

        /// One the server sent
        struct Shown
        {
            Entity entity{};
            std::uint32_t mask = 0;
            std::int32_t jump = 0;
            bool attached = false; ///< it has a Parent, and `samples` are relative to that
            bool moving = false;   ///< it is in Impl::moving
            std::vector<Sample> samples{}; // by tick, the last one the newest
            std::vector<std::pair<std::uint32_t, std::uint8_t>> links{}; // whom its Entity fields mean, and in which type
        };

        /// An Entity field of `owner` that means the entity with a number
        struct LinkFrom
        {
            std::uint32_t owner = 0;
            std::uint8_t type = 0;
            std::uint16_t offset = 0;
        };

        struct Value
        {
            std::uint8_t type = 0;
            std::size_t at = 0; ///< in `bytes`
            std::size_t firstLink = 0;
            std::size_t links = 0;
        };
        struct Entry
        {
            std::uint32_t number = 0;
            Kind kind = kUpdate;
            std::uint32_t mask = 0;
            std::uint32_t still = 0;
            std::size_t firstValue = 0;
            std::size_t values = 0;
        };
    }

    struct ClientEntityReplicator::Impl
    {
        Impl(const InterpolationOptions given, ClientEntityStats &counters) : options(given.Clamped()), stats(counters)
        {
            types.assign(BuiltIns().begin(), BuiltIns().end());
            types.resize(kMaxEntityTypes);
        }

        InterpolationOptions options;
        ClientEntityStats &stats;
        std::vector<Type> types;                // without fields: not told yet
        std::map<std::uint8_t, TypeMessage> told;
        std::uint64_t redefinitions = 0;
        ECS::EntityGroup group;
        std::unordered_map<std::uint32_t, Shown> shown;
        std::unordered_multimap<std::uint32_t, LinkFrom> links; // by the number that is meant
        std::vector<std::uint32_t> moving;                      // those with samples to go through
        std::size_t attached = 0;
        bool placesChanged = false;
        bool anyTick = false;
        std::uint32_t newestTick = 0;
        // For the acknowledgement
        std::uint32_t latest = 0;
        std::uint32_t bits = 0;
        // The message being read; kept for their memory
        std::vector<Entry> entries;
        std::vector<Value> values;
        std::vector<Link> fields;
        std::vector<std::byte> bytes;

        // ---- Reading ----

        enum class Answer : std::uint8_t
        {
            Good,
            Unready,
            Malformed,
        };

        /// All of the message before any of it is done
        Answer Decode(N2Net::ByteReader &reader, const std::size_t count)
        {
            entries.clear();
            values.clear();
            fields.clear();
            bytes.clear();
            for (std::size_t i = 0; i < count; ++i)
            {
                std::uint64_t number = 0;
                std::uint64_t head = 0;
                if (!ReadVarint(reader, number) || number == 0 || number > kMaxEntityNumber || !ReadVarint(reader, head) ||
                    head >> 3 > 0xFFFFFFFFu || (head & 3u) > kWhole)
                {
                    return Answer::Malformed;
                }
                Entry entry{.number = static_cast<std::uint32_t>(number),
                            .kind = static_cast<Kind>(head & 3u),
                            .mask = static_cast<std::uint32_t>(head >> 3),
                            .firstValue = values.size()};
                if ((head & 4u) != 0)
                {
                    std::uint64_t still = 0;
                    if (entry.kind != kUpdate || !ReadVarint(reader, still) || still == 0 || still > 0x7FFFFFFFu)
                    {
                        return Answer::Malformed;
                    }
                    entry.still = static_cast<std::uint32_t>(still);
                }
                if ((entry.kind == kGone) != (entry.mask == 0))
                {
                    return Answer::Malformed;
                }
                for (std::uint8_t index = 0; index < kMaxEntityTypes; ++index)
                {
                    if ((entry.mask >> index & 1u) == 0)
                    {
                        continue;
                    }
                    const Type &type = types[index];
                    if (type.fields.empty())
                    {
                        return Answer::Unready; // the reliable message that describes it is on its way
                    }
                    Value value{.type = index, .at = bytes.size(), .firstLink = fields.size()};
                    const bool here = type.component.IsValid();
                    if (here)
                    {
                        const std::vector<std::byte> &fresh = ECS::ComponentTypes::Get(type.component).defaults;
                        bytes.insert(bytes.end(), fresh.begin(), fresh.end());
                        bytes.resize(value.at + type.size);
                    }
                    if (!Read(type, index, reader, here ? bytes.data() + value.at : nullptr, fields))
                    {
                        return Answer::Malformed;
                    }
                    if (here)
                    {
                        value.links = fields.size() - value.firstLink;
                        values.push_back(value);
                    }
                }
                entry.values = values.size() - entry.firstValue;
                if (entry.kind == kUpdate && !shown.contains(entry.number))
                {
                    // Not by a server that keeps to its own rules, unless the same message has it whole, which it does not
                    return Answer::Unready;
                }
                entries.push_back(entry);
            }
            return reader.Failed() || reader.Remaining() != 0 ? Answer::Malformed : Answer::Good;
        }

        /// Nullopt also for one whose entity is not here: a system destroyed it, and it is not worth losing this one too
        [[nodiscard]] std::optional<ECS::Parent> GivenParent(const ECS::Entities &store, const Entry &entry) const
        {
            for (std::size_t i = entry.firstValue; i < entry.firstValue + entry.values; ++i)
            {
                if (values[i].type == kParent)
                {
                    ECS::Parent parent;
                    std::memcpy(&parent, bytes.data() + values[i].at, sizeof(parent));
                    return store.IsAlive(parent.entity) ? std::optional(parent) : std::nullopt;
                }
            }
            return std::nullopt;
        }

        void Forget()
        {
            shown.clear();
            links.clear();
            moving.clear();
            attached = 0;
        }

        // ---- Doing what it says ----

        void Unlink(const std::uint32_t owner, Shown &one, const std::uint32_t mask)
        {
            std::erase_if(one.links,
                          [&](const auto &link)
                          {
                              if ((mask >> link.second & 1u) == 0)
                              {
                                  return false;
                              }
                              const auto [first, last] = links.equal_range(link.first);
                              for (auto at = first; at != last; ++at)
                              {
                                  if (at->second.owner == owner && at->second.type == link.second)
                                  {
                                      links.erase(at);
                                      break;
                                  }
                              }
                              return true;
                          });
        }

        void Remove(ECS::Entities &store, const std::uint32_t number)
        {
            const auto found = shown.find(number);
            if (found == shown.end())
            {
                return;
            }
            // Those that follow it would be destroyed with it, and the server says itself what becomes of them
            std::vector<std::uint32_t> followers;
            const auto [first, last] = links.equal_range(number);
            for (auto at = first; at != last; ++at)
            {
                if (at->second.type == kParent)
                {
                    followers.push_back(at->second.owner);
                }
            }
            for (const std::uint32_t follower : followers)
            {
                Detach(store, follower, shown.at(follower));
            }
            Unlink(number, found->second, 0xFFFFFFFFu);
            attached -= found->second.attached ? 1 : 0;
            store.Destroy(found->second.entity);
            shown.erase(found); // `moving` finds out by itself
            ++stats.removed;
        }

        /// Stays where it is
        void Detach(ECS::Entities &store, const std::uint32_t number, Shown &one)
        {
            Unlink(number, one, 1u << kParent);
            store.Remove<ECS::Parent>(one.entity);
            attached -= one.attached ? 1 : 0;
            one.attached = false;
            one.samples.clear();
        }

        /// The handle that an Entity field gets, none while the entity is not here
        [[nodiscard]] Entity Target(const std::uint32_t number) const
        {
            const auto found = shown.find(number);
            return found != shown.end() ? found->second.entity : Entity{};
        }

        void Resolve(const Value &value)
        {
            for (std::size_t i = value.firstLink; i < value.firstLink + value.links; ++i)
            {
                const Entity target = Target(fields[i].target);
                std::memcpy(bytes.data() + value.at + fields[i].offset, &target, sizeof(target));
            }
        }

        void KeepLinks(const std::uint32_t number, Shown &one, const Value &value)
        {
            for (std::size_t i = value.firstLink; i < value.firstLink + value.links; ++i)
            {
                if (fields[i].target != 0)
                {
                    links.emplace(fields[i].target, LinkFrom{number, value.type, fields[i].offset});
                    one.links.emplace_back(fields[i].target, value.type);
                }
            }
        }

        [[nodiscard]] static Place PlaceNow(const ECS::Entities &store, const Shown &one)
        {
            if (const auto *const parent = one.attached ? store.Get<ECS::Parent>(one.entity) : nullptr)
            {
                return {parent->position, parent->rotation, parent->scale};
            }
            Place place;
            if (const auto *const position = store.Get<ECS::Position>(one.entity))
            {
                place.position = *position;
            }
            if (const auto *const rotation = store.Get<ECS::Rotation>(one.entity))
            {
                place.rotation = *rotation;
            }
            if (const auto *const scale = store.Get<ECS::Scale>(one.entity))
            {
                place.scale = *scale;
            }
            return place;
        }

        void Apply(ECS::Entities &store, const Entry &entry, const std::uint32_t tick)
        {
            if (entry.kind == kGone)
            {
                Remove(store, entry.number);
                return;
            }
            for (std::size_t i = entry.firstValue; i < entry.firstValue + entry.values; ++i)
            {
                Resolve(values[i]);
            }
            const std::optional<ECS::Parent> given = GivenParent(store, entry);
            const ECS::Parent *const parent = given.has_value() ? &*given : nullptr;

            const auto found = shown.find(entry.number);
            if (entry.kind == kWhole && (found == shown.end() || !store.IsAlive(found->second.entity)))
            {
                if (found != shown.end())
                {
                    Unlink(entry.number, found->second, 0xFFFFFFFFu);
                    attached -= found->second.attached ? 1 : 0;
                    found->second = {.moving = found->second.moving};
                }
                Create(store, entry, parent, tick);
                return;
            }
            if (found == shown.end())
            {
                return; // a change of one that the same message took away: no server that keeps to its own rules sends that
            }
            Shown &one = found->second;
            if (!store.IsAlive(one.entity))
            {
                return; // destroyed here: it stays away until the server sends it whole
            }
            // Its place goes through the samples, everything else is set at once
            Place place = one.samples.empty() ? PlaceNow(store, one) : one.samples.back().place;
            const auto *const before = one.attached ? store.Get<ECS::Parent>(one.entity) : nullptr;
            const Entity follows = before != nullptr ? before->entity : Entity{};
            bool fresh = false; // its place is another kind of place now
            if (entry.kind == kWhole)
            {
                const std::uint32_t gone = one.mask & ~entry.mask;
                for (std::uint8_t type = 0; type < kMaxEntityTypes; ++type)
                {
                    // (one with a Parent keeps the place in the world that comes of it)
                    const bool placed = type == kPosition || type == kRotation || type == kScale;
                    if ((gone >> type & 1u) != 0 && !(placed && parent != nullptr) && types[type].component.IsValid())
                    {
                        store.Remove(one.entity, types[type].component);
                    }
                }
                Unlink(entry.number, one, gone);
                one.mask = entry.mask;
                fresh = one.attached != (parent != nullptr);
            }
            fresh = fresh || (parent != nullptr && parent->entity != follows);
            if (fresh)
            {
                one.samples.clear();
                place = {};
                attached += (parent != nullptr ? 1 : 0) - (one.attached ? 1 : 0);
                one.attached = parent != nullptr;
            }
            bool moved = fresh;
            bool jumped = fresh;
            Unlink(entry.number, one, entry.mask);
            for (std::size_t i = entry.firstValue; i < entry.firstValue + entry.values; ++i)
            {
                const Value &value = values[i];
                const std::byte *const from = bytes.data() + value.at;
                KeepLinks(entry.number, one, value);
                switch (value.type)
                {
                case kNetworked:
                {
                    ECS::Networked networked;
                    std::memcpy(&networked, from, sizeof(networked));
                    jumped = jumped || networked.jump != one.jump;
                    one.jump = networked.jump;
                    networked.id = static_cast<std::int32_t>(entry.number);
                    store.Set(one.entity, networked);
                    break;
                }
                case kPosition:
                    std::memcpy(&place.position, from, sizeof(place.position));
                    moved = true;
                    break;
                case kRotation:
                    std::memcpy(&place.rotation, from, sizeof(place.rotation));
                    moved = true;
                    break;
                case kScale:
                    std::memcpy(&place.scale, from, sizeof(place.scale));
                    moved = true;
                    break;
                case kParent:
                    if (parent != nullptr)
                    {
                        place = {parent->position, parent->rotation, parent->scale};
                        moved = true;
                    }
                    break;
                default:
                    store.Set(one.entity, types[value.type].component, {from, types[value.type].size});
                }
            }
            if (!moved && !jumped)
            {
                return;
            }
            // What it does not have yet has to be there for Show to write
            if (one.attached && fresh)
            {
                static_cast<void>(ECS::Attach(store, one.entity, *parent));
            }
            else if (!one.attached)
            {
                AddMissing<ECS::Position>(store, one, kPosition, place.position);
                AddMissing<ECS::Rotation>(store, one, kRotation, place.rotation);
                AddMissing<ECS::Scale>(store, one, kScale, place.scale);
            }
            AddSample(entry.number, one, {tick, jumped, place}, entry.still);
        }

        template <typename T>
        static void AddMissing(ECS::Entities &store, const Shown &one, const std::uint8_t type, const T &value)
        {
            if ((one.mask >> type & 1u) != 0 && !store.Has<T>(one.entity))
            {
                store.Set(one.entity, value);
            }
        }

        void AddSample(const std::uint32_t number, Shown &one, const Sample &sample, const std::uint32_t still)
        {
            if (!one.samples.empty())
            {
                const Sample &last = one.samples.back();
                if (Since(last.tick, sample.tick) <= 0)
                {
                    const bool jump = last.jump || sample.jump;
                    one.samples.back() = sample; // a second message of the same tick
                    one.samples.back().jump = jump;
                }
                else
                {
                    if (still != 0 && Since(last.tick, sample.tick - still) > 0)
                    {
                        one.samples.push_back({sample.tick - still, false, Place(last.place)});
                    }
                    one.samples.push_back(sample);
                }
                while (one.samples.size() > options.maxSamplesPerObject)
                {
                    one.samples.erase(one.samples.begin());
                }
            }
            else
            {
                one.samples.push_back(sample);
            }
            if (!std::exchange(one.moving, true))
            {
                moving.push_back(number);
            }
        }

        void Create(ECS::Entities &store, const Entry &entry, const ECS::Parent *const parent, const std::uint32_t tick)
        {
            ECS::EntityTemplate with;
            ECS::Networked networked;
            Place place;
            for (std::size_t i = entry.firstValue; i < entry.firstValue + entry.values; ++i)
            {
                const Value &value = values[i];
                const Type &type = types[value.type];
                const std::span<const std::byte> from(bytes.data() + value.at, type.size);
                if (value.type == kNetworked)
                {
                    std::memcpy(&networked, from.data(), sizeof(networked));
                }
                else if (value.type != kParent || parent != nullptr)
                {
                    with.With(type.component, from);
                }
                if (value.type == kPosition)
                {
                    std::memcpy(&place.position, from.data(), sizeof(place.position));
                }
                if (value.type == kRotation)
                {
                    std::memcpy(&place.rotation, from.data(), sizeof(place.rotation));
                }
                if (value.type == kScale)
                {
                    std::memcpy(&place.scale, from.data(), sizeof(place.scale));
                }
            }
            networked.id = static_cast<std::int32_t>(entry.number);
            with.With(networked);
            if (parent != nullptr)
            {
                static_cast<void>(ECS::Place(with, store));
                place = {parent->position, parent->rotation, parent->scale};
            }
            std::vector<Entity> created;
            store.Create(with, 1, &created, group.Number());
            Shown &one = shown[entry.number];
            one.entity = created.front();
            one.mask = entry.mask;
            one.jump = networked.jump;
            one.attached = parent != nullptr;
            attached += one.attached ? 1 : 0;
            for (std::size_t i = entry.firstValue; i < entry.firstValue + entry.values; ++i)
            {
                KeepLinks(entry.number, one, values[i]);
            }
            if ((entry.mask & kPlace) != 0)
            {
                one.samples.push_back({tick, true, place}); // it is shown there already
            }
            ++stats.created;
            // Those that named it before it was here
            const auto [first, last] = links.equal_range(entry.number);
            for (auto at = first; at != last; ++at)
            {
                const LinkFrom &link = at->second;
                const auto owner = shown.find(link.owner);
                if (owner == shown.end() || link.type == kParent)
                {
                    continue;
                }
                if (auto *const component = static_cast<std::byte *>(store.Get(owner->second.entity, types[link.type].component)))
                {
                    std::memcpy(component + link.offset, &one.entity, sizeof(one.entity));
                }
            }
        }

        // ---- Showing ----

        static void Put(ECS::Entities &store, const Shown &one, const Place &place)
        {
            if (one.attached)
            {
                if (auto *const parent = store.Get<ECS::Parent>(one.entity))
                {
                    parent->position = place.position;
                    parent->rotation = place.rotation;
                    parent->scale = place.scale;
                }
                return;
            }
            if (auto *const position = store.Get<ECS::Position>(one.entity); position != nullptr && (one.mask >> kPosition & 1u) != 0)
            {
                *position = place.position;
            }
            if (auto *const rotation = store.Get<ECS::Rotation>(one.entity); rotation != nullptr && (one.mask >> kRotation & 1u) != 0)
            {
                *rotation = place.rotation;
            }
            if (auto *const scale = store.Get<ECS::Scale>(one.entity); scale != nullptr && (one.mask >> kScale & 1u) != 0)
            {
                *scale = place.scale;
            }
        }

        /// Puts it where it was then. False when it stays there until something new comes.
        bool ShowOne(ECS::Entities &store, Shown &one, const std::optional<double> renderTick, const double rate) const
        {
            std::vector<Sample> &samples = one.samples;
            if (samples.empty())
            {
                return false;
            }
            const Sample last = samples.back();
            if (!renderTick.has_value())
            {
                Put(store, one, last.place);
                samples.assign(1, last);
                return false;
            }
            const auto age = [&](const std::uint32_t tick)
            {
                const double ticks = *renderTick - static_cast<double>(tick);
                return ticks - 4294967296.0 * std::round(ticks / 4294967296.0);
            };
            std::size_t at = samples.size() - 1;
            while (at > 0 && age(samples[at].tick) < 0.0)
            {
                --at;
            }
            const double since = age(samples[at].tick);
            if (at + 1 < samples.size())
            {
                Place place = samples[at].place;
                const Sample &next = samples[at + 1];
                if (since > 0.0 && !next.jump)
                {
                    place = Between(place, next.place, static_cast<float>(since / (since - age(next.tick))));
                }
                Put(store, one, place);
                samples.erase(samples.begin(), samples.begin() + static_cast<std::ptrdiff_t>(at));
                return true;
            }
            // Past the newest. While the server's messages are late it goes on as it did, for a while.
            Place place = last.place;
            const double late = age(newestTick);
            const bool guess = at > 0 && !last.jump && last.tick == newestTick && late > 0.0;
            if (guess)
            {
                const Sample &before = samples[at - 1];
                const double ahead = std::min(late, static_cast<double>(options.maxExtrapolationMicros) * rate / 1e6);
                const auto by = static_cast<float>(ahead / static_cast<double>(Since(before.tick, last.tick)));
                place.position.x += (last.place.position.x - before.place.position.x) * by;
                place.position.y += (last.place.position.y - before.place.position.y) * by;
                place.position.z += (last.place.position.z - before.place.position.z) * by;
                samples.erase(samples.begin(), samples.begin() + static_cast<std::ptrdiff_t>(at - 1));
            }
            Put(store, one, place);
            if (!guess && last.tick != newestTick)
            {
                samples.assign(1, last);
                return since < 0.0;
            }
            return true;
        }
    };

    ClientEntityReplicator::ClientEntityReplicator(const InterpolationOptions options) : _impl(std::make_unique<Impl>(options, _stats))
    {
    }

    ClientEntityReplicator::~ClientEntityReplicator() = default;

    bool ClientEntityReplicator::OnType(const std::span<const std::uint8_t> message)
    {
        std::optional<TypeMessage> type = DecodeType(message);
        if (!type || _impl->told.contains(type->index))
        {
            return false;
        }
        Type &here = _impl->types[type->index];
        here = Resolve(*type);
        if (!here.component.IsValid())
        {
            Logger::Warn(std::format("Networked entities: the server sends '{}', and there is no component with those fields here: it is "
                                     "left out",
                                     type->name));
        }
        _impl->told.emplace(type->index, std::move(*type));
        return true;
    }

    bool ClientEntityReplicator::OnUpdate(ECS::Entities &store, const std::span<const std::uint8_t> message)
    {
        Impl &impl = *_impl;
        N2Net::ByteReader reader(message);
        const std::uint8_t type = reader.U8();
        const std::uint32_t sequence = reader.U32();
        const std::uint32_t tick = reader.U32();
        const std::uint16_t count = reader.U16();
        if (reader.Failed() || type != kEntityUpdateType || sequence == 0 || count == 0 || reader.Remaining() < std::size_t{count} * 2)
        {
            return false;
        }
        NoteTick(tick);
        if (sequence <= impl.latest)
        {
            return true;
        }
        if (impl.group.Store() != &store)
        {
            // The first message, or the entities of the one before are gone with their store
            impl.group.MoveTo(store);
            impl.Forget();
        }
        if (const std::uint64_t now = ECS::ComponentTypes::Redefinitions(); now != impl.redefinitions)
        {
            impl.redefinitions = now;
            for (const auto &[index, told] : impl.told)
            {
                impl.types[index] = Resolve(told);
            }
        }
        const Impl::Answer answer = impl.Decode(reader, count);
        if (answer != Impl::Answer::Good)
        {
            _stats.messagesUnready += answer == Impl::Answer::Unready ? 1 : 0;
            return answer != Impl::Answer::Malformed;
        }
        const auto creates = static_cast<std::size_t>(std::ranges::count_if(
            impl.entries, [&](const Entry &entry) { return entry.kind == kWhole && !impl.shown.contains(entry.number); }));
        if (impl.shown.size() + creates > kMaxNetworkedEntities)
        {
            return false;
        }
        for (const Entry &entry : impl.entries)
        {
            impl.Apply(store, entry, tick);
        }
        const std::uint32_t further = sequence - impl.latest;
        impl.bits = impl.latest == 0 || further > 32 ? 0 : (further == 32 ? 0 : impl.bits << further) | 1u << (further - 1);
        impl.latest = sequence;
        impl.placesChanged = true;
        _ackPending = true;
        ++_stats.messagesApplied;
        return true;
    }

    void ClientEntityReplicator::NoteTick(const std::uint32_t tick)
    {
        if (!_impl->anyTick || Since(_impl->newestTick, tick) > 0)
        {
            _impl->anyTick = true;
            _impl->newestTick = tick;
        }
    }

    std::vector<std::uint8_t> ClientEntityReplicator::TakeAck()
    {
        _ackPending = false;
        std::vector<std::uint8_t> message;
        WireWriter writer(message);
        writer.U8(kEntityAckType);
        writer.U32(_impl->latest);
        writer.U32(_impl->bits);
        return message;
    }

    void ClientEntityReplicator::Show(ECS::Entities &store, const std::optional<double> renderTick, const double tickRate)
    {
        Impl &impl = *_impl;
        if (impl.group.Store() != &store)
        {
            return;
        }
        impl.placesChanged = impl.placesChanged || !impl.moving.empty();
        std::erase_if(impl.moving,
                      [&](const std::uint32_t number)
                      {
                          const auto found = impl.shown.find(number);
                          if (found == impl.shown.end())
                          {
                              return true;
                          }
                          found->second.moving = impl.ShowOne(store, found->second, renderTick, tickRate);
                          return !found->second.moving;
                      });
        if (impl.attached > 0 && impl.placesChanged)
        {
            // AttachSystem does this too, but at the fixed ticks, and these move every frame
            for (const auto &[number, one] : impl.shown)
            {
                if (!one.attached)
                {
                    continue;
                }
                const auto *const parent = store.Get<ECS::Parent>(one.entity);
                auto *const position = store.Get<ECS::Position>(one.entity);
                auto *const rotation = store.Get<ECS::Rotation>(one.entity);
                auto *const scale = store.Get<ECS::Scale>(one.entity);
                if (parent != nullptr && position != nullptr && rotation != nullptr && scale != nullptr)
                {
                    static_cast<void>(ECS::PlaceOf(store, *parent, *position, *rotation, *scale));
                }
            }
        }
        impl.placesChanged = false;
    }

    void ClientEntityReplicator::RemoveForeign(ECS::Entities &store)
    {
        const std::array networked{ECS::IdOf<ECS::Networked>()};
        std::size_t ours = 0;
        const bool here = _impl->group.Store() == &store;
        if (here)
        {
            for (const ECS::ChunkView &chunk : store.Chunks(networked, {}, _impl->group.Number()))
            {
                ours += chunk.Count();
            }
        }
        if (store.CountWith(networked) == ours)
        {
            return;
        }
        for (const Entity entity : store.With(networked))
        {
            if (!here || store.GroupOf(entity) != _impl->group.Number())
            {
                store.Destroy(entity);
                ++_stats.foreignRemoved;
            }
        }
    }

    ECS::Entity ClientEntityReplicator::Find(const std::uint32_t number) const { return _impl->Target(number); }

    std::size_t ClientEntityReplicator::EntityCount() const { return _impl->shown.size(); }
}
