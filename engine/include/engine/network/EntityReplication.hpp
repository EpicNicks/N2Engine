#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <math/Vector3.hpp>

#include "engine/ecs/EntityTypes.hpp"
#include "engine/network/NetworkId.hpp"
#include "engine/network/NetworkInterpolation.hpp"
#include "engine/network/NetworkProtocol.hpp"

namespace N2Engine::ECS
{
    class Entities;
}

namespace N2Engine::Network
{
    // Entities with a Networked component, sent from the server of an authoritative session to its clients (issue #563,
    // docs/netcode.html#entities). An entity comes, changes and goes in the same unreliable messages, and the server keeps
    // for each client what that one still has to be told: a message that was lost makes it say those things again, with the
    // values of that later moment.

    /// Reliable, server to client: a component type of the game's that entities are sent with (EntityWire::DecodeType)
    inline constexpr std::uint8_t kEntityTypeType = 0x21;
    /// Unreliable, server to client: u8 type, u32 sequence (not 0), u32 server tick, u16 entry count (not 0), then the entries
    inline constexpr std::uint8_t kEntityUpdateType = 0x15;
    /// Unreliable, client to server: as StateAck, about the sequences of 0x15
    inline constexpr std::uint8_t kEntityAckType = 0x88;
    inline constexpr std::size_t kEntityUpdateHeaderBytes = 11;

    /// Component types in a session, the engine's eight included
    inline constexpr std::size_t kMaxEntityTypes = 32;
    inline constexpr std::size_t kMaxEntityTypeName = 64;
    inline constexpr std::size_t kMaxEntityTypeFields = 64;
    /// The most one component, and all that are sent of one entity, may take on the wire
    inline constexpr std::size_t kMaxEntityTypeBytes = 512;
    inline constexpr std::size_t kMaxEntityBytes = 900;
    /// Entities a server sends, and a client takes
    inline constexpr std::size_t kMaxNetworkedEntities = 65536;
    inline constexpr std::uint32_t kMaxEntityNumber = 0x7FFFFFFFu;
    /// Positions are whole multiples of this
    inline constexpr float kEntityPlaceStep = 0.005f;

    struct EntityReplicationOptions
    {
        /// Clamped to 64 to kMaxStateUpdateBytes
        std::size_t maxMessageBytes = kMaxStateUpdateBytes;
        /// For one client in one send tick. What did not fit goes in a later one, what waited longest first.
        std::uint32_t maxMessagesPerTick = 4;
        /// A message is given up on after this long; an acknowledgement that comes later means nothing
        std::uint64_t recordTimeoutMicros = 2'000'000;
        std::size_t maxEntities = kMaxNetworkedEntities;
    };

    struct ServerEntityStats
    {
        std::uint64_t messagesSent = 0;
        std::uint64_t bytesSent = 0;
        std::uint64_t updatesSent = 0;
        /// Entities sent with all that they have: new to a client, or with other components than before
        std::uint64_t wholeSent = 0;
        std::uint64_t gonesSent = 0;
        /// How often one had something to tell a client and did not fit
        std::uint64_t deferred = 0;
        std::uint64_t messagesAcked = 0;
        std::uint64_t messagesLost = 0;
        std::uint64_t acksInvalid = 0;
    };

    /// The server's half. No transport and no clock: NetworkServer runs it.
    class ServerEntityReplicator
    {
    public:
        explicit ServerEntityReplicator(EntityReplicationOptions options = {});
        ~ServerEntityReplicator();

        /// Has a component of the game's sent with every entity that has it. Those that say what an entity looks like and where
        /// it is are sent without this. `step` above 0: its numbers go as whole multiples of that, which are shorter. The error
        /// says why it cannot be. A type that is not there yet is sent from when it is.
        std::expected<void, std::string> Send(std::string_view component, float step = 0.0f);

        void AddClient(ClientId client);
        void RemoveClient(ClientId client);

        /// Looks at the entities as they are now, null for none. Once per send tick, before BuildForClient. It writes
        /// Networked::id, and gives a Networked to those whose Parent has one.
        void BeginTick(ECS::Entities *store, std::uint32_t serverTick);
        /// The 0x21 messages that no client has been sent. TypeMessages: all of them, for one that joins.
        [[nodiscard]] std::vector<std::vector<std::uint8_t>> TakeNewTypeMessages();
        [[nodiscard]] std::vector<std::vector<std::uint8_t>> TypeMessages() const;
        /// The 0x15 messages for the client. `observer`: where it is, for the entities with a radius; none: it sees none of those.
        /// `roundTripMicros`: to it and back, 0 when that is not known; after somewhat longer, what was not confirmed goes again.
        [[nodiscard]] std::vector<std::vector<std::uint8_t>> BuildForClient(ClientId client, std::uint64_t nowMicros,
                                                                            std::size_t maxMessageBytes,
                                                                            std::optional<Math::Vector3> observer,
                                                                            std::uint64_t roundTripMicros = 0);
        /// False for a sequence that was never sent
        bool OnAck(ClientId client, const StateAckMessage &ack);

        /// The entity with that Networked::id at the last BeginTick, or none
        [[nodiscard]] ECS::Entity Find(std::uint32_t number) const;
        /// How many were looked at in the last BeginTick
        [[nodiscard]] std::size_t EntityCount() const;
        /// How many the client has been sent and not been told to remove
        [[nodiscard]] std::size_t KnownTo(ClientId client) const;
        [[nodiscard]] const ServerEntityStats &Stats() const noexcept { return _stats; }

    private:
        struct Impl;
        ServerEntityStats _stats;
        std::unique_ptr<Impl> _impl;
    };

    struct ClientEntityStats
    {
        std::uint64_t messagesApplied = 0;
        /// They name a component type whose 0x21 message is not here yet, or an entity it does not have. The server sends again.
        std::uint64_t messagesUnready = 0;
        std::uint64_t created = 0;
        std::uint64_t removed = 0;
        /// Entities with a Networked that this client made itself
        std::uint64_t foreignRemoved = 0;
    };

    /// The client's half: makes, changes and destroys the entities the server says, and shows them moving smoothly.
    class ClientEntityReplicator
    {
    public:
        explicit ClientEntityReplicator(InterpolationOptions options = {});
        ~ClientEntityReplicator();

        /// A 0x21 message. False when it is none.
        [[nodiscard]] bool OnType(std::span<const std::uint8_t> message);
        /// A 0x15 message. False when it is malformed; nothing of it is done then.
        [[nodiscard]] bool OnUpdate(ECS::Entities &store, std::span<const std::uint8_t> message);
        /// The server's tick in any message that has it: how far what it says goes
        void NoteTick(std::uint32_t tick);

        [[nodiscard]] bool AckPending() const noexcept { return _ackPending; }
        /// The 0x88 message to send now
        [[nodiscard]] std::vector<std::uint8_t> TakeAck();

        /// Puts them where they were at that tick of the server, `tickRate` to the second. Without a tick, where they were last.
        void Show(ECS::Entities &store, std::optional<double> renderTick, double tickRate);
        /// Removes entities with a Networked that are not the server's
        void RemoveForeign(ECS::Entities &store);

        [[nodiscard]] ECS::Entity Find(std::uint32_t number) const;
        [[nodiscard]] std::size_t EntityCount() const;
        [[nodiscard]] const ClientEntityStats &Stats() const noexcept { return _stats; }

    private:
        struct Impl;
        ClientEntityStats _stats;
        bool _ackPending = false;
        std::unique_ptr<Impl> _impl;
    };

    [[nodiscard]] std::expected<StateAckMessage, DecodeError> DecodeEntityAck(std::span<const std::uint8_t> bytes);
}
