#include "engine/network/EntityReplication.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>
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
        constexpr std::uint32_t kNone = 0xFFFFFFFFu;
        constexpr std::uint32_t kMostMessages = 64;
        constexpr std::uint32_t Bit(const std::size_t type) { return 1u << type; }
        /// Ticks are 32 bits and wrap
        std::int32_t Since(const std::uint32_t then, const std::uint32_t now) { return static_cast<std::int32_t>(now - then); }

        /// The components of one type, by the slots of their entities
        struct Column
        {
            std::vector<std::byte> raw;    ///< as they were at the last tick
            std::vector<std::uint8_t> wire; ///< and what that is on the wire, maxBytes each
            std::vector<std::uint16_t> length;
        };

        struct SentType
        {
            Type type;
            float step = 0.0f;
            Column column;
        };

        struct Slot
        {
            Entity entity;
            std::uint32_t number = 0; ///< 0: free
            std::uint32_t parent = kNone; ///< the slot of the entity in its Parent, when that is sent too
            std::uint32_t mask = 0;       ///< the types it has
            std::uint32_t epoch = 0;
            float radius = 0.0f;
            float priority = 1.0f;
            Math::Vector3 position{0.0f, 0.0f, 0.0f};
            bool tooLarge = false;
            // When its place changed last, and the last time it had been still before that: from when to when. A client that was
            // told the place then knows by `stillUntil` that the entity did not begin to move earlier.
            std::uint32_t moved = 0;
            std::uint32_t stillFrom = 0;
            std::uint32_t stillUntil = 0;
        };

        /// What a client has, and still has to be told, of the entity in a slot
        struct Known
        {
            std::uint32_t dirty = 0;     ///< types whose value it may not have
            bool known = false;          ///< it was sent the entity
            bool whole = true;           ///< it has to be sent all of it, and to confirm that
            std::uint32_t wholeFrom = 0; ///< the first sequence that can confirm it
            std::uint32_t wholeSent = 0; ///< the sequence on its way that does; 0: none
            bool placed = false;
            std::uint32_t placeTick = 0; ///< of the last place it was sent
            std::uint32_t lastTick = 0;  ///< something of it was sent
        };

        struct RecordEntry
        {
            std::uint32_t number = 0;
            std::uint32_t slot = 0;
            std::uint32_t mask = 0;
            Kind kind = kUpdate;
        };
        struct Record
        {
            std::uint32_t sequence = 0;
            std::uint64_t at = 0;
            std::vector<RecordEntry> entries;
            bool saidAgain = false; ///< it took so long that what it said goes again. It may still be confirmed.
        };

        struct Leaving
        {
            std::uint32_t from = 0; ///< the first sequence that can say it: an older one was about an earlier time
            std::uint32_t sent = 0; ///< the sequence on its way that does; 0: none
        };

        struct Client
        {
            std::vector<Known> known;                  // by slot
            std::map<std::uint32_t, Leaving> leaving;  // the numbers it must be told are gone
            std::deque<Record> records;
            std::uint32_t nextSequence = 1;
        };
    }

    struct ServerEntityReplicator::Impl
    {
        Impl(EntityReplicationOptions given, ServerEntityStats &counters) : options(given), stats(counters)
        {
            options.maxMessageBytes = std::clamp<std::size_t>(options.maxMessageBytes, 64, kMaxStateUpdateBytes);
            options.maxMessagesPerTick = std::clamp(options.maxMessagesPerTick, 1u, kMostMessages);
            options.maxEntities = std::min(options.maxEntities, kMaxNetworkedEntities);
            for (const Type &type : BuiltIns())
            {
                types.push_back({.type = type, .column = {}});
            }
        }

        EntityReplicationOptions options;
        ServerEntityStats &stats;
        std::map<std::string, float, std::less<>> wanted; // the game's types, with their steps
        std::vector<SentType> types;
        std::size_t announced = kFirstOwnType;
        std::vector<Slot> slots;
        std::vector<std::uint32_t> freeSlots;
        std::unordered_map<std::uint32_t, std::uint32_t> byNumber;
        std::map<ClientId, Client> clients;
        std::uint32_t nextNumber = 1;
        std::uint32_t epoch = 0;
        std::uint32_t tick = 0;
        std::uint32_t tickBefore = 0;
        bool anyTick = false;
        bool saidFull = false;
        bool saidTooLarge = false;
        std::map<std::string, std::string, std::less<>> refused; // types that cannot be sent, and why
        // Kept for their memory
        std::vector<std::uint32_t> rows;
        std::vector<std::uint32_t> changed;
        std::vector<std::uint8_t> bytes;
        std::vector<std::uint8_t> scope;

        // ---- Looking at the entities ----

        void FindTypes()
        {
            for (const auto &[name, step] : wanted)
            {
                const ECS::ComponentId id = ECS::ComponentTypes::Find(name);
                if (!id.IsValid() || std::ranges::any_of(types, [&](const SentType &sent) { return sent.type.component == id; }))
                {
                    continue;
                }
                auto own = types.size() < kMaxEntityTypes
                               ? OwnType(id, step)
                               : std::unexpected(std::format("'{}' cannot be sent: {} component types are sent already", name,
                                                             kMaxEntityTypes));
                if (!own)
                {
                    if (std::string &said = refused[name]; said != own.error())
                    {
                        said = own.error();
                        Logger::Error("Networked entities: " + said);
                    }
                    continue;
                }
                types.push_back({.type = std::move(*own), .step = step, .column = {}});
                Grow(types.back());
            }
        }

        void Grow(SentType &sent) const
        {
            sent.column.raw.resize(slots.size() * sent.type.size);
            sent.column.wire.resize(slots.size() * sent.type.maxBytes);
            sent.column.length.resize(slots.size());
        }

        /// What follows an entity that is sent is sent too, or the clients would have half of a thing
        static void Follow(ECS::Entities &store)
        {
            const std::array parents{ECS::IdOf<ECS::Parent>()};
            const std::array networked{ECS::IdOf<ECS::Networked>()};
            std::vector<std::pair<Entity, ECS::Networked>> found;
            for (const ECS::ChunkView &chunk : store.Chunks(parents, networked))
            {
                if (chunk.Find(networked[0]) != nullptr)
                {
                    continue;
                }
                const auto of = chunk.Read<ECS::Parent>();
                for (std::size_t i = 0; i < chunk.Count(); ++i)
                {
                    Entity above = of[i].entity;
                    for (std::size_t depth = 0; above && depth < ECS::Parent::kMaxDepth; ++depth)
                    {
                        if (const auto *const root = store.Get<ECS::Networked>(above))
                        {
                            found.emplace_back(chunk.Handles()[i], ECS::Networked{0, root->radius, root->priority, 0});
                            break;
                        }
                        const auto *const next = store.Get<ECS::Parent>(above);
                        above = next != nullptr ? next->entity : Entity{};
                    }
                }
            }
            for (const auto &[entity, value] : found)
            {
                store.Set(entity, value);
            }
        }

        std::uint32_t SlotFor(const Entity entity, ECS::Networked &networked)
        {
            if (const auto found = byNumber.find(static_cast<std::uint32_t>(networked.id));
                found != byNumber.end() && slots[found->second].entity == entity)
            {
                return found->second;
            }
            networked.id = 0; // also of one that was copied from another
            if (byNumber.size() >= options.maxEntities || nextNumber > kMaxEntityNumber)
            {
                if (!std::exchange(saidFull, true))
                {
                    Logger::Error(std::format("Networked entities: there are more than {}, and those over it are not sent",
                                              options.maxEntities));
                }
                return kNone;
            }
            std::uint32_t slot = static_cast<std::uint32_t>(slots.size());
            if (freeSlots.empty())
            {
                slots.emplace_back();
            }
            else
            {
                slot = freeSlots.back();
                freeSlots.pop_back();
            }
            slots[slot] = Slot{.entity = entity, .number = nextNumber++, .moved = tick, .stillFrom = tick, .stillUntil = tick};
            byNumber.emplace(slots[slot].number, slot);
            networked.id = static_cast<std::int32_t>(slots[slot].number);
            return slot;
        }

        /// Gives every one its number and slot, before the values are read: they can name each other
        void Number(ECS::Entities &store)
        {
            rows.clear();
            const std::array networked{ECS::IdOf<ECS::Networked>()};
            for (const ECS::ChunkView &chunk : store.Chunks(networked))
            {
                for (const Entity entity : chunk.Handles())
                {
                    ECS::Networked &value = *store.Get<ECS::Networked>(entity);
                    const std::uint32_t index = SlotFor(entity, value);
                    rows.push_back(index);
                    if (index != kNone)
                    {
                        Slot &slot = slots[index];
                        slot.epoch = epoch;
                        slot.radius = value.radius > 0.0f ? value.radius : 0.0f; // (NaN is 0)
                        slot.priority = std::isfinite(value.priority) ? std::clamp(value.priority, 0.001f, 1000.0f) : 1.0f;
                    }
                }
            }
            for (SentType &sent : types)
            {
                Grow(sent);
            }
        }

        void ReadValues(ECS::Entities &store)
        {
            const NumberOf numberOf = [&](const Entity entity) -> std::uint32_t
            {
                const auto *const networked = store.Get<ECS::Networked>(entity);
                return networked != nullptr ? static_cast<std::uint32_t>(networked->id) : 0;
            };
            std::vector<ECS::ComponentId> components;
            for (std::size_t type = kNetworked + 1; type < types.size(); ++type)
            {
                components.push_back(types[type].type.component);
            }
            const std::array networked{ECS::IdOf<ECS::Networked>()};
            std::vector<const std::byte *> columns(types.size());
            std::size_t row = 0;
            for (const ECS::ChunkView &chunk : store.Chunks(networked, components))
            {
                for (std::size_t type = 0; type < types.size(); ++type)
                {
                    columns[type] = static_cast<const std::byte *>(chunk.Find(types[type].type.component));
                }
                for (std::size_t i = 0; i < chunk.Count(); ++i, ++row)
                {
                    if (rows[row] != kNone)
                    {
                        ReadOne(rows[row], columns, i, numberOf);
                    }
                }
            }
        }

        void ReadOne(const std::uint32_t index, const std::vector<const std::byte *> &columns, const std::size_t row,
                     const NumberOf &numberOf)
        {
            Slot &slot = slots[index];
            slot.parent = kNone;
            if (columns[kParent] != nullptr)
            {
                ECS::Parent parent;
                std::memcpy(&parent, columns[kParent] + row * sizeof(parent), sizeof(parent));
                const auto found = byNumber.find(parent.entity ? numberOf(parent.entity) : 0);
                slot.parent = found != byNumber.end() ? found->second : kNone;
            }
            if (columns[kPosition] != nullptr)
            {
                std::memcpy(&slot.position.x, columns[kPosition] + row * sizeof(ECS::Position), sizeof(float));
                std::memcpy(&slot.position.y, columns[kPosition] + row * sizeof(ECS::Position) + 4, sizeof(float));
                std::memcpy(&slot.position.z, columns[kPosition] + row * sizeof(ECS::Position) + 8, sizeof(float));
            }
            std::uint32_t mask = 0;
            std::uint32_t news = 0;
            std::size_t total = 0;
            for (std::size_t t = 0; t < types.size(); ++t)
            {
                if (columns[t] == nullptr || (slot.parent == kNone ? t == kParent : (Bit(t) & kWorldPlace) != 0))
                {
                    continue;
                }
                const Type &type = types[t].type;
                Column &column = types[t].column;
                const std::byte *const value = columns[t] + row * type.size;
                std::byte *const before = column.raw.data() + index * type.size;
                std::uint8_t *const wire = column.wire.data() + index * type.maxBytes;
                mask |= Bit(t);
                const bool had = (slot.mask & Bit(t)) != 0;
                if (!had || type.hasEntities || std::memcmp(before, value, type.size) != 0)
                {
                    std::memcpy(before, value, type.size);
                    bytes.clear();
                    Write(type, value, numberOf, bytes);
                    if (!had || column.length[index] != bytes.size() || std::memcmp(wire, bytes.data(), bytes.size()) != 0)
                    {
                        std::memcpy(wire, bytes.data(), bytes.size());
                        column.length[index] = static_cast<std::uint16_t>(bytes.size());
                        news |= Bit(t);
                    }
                }
                total += column.length[index];
            }
            slot.tooLarge = total > kMaxEntityBytes;
            if (slot.tooLarge && !std::exchange(saidTooLarge, true))
            {
                Logger::Error(std::format("Networked entities: entity {} takes {} bytes, more than {}, and is not sent", slot.number,
                                          total, kMaxEntityBytes));
            }
            if ((news & kPlace) != 0)
            {
                if (slot.moved != tickBefore)
                {
                    slot.stillFrom = slot.moved;
                    slot.stillUntil = tickBefore;
                }
                slot.moved = tick;
            }
            if (mask != slot.mask)
            {
                slot.mask = mask;
                for (auto &[id, client] : clients)
                {
                    if (index < client.known.size() && client.known[index].known)
                    {
                        Again(client, client.known[index]);
                    }
                }
            }
            if (news != 0)
            {
                for (auto &[id, client] : clients)
                {
                    if (index < client.known.size())
                    {
                        client.known[index].dirty |= news;
                    }
                }
            }
        }

        /// The client has to be sent all of it, from the next message on
        static void Again(const Client &client, Known &known)
        {
            known.whole = true;
            known.wholeFrom = client.nextSequence;
            known.wholeSent = 0;
        }

        static void Leave(Client &client, const Slot &slot, Known &known)
        {
            if (known.known)
            {
                client.leaving[slot.number] = {.from = client.nextSequence};
            }
            known = {};
        }

        void DropGone()
        {
            for (std::uint32_t index = 0; index < slots.size(); ++index)
            {
                Slot &slot = slots[index];
                if (slot.number == 0 || slot.epoch == epoch)
                {
                    continue;
                }
                for (auto &[id, client] : clients)
                {
                    if (index < client.known.size())
                    {
                        Leave(client, slot, client.known[index]);
                    }
                }
                byNumber.erase(slot.number);
                slot = {};
                freeSlots.push_back(index);
            }
        }

        // ---- What became of a message ----

        void Settle(Client &client, const Record &record, const bool arrived)
        {
            ++(arrived ? stats.messagesAcked : stats.messagesLost);
            if (arrived || !record.saidAgain)
            {
                Consider(client, record, arrived);
            }
        }

        void Consider(Client &client, const Record &record, const bool arrived)
        {
            for (const RecordEntry &entry : record.entries)
            {
                if (entry.kind == kGone)
                {
                    const auto found = client.leaving.find(entry.number);
                    if (found == client.leaving.end())
                    {
                        continue;
                    }
                    if (arrived && Since(found->second.from, record.sequence) >= 0)
                    {
                        client.leaving.erase(found);
                    }
                    else if (!arrived && found->second.sent == record.sequence)
                    {
                        found->second.sent = 0;
                    }
                    continue;
                }
                if (slots[entry.slot].number != entry.number || !client.known[entry.slot].known)
                {
                    continue; // gone since, or out of the client's sight
                }
                Known &known = client.known[entry.slot];
                if (arrived)
                {
                    if (entry.kind == kWhole && known.whole && Since(known.wholeFrom, record.sequence) >= 0)
                    {
                        known.whole = false;
                    }
                    continue;
                }
                known.dirty |= entry.mask & slots[entry.slot].mask;
                known.placed = known.placed && (entry.mask & kPlace) == 0;
                if (known.wholeSent == record.sequence)
                {
                    known.wholeSent = 0;
                }
            }
        }

        // ---- What goes to a client ----

        enum Scope : std::uint8_t
        {
            Unknown,
            Looking,
            In,
            Out,
        };

        /// Whether the client is to have the entity. One that follows another is where that one is.
        bool InScope(const Client &client, const std::uint32_t index, const std::optional<Math::Vector3> &observer)
        {
            std::uint32_t at = index;
            std::uint8_t answer = Unknown;
            std::size_t depth = 0;
            while (answer == Unknown)
            {
                const Slot &slot = slots[at];
                if (scope[at] != Unknown)
                {
                    answer = scope[at] == In ? In : Out; // (Looking: they go round in a circle)
                }
                else if (slot.tooLarge || ++depth > ECS::Parent::kMaxDepth)
                {
                    answer = Out;
                }
                else if (slot.parent != kNone)
                {
                    scope[at] = Looking;
                    at = slot.parent;
                }
                else if (slot.radius <= 0.0f)
                {
                    answer = In;
                }
                else if (!observer.has_value())
                {
                    answer = Out;
                }
                else
                {
                    // It leaves a little farther out than it comes, or one at the edge would come and go all the time
                    const double radius = static_cast<double>(slot.radius) * (client.known[at].known ? 1.1 : 1.0);
                    const double x = static_cast<double>(slot.position.x) - static_cast<double>(observer->x);
                    const double y = static_cast<double>(slot.position.y) - static_cast<double>(observer->y);
                    const double z = static_cast<double>(slot.position.z) - static_cast<double>(observer->z);
                    answer = x * x + y * y + z * z <= radius * radius ? In : Out;
                }
            }
            for (std::uint32_t back = index; back != at; back = slots[back].parent)
            {
                scope[back] = answer;
            }
            scope[at] = answer;
            return answer == In;
        }

        std::vector<std::vector<std::uint8_t>> Build(Client &client, const std::uint64_t now, const std::size_t maxBytes,
                                                     const std::optional<Math::Vector3> &observer, const std::uint64_t roundTrip)
        {
            while (!client.records.empty() && now - client.records.front().at > options.recordTimeoutMicros)
            {
                const Record record = std::move(client.records.front());
                client.records.pop_front();
                Settle(client, record, false);
            }
            // The last message before everything rests has none after it whose confirmation would tell that it was lost
            const std::uint64_t patience = roundTrip == 0 ? 250'000 : roundTrip + roundTrip / 2 + 50'000;
            for (Record &record : client.records)
            {
                if (now - record.at <= patience)
                {
                    break;
                }
                if (!std::exchange(record.saidAgain, true))
                {
                    Consider(client, record, false);
                }
            }

            struct Candidate
            {
                float score;
                std::uint32_t slot;
            };
            std::vector<Candidate> candidates;
            client.known.resize(slots.size());
            scope.assign(slots.size(), Unknown);
            for (std::uint32_t index = 0; index < slots.size(); ++index)
            {
                const Slot &slot = slots[index];
                if (slot.number == 0)
                {
                    continue;
                }
                Known &known = client.known[index];
                if (!InScope(client, index, observer))
                {
                    Leave(client, slot, known);
                    continue;
                }
                if (!known.known)
                {
                    client.leaving.erase(slot.number); // back before it was told: the whole of it says as much
                }
                if (known.whole ? known.wholeSent == 0 || (known.dirty & slot.mask) != 0 : (known.dirty & slot.mask) != 0)
                {
                    const float waited = known.known ? static_cast<float>(std::max(Since(known.lastTick, tick), 1)) : 1e6f;
                    candidates.push_back({waited * slot.priority, index});
                }
            }
            const std::size_t limit = std::min(maxBytes, options.maxMessageBytes);
            std::vector<std::vector<std::uint8_t>> messages;
            if (limit <= kEntityUpdateHeaderBytes || client.nextSequence > kNone - kMostMessages)
            {
                return messages;
            }
            const auto sooner = [](const Candidate &a, const Candidate &b)
            { return a.score != b.score ? a.score > b.score : a.slot < b.slot; };
            const std::size_t most = limit * options.maxMessagesPerTick / 4 + 1; // no entry is under four bytes
            if (candidates.size() > most)
            {
                std::ranges::nth_element(candidates, candidates.begin() + static_cast<std::ptrdiff_t>(most), sooner);
                stats.deferred += candidates.size() - most;
                candidates.resize(most);
            }
            std::ranges::sort(candidates, sooner);

            Record record;
            std::vector<std::uint8_t> entries;
            const auto flush = [&]
            {
                if (record.entries.empty())
                {
                    return;
                }
                record.sequence = client.nextSequence++;
                record.at = now;
                std::vector<std::uint8_t> &message = messages.emplace_back();
                message.reserve(kEntityUpdateHeaderBytes + entries.size());
                WireWriter writer(message);
                writer.U8(kEntityUpdateType);
                writer.U32(record.sequence);
                writer.U32(tick);
                writer.U16(static_cast<std::uint16_t>(record.entries.size()));
                writer.Bytes(entries);
                ++stats.messagesSent;
                stats.bytesSent += message.size();
                client.records.push_back(std::move(record));
                record = {};
                entries.clear();
            };
            /// Puts what is in `bytes` into this message or the next. False when this tick has no more.
            const auto put = [&](const RecordEntry &entry)
            {
                if (kEntityUpdateHeaderBytes + entries.size() + bytes.size() > limit)
                {
                    flush();
                }
                if (messages.size() >= options.maxMessagesPerTick || kEntityUpdateHeaderBytes + bytes.size() > limit)
                {
                    return false;
                }
                entries.insert(entries.end(), bytes.begin(), bytes.end());
                record.entries.push_back(entry);
                return true;
            };

            for (auto &[number, leaving] : client.leaving)
            {
                if (leaving.sent != 0)
                {
                    continue;
                }
                bytes.clear();
                WireWriter writer(bytes);
                writer.Varint(number);
                writer.Varint(kGone);
                if (!put({.number = number, .kind = kGone}))
                {
                    break;
                }
                leaving.sent = client.nextSequence;
                ++stats.gonesSent;
            }
            for (std::size_t i = 0; i < candidates.size(); ++i)
            {
                const Candidate &candidate = candidates[i];
                if (messages.size() >= options.maxMessagesPerTick)
                {
                    stats.deferred += candidates.size() - i;
                    break;
                }
                const Slot &slot = slots[candidate.slot];
                Known &known = client.known[candidate.slot];
                if (slot.parent != kNone && client.known[slot.parent].whole)
                {
                    continue; // its parent first, and until the client says it has that
                }
                const Kind kind = known.whole ? kWhole : kUpdate;
                const std::uint32_t mask = known.whole ? slot.mask : known.dirty & slot.mask;
                std::uint32_t still = 0;
                if (kind == kUpdate && (mask & kPlace) != 0 && known.placed && Since(slot.stillFrom, known.placeTick) >= 0 &&
                    Since(known.placeTick, slot.stillUntil) > 0)
                {
                    still = static_cast<std::uint32_t>(Since(slot.stillUntil, tick));
                }
                bytes.clear();
                WireWriter writer(bytes);
                writer.Varint(slot.number);
                writer.Varint(static_cast<std::uint64_t>(mask) << 3 | (still != 0 ? 4u : 0u) | kind);
                if (still != 0)
                {
                    writer.Varint(still);
                }
                for (std::size_t type = 0; type < types.size(); ++type)
                {
                    if ((mask & Bit(type)) != 0)
                    {
                        const Column &column = types[type].column;
                        writer.Bytes({column.wire.data() + candidate.slot * types[type].type.maxBytes, column.length[candidate.slot]});
                    }
                }
                if (!put({.number = slot.number, .slot = candidate.slot, .mask = mask, .kind = kind}))
                {
                    ++stats.deferred;
                    continue;
                }
                ++(kind == kWhole ? stats.wholeSent : stats.updatesSent);
                if (kind == kWhole)
                {
                    known.wholeSent = client.nextSequence;
                    known.wholeFrom = known.known ? known.wholeFrom : client.nextSequence;
                }
                known.known = true;
                known.dirty = 0;
                known.lastTick = tick;
                if ((mask & kPlace) != 0)
                {
                    known.placed = true;
                    known.placeTick = tick;
                }
            }
            flush();
            return messages;
        }
    };

    ServerEntityReplicator::ServerEntityReplicator(const EntityReplicationOptions options)
        : _impl(std::make_unique<Impl>(options, _stats))
    {
    }

    ServerEntityReplicator::~ServerEntityReplicator() = default;

    std::expected<void, std::string> ServerEntityReplicator::Send(const std::string_view component, const float step)
    {
        if (!std::isfinite(step) || step < 0.0f)
        {
            return std::unexpected(std::format("'{}' cannot be sent in steps of {}", component, step));
        }
        for (const Type &type : BuiltIns())
        {
            if (type.name == component)
            {
                return {}; // as it is
            }
        }
        if (component == "Velocity" || component == "Lifetime")
        {
            return std::unexpected(std::format("'{}' cannot be sent: the clients' own systems would act on it, beside the server's",
                                               component));
        }
        if (const ECS::ComponentId id = ECS::ComponentTypes::Find(component); id.IsValid())
        {
            if (const auto own = OwnType(id, step); !own)
            {
                return std::unexpected(own.error());
            }
        }
        _impl->wanted.try_emplace(std::string(component), step);
        return {};
    }

    void ServerEntityReplicator::AddClient(const ClientId client) { _impl->clients.try_emplace(client); }
    void ServerEntityReplicator::RemoveClient(const ClientId client) { _impl->clients.erase(client); }

    void ServerEntityReplicator::BeginTick(ECS::Entities *const store, const std::uint32_t serverTick)
    {
        Impl &impl = *_impl;
        impl.tickBefore = impl.anyTick ? impl.tick : serverTick;
        impl.tick = serverTick;
        impl.anyTick = true;
        ++impl.epoch;
        if (store != nullptr)
        {
            impl.FindTypes();
            Impl::Follow(*store);
            impl.Number(*store);
            impl.ReadValues(*store);
        }
        impl.DropGone();
    }

    std::vector<std::vector<std::uint8_t>> ServerEntityReplicator::TakeNewTypeMessages()
    {
        std::vector<std::vector<std::uint8_t>> messages;
        for (; _impl->announced < _impl->types.size(); ++_impl->announced)
        {
            const SentType &sent = _impl->types[_impl->announced];
            messages.push_back(EncodeType(static_cast<std::uint8_t>(_impl->announced), sent.type, sent.step));
        }
        return messages;
    }

    std::vector<std::vector<std::uint8_t>> ServerEntityReplicator::TypeMessages() const
    {
        std::vector<std::vector<std::uint8_t>> messages;
        for (std::size_t type = kFirstOwnType; type < _impl->announced; ++type)
        {
            messages.push_back(EncodeType(static_cast<std::uint8_t>(type), _impl->types[type].type, _impl->types[type].step));
        }
        return messages;
    }

    std::vector<std::vector<std::uint8_t>> ServerEntityReplicator::BuildForClient(const ClientId client, const std::uint64_t nowMicros,
                                                                                  const std::size_t maxMessageBytes,
                                                                                  const std::optional<Math::Vector3> observer,
                                                                                  const std::uint64_t roundTripMicros)
    {
        const auto found = _impl->clients.find(client);
        return found != _impl->clients.end() ? _impl->Build(found->second, nowMicros, maxMessageBytes, observer, roundTripMicros)
                                             : std::vector<std::vector<std::uint8_t>>{};
    }

    bool ServerEntityReplicator::OnAck(const ClientId client, const StateAckMessage &ack)
    {
        const auto found = _impl->clients.find(client);
        if (found == _impl->clients.end())
        {
            return true;
        }
        Client &state = found->second;
        if (ack.latest == 0 || ack.latest >= state.nextSequence)
        {
            ++_stats.acksInvalid;
            return false;
        }
        // A client applies messages in the order they were sent or not at all, so one that is older than the newest it has and
        // that it does not name is lost
        while (!state.records.empty() && state.records.front().sequence <= ack.latest)
        {
            const Record record = std::move(state.records.front());
            state.records.pop_front();
            const std::uint32_t age = ack.latest - record.sequence;
            _impl->Settle(state, record, age == 0 || (age <= 32 && (ack.bits >> (age - 1) & 1u) != 0));
        }
        return true;
    }

    ECS::Entity ServerEntityReplicator::Find(const std::uint32_t number) const
    {
        const auto found = _impl->byNumber.find(number);
        return found != _impl->byNumber.end() ? _impl->slots[found->second].entity : ECS::Entity{};
    }

    std::size_t ServerEntityReplicator::EntityCount() const { return _impl->byNumber.size(); }

    std::size_t ServerEntityReplicator::KnownTo(const ClientId client) const
    {
        const auto found = _impl->clients.find(client);
        return found != _impl->clients.end()
                   ? static_cast<std::size_t>(std::ranges::count_if(found->second.known, [](const Known &known) { return known.known; }))
                   : 0;
    }

    std::expected<StateAckMessage, DecodeError> DecodeEntityAck(const std::span<const std::uint8_t> bytes)
    {
        N2Net::ByteReader reader(bytes);
        if (bytes.empty())
        {
            return std::unexpected(DecodeError::Empty);
        }
        if (reader.U8() != kEntityAckType)
        {
            return std::unexpected(DecodeError::UnknownType);
        }
        StateAckMessage ack;
        ack.latest = reader.U32();
        ack.bits = reader.U32();
        if (reader.Failed())
        {
            return std::unexpected(DecodeError::Truncated);
        }
        if (reader.Remaining() != 0)
        {
            return std::unexpected(DecodeError::TrailingBytes);
        }
        if (ack.latest == 0)
        {
            return std::unexpected(DecodeError::BadValue);
        }
        return ack;
    }
}
