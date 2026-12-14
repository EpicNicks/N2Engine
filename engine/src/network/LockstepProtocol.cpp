#include "engine/network/LockstepProtocol.hpp"

#include <algorithm>
#include <array>
#include <format>

#include "engine/network/n2net/BisectProtocol.hpp"
#include "engine/network/n2net/ByteIO.hpp"
#include "engine/network/n2net/Lockstep.hpp"
#include "engine/plugins/PluginRegistry.hpp"
#include "engine/plugins/PluginState.hpp"

namespace N2Engine::Network
{
    namespace
    {
        void PutU64(std::vector<std::uint8_t> &out, const std::uint64_t value)
        {
            for (int shift = 0; shift < 64; shift += 8)
            {
                out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFu));
            }
        }

        void PutU16(std::vector<std::uint8_t> &out, const std::uint16_t value)
        {
            out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
            out.push_back(static_cast<std::uint8_t>(value >> 8));
        }

        void PutU32(std::vector<std::uint8_t> &out, const std::uint32_t value)
        {
            for (int shift = 0; shift < 32; shift += 8)
            {
                out.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFu));
            }
        }

        std::uint64_t ReadU64(N2Net::ByteReader &reader) noexcept
        {
            const std::uint64_t low = reader.U32();
            const std::uint64_t high = reader.U32();
            return low | (high << 32);
        }

        bool Starts(const std::span<const std::uint8_t> bytes, const RelayMessage type) noexcept
        {
            return !bytes.empty() && bytes[0] == static_cast<std::uint8_t>(type);
        }

        static_assert(kMaxHandshakePlugins == Plugins::PluginRegistry::MaxStatePlugins);
        static_assert(kMaxHandshakePluginName == Plugins::PluginRegistry::MaxNameLength);
        static_assert(kMaxHandshakePluginVersion == Plugins::PluginRegistry::MaxVersionLength);

        /// The characters of a plugin name (PluginRegistry::IsPluginName less its reserved names, which only matter for
        /// a library's file)
        bool IsWirePluginName(const std::string_view name) noexcept
        {
            return !name.empty() && name.size() <= kMaxHandshakePluginName &&
                   std::ranges::all_of(name,
                                       [](const char c)
                                       {
                                           return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                                  (c >= '0' && c <= '9') || c == '_' || c == '-';
                                       });
        }

        /// Printable ASCII of at most kMaxHandshakePluginVersion characters (empty included)
        bool IsWirePluginVersion(const std::string_view version) noexcept
        {
            return version.size() <= kMaxHandshakePluginVersion &&
                   std::ranges::all_of(version, [](const char c) { return c >= ' ' && c <= '~'; });
        }

        void PutText(std::vector<std::uint8_t> &out, const std::string_view text)
        {
            out.push_back(static_cast<std::uint8_t>(text.size()));
            out.insert(out.end(), text.begin(), text.end());
        }

        /// `length` bytes as text; nullopt (and the reader failed) when fewer remain or the reader had failed
        std::optional<std::string> ReadText(N2Net::ByteReader &reader, const std::uint8_t length)
        {
            const std::span<const std::uint8_t> bytes = reader.Bytes(length);
            if (reader.Failed())
            {
                return std::nullopt;
            }
            return std::string(bytes.begin(), bytes.end());
        }

        /// The length byte of a Refuse's version that says the side has no such plugin
        constexpr std::uint8_t kNoPlugin = 0xFF;
        static_assert(kMaxHandshakePluginVersion < kNoPlugin);

        void PutOptionalVersion(std::vector<std::uint8_t> &out, const std::optional<std::string> &version)
        {
            if (version)
            {
                PutText(out, *version);
            }
            else
            {
                out.push_back(kNoPlugin);
            }
        }

        /// A Join or a Spectate (the same body under its own type byte)
        std::vector<std::uint8_t> EncodeJoinAs(const RelayMessage type, const JoinMessage &message)
        {
            if (!IsHandshakePluginList(message.statePlugins))
            {
                return {};
            }
            std::vector<std::uint8_t> out;
            out.push_back(static_cast<std::uint8_t>(type));
            PutU16(out, message.version);
            out.push_back(message.payloadBytes);
            PutU64(out, message.layoutHash);
            out.push_back(static_cast<std::uint8_t>(message.statePlugins.size()));
            for (const PluginVersion &plugin : message.statePlugins)
            {
                PutText(out, plugin.name);
                PutText(out, plugin.version);
            }
            return out;
        }

        std::optional<JoinMessage> DecodeJoinAs(const RelayMessage type, const std::span<const std::uint8_t> bytes)
        {
            if (!Starts(bytes, type) || bytes.size() > kMaxJoinBytes)
            {
                return std::nullopt;
            }
            N2Net::ByteReader reader(bytes.subspan(1));
            JoinMessage message;
            message.version = reader.U16();
            message.payloadBytes = reader.U8();
            message.layoutHash = ReadU64(reader);
            const std::uint8_t count = reader.U8();
            if (reader.Failed() || message.payloadBytes > N2Net::kMaxLockstepInputBytes || count > kMaxHandshakePlugins)
            {
                return std::nullopt;
            }
            for (std::uint8_t i = 0; i < count; ++i)
            {
                auto name = ReadText(reader, reader.U8());
                if (!name)
                {
                    return std::nullopt;
                }
                auto version = ReadText(reader, reader.U8());
                if (!version)
                {
                    return std::nullopt;
                }
                message.statePlugins.push_back(PluginVersion{std::move(*name), std::move(*version)});
            }
            if (reader.Remaining() != 0 || !IsHandshakePluginList(message.statePlugins))
            {
                return std::nullopt;
            }
            return message;
        }
    }

    bool IsHandshakePluginList(const std::span<const PluginVersion> plugins) noexcept
    {
        if (plugins.size() > kMaxHandshakePlugins)
        {
            return false;
        }
        for (std::size_t i = 0; i < plugins.size(); ++i)
        {
            if (!IsWirePluginName(plugins[i].name) || !IsWirePluginVersion(plugins[i].version) ||
                (i > 0 && !(plugins[i - 1].name < plugins[i].name)))
            {
                return false;
            }
        }
        return true;
    }

    std::optional<PluginMismatch> FindPluginMismatch(const std::span<const PluginVersion> session,
                                                     const std::span<const PluginVersion> joiner)
    {
        std::size_t a = 0;
        std::size_t b = 0;
        while (a < session.size() || b < joiner.size())
        {
            if (b == joiner.size() || (a < session.size() && session[a].name < joiner[b].name))
            {
                return PluginMismatch{session[a].name, session[a].version, std::nullopt};
            }
            if (a == session.size() || joiner[b].name < session[a].name)
            {
                return PluginMismatch{joiner[b].name, std::nullopt, joiner[b].version};
            }
            if (session[a].version != joiner[b].version)
            {
                return PluginMismatch{session[a].name, session[a].version, joiner[b].version};
            }
            ++a;
            ++b;
        }
        return std::nullopt;
    }

    std::string Describe(const PluginMismatch &mismatch)
    {
        const auto side = [](const std::optional<std::string> &version)
        { return version ? std::format("version \"{}\"", *version) : std::string("not loaded with state callbacks"); };
        return std::format("the stateful plugin '{}' is {} in the session and {} on the joining peer", mismatch.name,
                           side(mismatch.sessionVersion), side(mismatch.joinerVersion));
    }

    std::string FixSteps(const PluginMismatch &mismatch)
    {
        std::string steps;
        if (!mismatch.joinerVersion)
        {
            steps = std::format("install plugin '{}' version \"{}\" on this peer (list it in the project's plugins "
                                "and check that it loads and registers state callbacks)",
                                mismatch.name, mismatch.sessionVersion.value_or(""));
        }
        else if (!mismatch.sessionVersion)
        {
            steps = std::format("remove plugin '{}' from this peer (or build it without state callbacks), or have the "
                                "players run it too",
                                mismatch.name);
        }
        else
        {
            steps = std::format("change plugin '{}' on this peer from version \"{}\" to the session's \"{}\" (the "
                                "version its library reports)",
                                mismatch.name, *mismatch.joinerVersion, *mismatch.sessionVersion);
        }
        return std::format("To fix: {}, then restart this peer and join again. Every peer of a session must run the same "
                           "plugins with state callbacks, at the same versions.",
                           steps);
    }

    std::vector<PluginVersion> ToPluginVersions(const std::span<const Plugins::Plugin *const> plugins)
    {
        std::vector<PluginVersion> out;
        for (const Plugins::Plugin *const plugin : Plugins::HandshakePlugins(plugins))
        {
            out.push_back(PluginVersion{plugin->name, plugin->version});
        }
        return out;
    }

    std::string_view ToString(const RefuseReason reason) noexcept
    {
        switch (reason)
        {
        case RefuseReason::None:
            return "none";
        case RefuseReason::WrongVersion:
            return "wrong-version";
        case RefuseReason::LayoutMismatch:
            return "layout-mismatch";
        case RefuseReason::SessionFull:
            return "session-full";
        case RefuseReason::SessionRunning:
            return "session-running";
        case RefuseReason::Protocol:
            return "protocol";
        case RefuseReason::NoSnapshot:
            return "no-snapshot";
        case RefuseReason::NotAllowed:
            return "not-allowed";
        case RefuseReason::NotReady:
            return "not-ready";
        case RefuseReason::PluginMismatch:
            return "plugin-mismatch";
        }
        return "unknown";
    }

    std::string_view ToString(const DropReason reason) noexcept
    {
        switch (reason)
        {
        case DropReason::Stalled:
            return "stalled";
        case DropReason::Left:
            return "left";
        case DropReason::Violation:
            return "violation";
        }
        return "unknown";
    }

    std::string_view ToString(const StopReason reason) noexcept
    {
        switch (reason)
        {
        case StopReason::Desync:
            return "desync";
        case StopReason::Stalled:
            return "stalled";
        case StopReason::PeerLeft:
            return "peer-left";
        case StopReason::Shutdown:
            return "shutdown";
        case StopReason::Empty:
            return "empty";
        }
        return "unknown";
    }

    std::vector<std::uint8_t> Encode(const JoinMessage &message)
    {
        return EncodeJoinAs(RelayMessage::Join, message);
    }

    std::vector<std::uint8_t> EncodeSpectate(const JoinMessage &message)
    {
        return EncodeJoinAs(RelayMessage::Spectate, message);
    }

    std::vector<std::uint8_t> EncodeSnapshotRequest(const std::uint32_t requestId)
    {
        std::vector<std::uint8_t> out;
        out.push_back(static_cast<std::uint8_t>(RelayMessage::SnapshotRequest));
        PutU32(out, requestId);
        return out;
    }

    std::vector<std::uint8_t> Encode(const RelayMessage type, const SnapshotPartMessage &message)
    {
        if ((type != RelayMessage::SnapshotData && type != RelayMessage::SnapshotPart) || message.data.empty() ||
            message.data.size() > kMaxSnapshotPartBytes || message.offset > message.totalBytes ||
            message.data.size() > message.totalBytes - message.offset)
        {
            return {};
        }
        std::vector<std::uint8_t> out;
        out.reserve(17 + message.data.size());
        out.push_back(static_cast<std::uint8_t>(type));
        PutU32(out, message.requestId);
        PutU32(out, message.tick);
        PutU32(out, message.totalBytes);
        PutU32(out, message.offset);
        out.insert(out.end(), message.data.begin(), message.data.end());
        return out;
    }

    std::vector<std::uint8_t> Encode(const WelcomeMessage &message)
    {
        std::vector<std::uint8_t> out;
        out.push_back(static_cast<std::uint8_t>(RelayMessage::Welcome));
        PutU16(out, message.version);
        out.push_back(message.slot);
        out.push_back(message.slotCount);
        out.push_back(message.inputDelay);
        PutU16(out, message.tickRate);
        PutU16(out, message.hashInterval);
        out.push_back(message.dropFill);
        out.push_back(message.payloadBytes);
        PutU64(out, message.layoutHash);
        out.insert(out.end(), message.neutral.begin(), message.neutral.end());
        return out;
    }

    std::vector<std::uint8_t> Encode(const DropSlotMessage &message)
    {
        std::vector<std::uint8_t> out;
        out.push_back(static_cast<std::uint8_t>(RelayMessage::DropSlot));
        out.push_back(message.slot);
        PutU32(out, message.fromTick);
        out.push_back(static_cast<std::uint8_t>(message.reason));
        return out;
    }

    std::vector<std::uint8_t> Encode(const StopMessage &message)
    {
        std::vector<std::uint8_t> out;
        out.push_back(static_cast<std::uint8_t>(RelayMessage::Stop));
        out.push_back(static_cast<std::uint8_t>(message.reason));
        PutU32(out, message.tick);
        out.push_back(message.slotA);
        out.push_back(message.slotB);
        PutU64(out, message.rootA);
        PutU64(out, message.rootB);
        return out;
    }

    std::vector<std::uint8_t> EncodeStart()
    {
        return {static_cast<std::uint8_t>(RelayMessage::Start)};
    }

    std::vector<std::uint8_t> EncodeRefuse(const RefuseReason reason)
    {
        return {static_cast<std::uint8_t>(RelayMessage::Refuse), static_cast<std::uint8_t>(reason)};
    }

    std::vector<std::uint8_t> Encode(const RefuseMessage &message)
    {
        if ((message.reason == RefuseReason::PluginMismatch) != message.plugin.has_value())
        {
            return {};
        }
        std::vector<std::uint8_t> out = EncodeRefuse(message.reason);
        if (message.plugin)
        {
            const PluginMismatch &plugin = *message.plugin;
            if (!IsWirePluginName(plugin.name) || (!plugin.sessionVersion && !plugin.joinerVersion) ||
                (plugin.sessionVersion && !IsWirePluginVersion(*plugin.sessionVersion)) ||
                (plugin.joinerVersion && !IsWirePluginVersion(*plugin.joinerVersion)))
            {
                return {};
            }
            PutText(out, plugin.name);
            PutOptionalVersion(out, plugin.sessionVersion);
            PutOptionalVersion(out, plugin.joinerVersion);
        }
        return out;
    }

    std::vector<std::uint8_t> EncodePause(const bool paused)
    {
        return {static_cast<std::uint8_t>(RelayMessage::Pause), static_cast<std::uint8_t>(paused ? 1 : 0)};
    }

    std::vector<std::uint8_t> EncodePromote(const std::uint8_t slot)
    {
        return {static_cast<std::uint8_t>(RelayMessage::Promote), slot};
    }

    std::vector<std::uint8_t> Encode(const SlotRejoinMessage &message)
    {
        std::vector<std::uint8_t> out;
        out.push_back(static_cast<std::uint8_t>(RelayMessage::SlotRejoin));
        out.push_back(message.slot);
        PutU32(out, message.fromTick);
        return out;
    }

    std::vector<std::uint8_t> Encode(const PromotedMessage &message)
    {
        std::vector<std::uint8_t> out;
        out.push_back(static_cast<std::uint8_t>(RelayMessage::Promoted));
        out.push_back(message.slot);
        PutU32(out, message.fromTick);
        out.push_back(message.droppedMask);
        for (std::uint32_t slot = 0; slot < kMaxRelaySlots; ++slot)
        {
            if ((message.droppedMask & (1u << slot)) != 0)
            {
                PutU32(out, message.dropTicks[slot]);
            }
        }
        return out;
    }

    std::vector<std::uint8_t> EncodePromotionRefused(const RefuseReason reason)
    {
        return {static_cast<std::uint8_t>(RelayMessage::PromotionRefused), static_cast<std::uint8_t>(reason)};
    }

    std::vector<std::uint8_t> EncodeForward(const RelayMessage type, const std::uint8_t slot,
                                            const std::span<const std::uint8_t> inner)
    {
        if (inner.empty() || inner.size() + 2 > kLockstepMaxMessageBytes)
        {
            return {};
        }
        std::vector<std::uint8_t> out;
        out.reserve(inner.size() + 2);
        out.push_back(static_cast<std::uint8_t>(type));
        out.push_back(slot);
        out.insert(out.end(), inner.begin(), inner.end());
        return out;
    }

    std::optional<JoinMessage> DecodeJoin(const std::span<const std::uint8_t> bytes)
    {
        return DecodeJoinAs(RelayMessage::Join, bytes);
    }

    std::optional<JoinMessage> DecodeSpectate(const std::span<const std::uint8_t> bytes)
    {
        return DecodeJoinAs(RelayMessage::Spectate, bytes);
    }

    std::optional<std::uint32_t> DecodeSnapshotRequest(const std::span<const std::uint8_t> bytes) noexcept
    {
        if (!Starts(bytes, RelayMessage::SnapshotRequest))
        {
            return std::nullopt;
        }
        N2Net::ByteReader reader(bytes.subspan(1));
        const std::uint32_t id = reader.U32();
        if (reader.Failed() || reader.Remaining() != 0)
        {
            return std::nullopt;
        }
        return id;
    }

    std::optional<SnapshotPartMessage> DecodeSnapshotPart(const RelayMessage type,
                                                          const std::span<const std::uint8_t> bytes) noexcept
    {
        if ((type != RelayMessage::SnapshotData && type != RelayMessage::SnapshotPart) || !Starts(bytes, type) ||
            bytes.size() < 18 || bytes.size() > 17 + kMaxSnapshotPartBytes)
        {
            return std::nullopt;
        }
        N2Net::ByteReader reader(bytes.subspan(1, 16));
        SnapshotPartMessage message;
        message.requestId = reader.U32();
        message.tick = reader.U32();
        message.totalBytes = reader.U32();
        message.offset = reader.U32();
        message.data = bytes.subspan(17);
        if (reader.Failed() || message.offset > message.totalBytes ||
            message.data.size() > message.totalBytes - message.offset)
        {
            return std::nullopt;
        }
        return message;
    }

    std::optional<WelcomeMessage> DecodeWelcome(const std::span<const std::uint8_t> bytes)
    {
        if (!Starts(bytes, RelayMessage::Welcome))
        {
            return std::nullopt;
        }
        N2Net::ByteReader reader(bytes.subspan(1));
        WelcomeMessage message;
        message.version = reader.U16();
        message.slot = reader.U8();
        message.slotCount = reader.U8();
        message.inputDelay = reader.U8();
        message.tickRate = reader.U16();
        message.hashInterval = reader.U16();
        message.dropFill = reader.U8();
        message.payloadBytes = reader.U8();
        message.layoutHash = ReadU64(reader);
        if (reader.Failed() || message.payloadBytes > N2Net::kMaxLockstepInputBytes ||
            reader.Remaining() != message.payloadBytes)
        {
            return std::nullopt;
        }
        const auto neutral = reader.Bytes(message.payloadBytes);
        message.neutral.assign(neutral.begin(), neutral.end());
        if (message.slotCount < 1 || message.slotCount > kMaxRelaySlots ||
            (message.slot >= message.slotCount && message.slot != kSpectatorSlot) ||
            message.inputDelay > N2Net::kMaxInputDelay || message.dropFill > 1 || message.tickRate == 0 ||
            message.hashInterval == 0)
        {
            return std::nullopt;
        }
        return message;
    }

    std::optional<DropSlotMessage> DecodeDropSlot(const std::span<const std::uint8_t> bytes) noexcept
    {
        if (!Starts(bytes, RelayMessage::DropSlot))
        {
            return std::nullopt;
        }
        N2Net::ByteReader reader(bytes.subspan(1));
        DropSlotMessage message;
        message.slot = reader.U8();
        message.fromTick = reader.U32();
        const std::uint8_t reason = reader.U8();
        if (reader.Failed() || reader.Remaining() != 0 || message.slot >= kMaxRelaySlots || reason < 1 || reason > 3)
        {
            return std::nullopt;
        }
        message.reason = static_cast<DropReason>(reason);
        return message;
    }

    std::optional<StopMessage> DecodeStop(const std::span<const std::uint8_t> bytes) noexcept
    {
        if (!Starts(bytes, RelayMessage::Stop))
        {
            return std::nullopt;
        }
        N2Net::ByteReader reader(bytes.subspan(1));
        StopMessage message;
        const std::uint8_t reason = reader.U8();
        message.tick = reader.U32();
        message.slotA = reader.U8();
        message.slotB = reader.U8();
        message.rootA = ReadU64(reader);
        message.rootB = ReadU64(reader);
        if (reader.Failed() || reader.Remaining() != 0 || reason < 1 || reason > 5 || message.slotA >= kMaxRelaySlots ||
            message.slotB >= kMaxRelaySlots)
        {
            return std::nullopt;
        }
        message.reason = static_cast<StopReason>(reason);
        return message;
    }

    std::optional<RefuseReason> DecodeRefuse(const std::span<const std::uint8_t> bytes)
    {
        const auto message = DecodeRefuseMessage(bytes);
        return message ? std::optional<RefuseReason>(message->reason) : std::nullopt;
    }

    std::optional<RefuseMessage> DecodeRefuseMessage(const std::span<const std::uint8_t> bytes)
    {
        if (!Starts(bytes, RelayMessage::Refuse) || bytes.size() < 2 || bytes[1] < 1 ||
            bytes[1] > static_cast<std::uint8_t>(RefuseReason::PluginMismatch))
        {
            return std::nullopt;
        }
        RefuseMessage message;
        message.reason = static_cast<RefuseReason>(bytes[1]);
        if (message.reason != RefuseReason::PluginMismatch)
        {
            if (bytes.size() != 2)
            {
                return std::nullopt;
            }
            return message;
        }
        N2Net::ByteReader reader(bytes.subspan(2));
        PluginMismatch plugin;
        auto name = ReadText(reader, reader.U8());
        if (!name || !IsWirePluginName(*name))
        {
            return std::nullopt;
        }
        plugin.name = std::move(*name);
        for (std::optional<std::string> *const version : {&plugin.sessionVersion, &plugin.joinerVersion})
        {
            const std::uint8_t length = reader.U8();
            if (reader.Failed())
            {
                return std::nullopt;
            }
            if (length == kNoPlugin)
            {
                continue;
            }
            auto text = ReadText(reader, length);
            if (!text || !IsWirePluginVersion(*text))
            {
                return std::nullopt;
            }
            *version = std::move(*text);
        }
        if (reader.Remaining() != 0 || (!plugin.sessionVersion && !plugin.joinerVersion))
        {
            return std::nullopt;
        }
        message.plugin = std::move(plugin);
        return message;
    }

    std::optional<std::uint8_t> DecodePromote(const std::span<const std::uint8_t> bytes) noexcept
    {
        if (!Starts(bytes, RelayMessage::Promote) || bytes.size() != 2 ||
            (bytes[1] >= kMaxRelaySlots && bytes[1] != kSpectatorSlot))
        {
            return std::nullopt;
        }
        return bytes[1];
    }

    std::optional<SlotRejoinMessage> DecodeSlotRejoin(const std::span<const std::uint8_t> bytes) noexcept
    {
        if (!Starts(bytes, RelayMessage::SlotRejoin))
        {
            return std::nullopt;
        }
        N2Net::ByteReader reader(bytes.subspan(1));
        SlotRejoinMessage message;
        message.slot = reader.U8();
        message.fromTick = reader.U32();
        if (reader.Failed() || reader.Remaining() != 0 || message.slot >= kMaxRelaySlots)
        {
            return std::nullopt;
        }
        return message;
    }

    std::optional<PromotedMessage> DecodePromoted(const std::span<const std::uint8_t> bytes) noexcept
    {
        if (!Starts(bytes, RelayMessage::Promoted))
        {
            return std::nullopt;
        }
        N2Net::ByteReader reader(bytes.subspan(1));
        PromotedMessage message;
        message.slot = reader.U8();
        message.fromTick = reader.U32();
        message.droppedMask = reader.U8();
        if (reader.Failed() || message.slot >= kMaxRelaySlots || (message.droppedMask >> kMaxRelaySlots) != 0 ||
            (message.droppedMask & (1u << message.slot)) != 0)
        {
            return std::nullopt;
        }
        for (std::uint32_t slot = 0; slot < kMaxRelaySlots; ++slot)
        {
            if ((message.droppedMask & (1u << slot)) != 0)
            {
                message.dropTicks[slot] = reader.U32();
            }
        }
        if (reader.Failed() || reader.Remaining() != 0)
        {
            return std::nullopt;
        }
        return message;
    }

    std::optional<RefuseReason> DecodePromotionRefused(const std::span<const std::uint8_t> bytes) noexcept
    {
        if (!Starts(bytes, RelayMessage::PromotionRefused) || bytes.size() != 2 || bytes[1] < 1 || bytes[1] > 8)
        {
            return std::nullopt;
        }
        return static_cast<RefuseReason>(bytes[1]);
    }

    std::optional<bool> DecodePause(const std::span<const std::uint8_t> bytes) noexcept
    {
        if (!Starts(bytes, RelayMessage::Pause) || bytes.size() != 2 || bytes[1] > 1)
        {
            return std::nullopt;
        }
        return bytes[1] == 1;
    }

    std::optional<ForwardedMessage> DecodeForward(const RelayMessage type, const std::span<const std::uint8_t> bytes) noexcept
    {
        if (!Starts(bytes, type) || bytes.size() < 3 || bytes.size() > 2 + N2Net::kMaxBisectReplySize ||
            bytes[1] >= kMaxRelaySlots)
        {
            return std::nullopt;
        }
        const std::span<const std::uint8_t> inner = bytes.subspan(2);
        const std::uint8_t kind = N2Net::PeekMessageKind(inner);
        if (kind != N2Net::kBisectRequestKind && kind != N2Net::kBisectReplyKind)
        {
            return std::nullopt;
        }
        return ForwardedMessage{bytes[1], inner};
    }

    N2Net::ConnectionConfig MakeLockstepConnectionConfig(const std::uint32_t protocolId, const N2Net::ITransport &transport)
    {
        N2Net::ConnectionConfig config;
        config.protocolId = protocolId;
        config.connectionId = kLockstepConnectionId;
        config.reliableStream = transport.IsReliableStream();
        config.maxPacketSize = static_cast<std::uint32_t>(std::min(transport.MaxPacketSize(), N2Net::kMaxPacketSize));
        config.maxMessageSize = static_cast<std::uint32_t>(kLockstepMaxMessageBytes);
        return config;
    }
}
