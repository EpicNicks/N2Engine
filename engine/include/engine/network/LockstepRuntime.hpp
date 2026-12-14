#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "engine/SimulationClock.hpp"
#include "engine/network/InputLayout.hpp"
#include "engine/network/LockstepProtocol.hpp"
#include "engine/network/RollbackSession.hpp"
#include "engine/network/n2net/BisectProtocol.hpp"
#include "engine/network/n2net/Connection.hpp"
#include "engine/network/n2net/HashTree.hpp"
#include "engine/network/n2net/Lockstep.hpp"
#include "engine/network/n2net/Transport.hpp"
#include "engine/replay/LockstepReplay.hpp"
#include "engine/replay/ReplayLog.hpp"

namespace N2Engine::Network
{
    /// The input layout of a JSON list of controls: [{"name": "move", "kind": "vector2", "bits": 8, "range": 1,
    /// "signed": true}, {"name": "jump", "kind": "button"}], the fields of Network.DeclareInputLayout. The error names the
    /// first thing wrong. Used by N2Server's --relay-layout and the test client.
    [[nodiscard]] std::expected<InputLayout, std::string> ParseInputLayoutJson(std::string_view text);

    enum class LockstepState : std::uint8_t
    {
        /// No relay peer yet (over the secure layer: the handshake is running)
        Connecting,
        /// Linked; the join is sent and the welcome is awaited
        Joining,
        /// Seated in a slot; waiting for the other players
        Lobby,
        /// Every slot joined: the simulation runs confirmed ticks
        Running,
        /// The relay ended the session (a desync, a stall, a leaver, a shutdown) and this client has finished with it:
        /// the report is written, the connection left. See StopInfo().
        Stopped,
        /// The relay refused the join; see Refusal()
        Refused,
        /// The relay went away, broke the protocol, or did not answer; see Error()
        Failed,
    };

    [[nodiscard]] std::string_view ToString(LockstepState state) noexcept;

    /// What the runtime tells its host
    struct LockstepEvent
    {
        enum class Type : std::uint8_t
        {
            Welcomed,
            Started,
            /// A slot was dropped from `tick` on (every peer applies it at that tick)
            SlotDropped,
            /// The relay stopped the session; `text` is the reason
            Stopped,
            /// The desync report was written to `text`
            ReportWritten,
            Refused,
            Failed,
            /// A player sent a spectator's snapshot whole; `tick` is its tick
            SnapshotSent,
            /// A dropped slot is live again from `tick` (SlotRejoin: a spectator was promoted into it)
            SlotRejoined,
            /// This spectator now plays `slot`; its own input runs from `tick`
            Promoted,
            /// The relay refused this spectator's promotion; `text` is why. It stays a spectator.
            PromotionRefused,
        };

        Type type = Type::Welcomed;
        std::uint32_t slot = 0;
        std::uint32_t tick = 0;
        std::string text;
    };

    struct LockstepRuntimeOptions
    {
        std::uint32_t protocolId = 0;
        /// The input layout of the session: the same as the relay's, or the join is refused
        InputLayout layout;
        /// Names this peer in the desync report
        std::string peerName = "peer";
        /// The scene and seed written into the recorded replay (a scene name the golden runner knows makes the log
        /// replayable by RunReplay)
        std::string scene = "lockstep";
        std::uint32_t seed = 0;
        /// Where the n2desync report goes when the relay reports a mismatch; empty: not written. A promoted spectator
        /// also writes the snapshot it started from to reportPath + ".snapshot" (so a spectator with a reportPath keeps
        /// that snapshot's bytes, at most maxSnapshotBytes, for the session).
        std::string reportPath;
        /// A JSON object recorded in the report (engine version, scene hash, registry hash: whatever the host knows)
        std::string determinismFingerprintJson;
        /// No welcome this long after the runtime started: Failed
        std::uint64_t joinTimeoutMicros = 15'000'000;
        /// How often the client's own frames and its ack go to the relay
        std::uint64_t sendIntervalMicros = 4'000;
        /// Checkpoint trees kept for the report and for answering the other peer's bisection
        std::uint32_t historyDepth = 8;
        /// After its bisection a participant keeps answering the other peer's questions this long
        std::uint64_t desyncLingerMicros = 3'000'000;
        N2Net::BisectClientConfig bisect;
        N2Net::BisectResponderConfig responder;
        /// true: the runtime calls SimulationClock::BeginTick for every tick it runs (it then owns Time::GetTick());
        /// false (the default): the host's own loop owns the counter
        bool ownsTickCounter = false;

        /// The local player's values for the input of `tick`, in the layout's order (InputLayout::ValueCount of them): the
        /// same data a B4 InputFrame carries. Called once per tick the local slot needs an input for.
        std::function<std::vector<float>(std::uint32_t tick)> sampleInput;
        /// Runs one confirmed tick: every slot's input, identical on every peer. False ends the session as a failure.
        std::function<bool(const N2Net::TickInputs &inputs, std::uint32_t slotCount)> applyTick;
        /// The state-hash tree after `tick` ticks have run (BuildStateHashTree for a NetworkWorld, or the host's own)
        std::function<std::optional<N2Net::HashTree>(std::uint32_t tick)> buildTree;
        /// A readable name for a leaf the bisection reported (DescribeHashedField); optional
        std::function<std::string(std::uint32_t objectId, std::uint16_t fieldId)> describeField;
        std::function<void(const LockstepEvent &)> observer;
        /// The plugins with state callbacks this peer's snapshots and state hash cover, by name and version (lockstep wire
        /// version 4): sent in the Join or Spectate, so the relay refuses a client whose set is not the session's before a
        /// snapshot goes over (PluginMismatch). Asked once, when the link to the relay is up, and sorted by name. Unset:
        /// none. RollbackRuntime sets it to its RollbackWorld::HandshakePlugins (ToPluginVersions); a host that builds its
        /// own state hash over a RollbackWorld does the same. A list that cannot be sent (over kMaxHandshakePlugins, a
        /// name twice, a name or version no plugin may have) fails the runtime.
        std::function<std::vector<PluginVersion>()> statePlugins;

        // ===== Rollback (netcode C5) =====
        /// 0 (the default): lockstep, a tick runs only on confirmed input. 1 to kMaxRollbackWindow: rollback, a tick runs
        /// on a guess for the inputs that have not arrived, at most this many ticks past the confirmed tick, and a late
        /// input that differs from the guess rolls the world back and resimulates (RollbackSession). The relay is the same
        /// either way and a rollback peer and a lockstep peer can share a session. What network.deterministic.mode selects
        /// (RollbackWindowFor in RollbackRuntime.hpp). A spectator runs every tick confirmed whatever this says; set, it
        /// needs the save and restore hooks too (checked at the welcome), and once promoted it rolls back from its join
        /// tick on.
        std::uint32_t rollbackWindow = 0;
        RollbackEventPolicy eventPolicy = RollbackEventPolicy::Immediate;
        /// Writes the state before `tick` (RollbackWorld::Save). Required for rollback. Also what a player answers a
        /// spectator's snapshot request with: a snapshot of a confirmed tick (without it the request is not answered)
        std::function<bool(std::uint32_t tick, WorldSnapshot &out)> save;
        /// Puts a snapshot back (RollbackWorld::Restore). Required for rollback.
        std::function<std::expected<void, std::string>(const WorldSnapshot &)> restore;
        /// Optional, rollback: every tick before `firstUnconfirmed` is final (RollbackWorld::ReleaseConfirmed)
        std::function<void(std::uint32_t firstUnconfirmed)> confirmed;
        /// Optional, rollback: a resimulation caught up (RollbackWorld::ReleasePool)
        std::function<void()> resimulated;
        /// Optional, rollback: the guess for a slot's input (RollbackHost::predict)
        std::function<N2Net::LockstepInput(std::uint32_t slot, std::uint32_t tick, const N2Net::LockstepInput &last)> predict;

        // ===== Spectating (netcode C6) =====
        /// Join as a spectator (Spectate): no slot, no input, no roots, before or after the start. The simulation starts
        /// from a player's snapshot of a confirmed tick and runs every confirmed tick from it.
        bool spectate = false;
        /// A spectator's start: put the snapshot into the world (RollbackWorld::RestoreForJoin). An error ends the session
        /// as a failure. Without it the spectator runs its ticks from the world as it is.
        std::function<std::expected<void, std::string>(const WorldSnapshot &)> join;
        /// The largest snapshot a spectator takes
        std::uint32_t maxSnapshotBytes = 16u * 1024u * 1024u;

        // ===== Coming back to a dropped slot (lockstep wire version 3) =====
        /// A dropped player comes back: the client joins as a spectator (rejoin implies spectate), starts from a player's
        /// snapshot, and once it runs in step asks the relay for a dropped slot (Promote 255) by itself, again every
        /// rejoinRetryMicros while the answer is a refusal other than NotAllowed, for at most rejoinTimeoutMicros. A relay
        /// that knows identities (LockstepRelayOptions::identify, as N2Server) gives a user its own dropped slot, matched
        /// by the join token's user name, and keeps it for that user for a while; one that does not gives the lowest
        /// dropped slot. The answer is the Promoted event (or the last PromotionRefused).
        bool rejoin = false;
        std::uint64_t rejoinRetryMicros = 250'000;
        std::uint64_t rejoinTimeoutMicros = 60'000'000;
    };

    struct LockstepRuntimeStats
    {
        std::uint64_t ticksRun = 0;
        /// Passes of Update where a tick was due but a slot's input was missing: the simulation waited
        std::uint64_t stalls = 0;
        std::uint64_t bundlesSent = 0;
        std::uint64_t bundlesReceived = 0;
        std::uint64_t bundlesRejected = 0;
        std::uint64_t rootsSent = 0;
        std::uint64_t bisectRequestsServed = 0;
        std::uint64_t framesBehind = 0;
        /// Snapshots sent whole to the relay for a spectator
        std::uint64_t snapshotsSent = 0;
    };

    /// What the relay's Stop said, once the runtime has seen it
    struct LockstepStopInfo
    {
        StopReason reason = StopReason::Empty;
        std::uint32_t tick = 0;
        std::uint32_t slotA = 0;
        std::uint32_t slotB = 0;
        std::uint64_t rootA = 0;
        std::uint64_t rootB = 0;
        /// Desync only: what the bisection found (Kind::None when this peer was not in the pair or had no tree)
        N2Net::Divergence divergence;
        /// Desync only: why the bisection ended in Malformed (None when it did not)
        N2Net::BisectFailure bisectFailure = N2Net::BisectFailure::None;
        bool reportWritten = false;
        std::string reportError;
    };

    /**
     * The client side of the lockstep preset (netcode C3): it joins a LockstepRelay over a transport, and from then on
     * drives the simulation ONLY from confirmed ticks. Each Update:
     *   - pumps the connection to the relay (inputs of the other slots arrive as InputBundles, the relay acknowledges
     *     this client's own frames, DropSlot and Stop arrive on the reliable channel);
     *   - runs the SimulationClock (the A2 network-mode accumulator, SimulationMode::Deterministic) for the ticks that
     *     are due: for each, samples the local input (a B4 InputLayout payload, once per tick, never more than inputDelay
     *     ticks ahead of the simulation), submits it to the LockstepScheduler, and runs a tick only if the scheduler says
     *     every slot's input is known (TryAdvance). When it is not, the tick waits and the accumulator is reset, so a
     *     stall is not caught up in a burst;
     *   - after a tick whose number is a multiple of hashInterval, builds the state-hash tree, keeps it in a
     *     HashTreeHistory and sends its root to the relay;
     *   - records every confirmed tick as an n2replay version 2 row (LockstepRecorder), so the session can be replayed by
     *     the C2 golden runner.
     *
     * The desync flow (N14: stop, never try to continue): when the relay's Stop names a mismatch, the simulation stops at
     * once (no further tick runs), the two peers it names bisect against each other through the relay
     * (NetworkedHashTreePeer over a BisectClient whose messages ride To/From envelopes, and a BisectResponder answers the
     * other's questions), each writes the n2desync report with the input log, keeps answering for desyncLingerMicros, and
     * leaves. Any other peer writes the report without a bisection. Bisect is a synchronous loop (the IHashTreePeer
     * seam), so it runs on a helper thread that is handed control one slice per Update and never runs at the same time as
     * the caller: Update never blocks. The web build has no threads, so there the bisection is skipped and the report is
     * written with divergence none.
     *
     * Rollback mode (rollbackWindow > 0, netcode C5). The same connection, relay, bundles, drop and stop; the scheduler
     * still collects every confirmed input (so DropSlot, the bundles, the acknowledgements and the replay are lockstep's),
     * and a RollbackSession runs the ticks: on the confirmed inputs it has and a guess for the rest, at most rollbackWindow
     * ticks past the confirmed tick (WindowFull waits, like a lockstep stall). A remote input that differs from the guess
     * rolls back to the snapshot before it (save, restore) and resimulates. Desync detection is over CONFIRMED ticks: the
     * tree of checkpoint tick C is built whenever the world reaches C (again after a resimulation) and its root is sent
     * only once every tick before C is confirmed, which is the state a lockstep peer hashes. With ownsTickCounter the
     * counter is set back to the tick being resimulated.
     *
     * Spectators (spectate, netcode C6) send Spectate, get a Welcome with kSpectatorSlot, receive a player's snapshot
     * (SnapshotPart, through the relay), start their scheduler at its tick and then run every confirmed tick the relay
     * sends. A player answers the relay's SnapshotRequest with SerializeWorldSnapshot of a confirmed tick (in lockstep the
     * world as it is, in rollback the ring's snapshot of the confirmed tick), in parts paced by its reliable backlog.
     *
     * Promotion (lockstep wire version 3). A running spectator may ask to play a dropped slot (RequestPromotion). On
     * Promoted it drops in its own scheduler every slot the relay names (from the slot's drop tick, or from its own
     * current tick when the drop is behind it: the inputs it ran up to there were the relay's synthesised ones), drops
     * the slot it takes from its current tick and rejoins it from the join tick, and from then on is a player of that
     * slot: its own input runs from the join tick, it reports roots and answers snapshot requests. Up to the join tick it
     * runs lockstep (every input before it is confirmed or synthesised); with rollbackWindow set it starts a
     * RollbackSession at the join tick (RollbackConfig::startTick, the inputs it already has handed over) and is a
     * rollback player from there, as one that played from tick 0. A spectator records the confirmed inputs from its
     * snapshot's tick (LogStartTick), so a promoted one has a replay log of its own part of the session and writes the
     * desync report like any player; the log's ticks count from LogStartTick, so the report names that tick
     * (inputLogStartTick) and, with the snapshot the spectator started from written next to it (reportPath +
     * ".snapshot", SerializeWorldSnapshot bytes), holds what a replay of that part needs. No wire change: all of this is
     * the client's own. A player that gets SlotRejoin rejoins the slot in its scheduler (the mirror of
     * DropSlot; a player already past the join tick fails, as for a DropSlot it cannot apply). With rejoin, a dropped
     * player's new client does this by itself: it spectates and asks for any dropped slot (255) until it is promoted, and
     * a relay that knows identities hands it the slot its token's user played.
     *
     * Native plugins (issue #480): at construction each loaded plugin without state callbacks is named in a warning,
     * since nothing of what it keeps is in a snapshot or a state hash (RollbackWorld covers those that have them). The
     * list is the process's (PluginRegistry::Loaded): the runtime reaches the world only through the host's callbacks,
     * so a host that narrows a RollbackWorld's list (SetStatePlugins) is not warned about the plugins it left out. The
     * Join or Spectate lists the plugins with callbacks (statePlugins, wire version 4); a relay refuses a client whose
     * list is not the session's (Refusal() PluginMismatch, RefusedPlugin() and Error() naming the plugin and both
     * versions) before it is seated or sent a snapshot.
     *
     * Single-threaded. The SimulationClock's tick counter is Time::GetTick(), process-wide; the runtime touches it only
     * with ownsTickCounter.
     */
    class LockstepRuntime
    {
    public:
        LockstepRuntime(N2Net::ITransport &transport, LockstepRuntimeOptions options);
        ~LockstepRuntime();
        LockstepRuntime(const LockstepRuntime &) = delete;
        LockstepRuntime &operator=(const LockstepRuntime &) = delete;

        /// One pass. `unscaledDeltaSeconds` is the real time since the last pass (the clock turns it into ticks).
        void Update(std::uint64_t nowMicros, double unscaledDeltaSeconds);

        /// Tells the relay this client is hidden (a browser tab in the background) or visible again, so a stall is not a drop
        /// yet. Only while running.
        void SetPaused(bool paused);

        /// Leaves the session (a disconnect; the relay then drops or stops per its policy)
        void Leave();

        /// A running spectator asks to play a dropped slot: `slot`, or kSpectatorSlot for the lowest one. False when this
        /// is not a running spectator, a request is pending, or the slot is out of range. The answer is a Promoted or a
        /// PromotionRefused event.
        bool RequestPromotion(std::uint8_t slot = kSpectatorSlot);
        [[nodiscard]] bool PromotionPending() const noexcept { return promotionPending_; }
        /// Why the last promotion was refused (None when none was)
        [[nodiscard]] RefuseReason PromotionRefusal() const noexcept { return promotionRefusal_; }

        [[nodiscard]] LockstepState State() const noexcept { return state_; }
        [[nodiscard]] bool Finished() const noexcept
        {
            return state_ == LockstepState::Stopped || state_ == LockstepState::Refused || state_ == LockstepState::Failed;
        }
        [[nodiscard]] std::uint32_t Slot() const noexcept { return slot_; }
        [[nodiscard]] std::uint32_t SlotCount() const noexcept { return slotCount_; }
        /// Ticks run so far (the scheduler's CurrentTick; under rollback the session's, predicted ticks included)
        [[nodiscard]] std::uint32_t TicksRun() const noexcept;
        /// Every tick before it ran on confirmed input only and is final (TicksRun outside rollback)
        [[nodiscard]] std::uint32_t ConfirmedTick() const noexcept;
        /// A spectator (joined with spectate and not promoted since)
        [[nodiscard]] bool IsSpectator() const noexcept { return spectating_; }
        /// The rollback session (rollback mode, after the welcome); nullptr otherwise
        [[nodiscard]] const RollbackSession *Session() const noexcept { return session_.get(); }
        [[nodiscard]] RollbackSession *Session() noexcept { return session_.get(); }
        [[nodiscard]] std::uint32_t HashInterval() const noexcept { return hashInterval_; }
        [[nodiscard]] std::uint32_t TickRate() const noexcept { return tickRate_; }
        [[nodiscard]] const std::string &Error() const noexcept { return error_; }
        [[nodiscard]] RefuseReason Refusal() const noexcept { return refusal_; }
        /// A PluginMismatch refusal's plugin and both versions (Error() names them too); nullopt otherwise
        [[nodiscard]] const std::optional<PluginMismatch> &RefusedPlugin() const noexcept { return refusedPlugin_; }
        [[nodiscard]] const LockstepRuntimeStats &Stats() const noexcept { return stats_; }
        [[nodiscard]] const std::optional<LockstepStopInfo> &StopInfo() const noexcept { return stop_; }
        [[nodiscard]] const N2Net::HashTreeHistory &History() const noexcept { return history_; }
        /// The confirmed inputs so far as an n2replay version 2 log; nullptr before the welcome and for a spectator that
        /// is not promoted. Its tick 0 is LogStartTick().
        [[nodiscard]] const Replay::ReplayLog *Log() const noexcept
        {
            return recorder_ && !spectating_ ? &recorder_->Log() : nullptr;
        }
        /// The session tick the log's tick 0 is: 0 for a player from the start, the snapshot's tick for a promoted
        /// spectator
        [[nodiscard]] std::uint32_t LogStartTick() const noexcept { return logStartTick_; }
        [[nodiscard]] const N2Net::LockstepScheduler *Scheduler() const noexcept { return scheduler_.get(); }

    private:
        struct DriverImpl;
        struct Coroutine;

        void Pump(std::uint64_t now);
        void HandleEvent(const N2Net::TransportEvent &event, std::uint64_t now);
        void OnMessage(N2Net::MessageChannel channel, std::span<const std::uint8_t> message, std::uint64_t now);
        void OnWelcome(const WelcomeMessage &welcome);
        void OnBundle(std::span<const std::uint8_t> message);
        void OnForwardFrom(std::span<const std::uint8_t> message, std::uint64_t now);
        void RunTicks(double unscaledDelta);
        void RunRollbackTicks(double unscaledDelta);
        void RunSpectatorTicks(double unscaledDelta);
        bool RunOneTick(const N2Net::TickInputs &inputs);
        /// The local input for `tick`, sampled and packed; nullopt after a Fail
        std::optional<N2Net::LockstepInput> SampleLocal(std::uint32_t tick);
        /// Rollback: the scheduler's newly confirmed ticks go to the recorder and to the session
        void DrainConfirmed();
        bool StepRollback(const N2Net::TickInputs &inputs);
        void OnConfirmed(std::uint32_t firstUnconfirmed);
        /// The hooks of the rollback session (the options' and the runtime's own)
        RollbackHost MakeRollbackHost();
        /// A promoted spectator with rollbackWindow, at its join tick: the session from there, with the inputs the
        /// scheduler already has. False after a Fail.
        bool StartPromotedRollback();
        void PublishTree(N2Net::HashTree tree);
        void OnSnapshotPart(std::span<const std::uint8_t> message);
        void OnSlotRejoin(std::span<const std::uint8_t> message);
        void OnPromoted(std::span<const std::uint8_t> message);
        void ApplySnapshot();
        void ServeSnapshot();
        void SendSpectatorAck(std::uint64_t now);
        /// options_.rejoin: asks for a dropped slot when it is time to
        void StepRejoin(std::uint64_t now);
        void SendBundle(std::uint64_t now);
        void BeginStop(const StopMessage &stop);
        void StepStop(std::uint64_t now);
        void FinishStop();
        void WriteReport(LockstepStopInfo &info, const N2Net::HashTree *local);
        void Fail(std::string text);
        void Notify(LockstepEvent::Type type, std::uint32_t slot, std::uint32_t tick, std::string text);
        void SendReliable(const std::vector<std::uint8_t> &message);

        N2Net::ITransport &transport_;
        LockstepRuntimeOptions options_;
        LockstepState state_ = LockstepState::Connecting;
        N2Net::PeerId server_ = N2Net::kInvalidPeer;
        std::unique_ptr<N2Net::Connection> connection_;
        std::unique_ptr<N2Net::LockstepScheduler> scheduler_;
        std::unique_ptr<RollbackSession> session_;
        /// Rollback: checkpoint trees built and not yet confirmed, by tick
        std::map<std::uint32_t, N2Net::HashTree> pendingTrees_;
        /// A spectator's snapshot request to answer (its id)
        std::optional<std::uint32_t> snapshotRequest_;
        struct OutgoingSnapshot
        {
            std::uint32_t requestId = 0;
            std::uint32_t tick = 0;
            std::vector<std::uint8_t> bytes;
            std::size_t offset = 0;
        };
        std::optional<OutgoingSnapshot> outgoing_;
        /// A spectator's snapshot as it arrives
        std::vector<std::uint8_t> incoming_;
        std::uint32_t incomingTick_ = 0;
        std::uint32_t incomingTotal_ = 0;
        bool haveIncoming_ = false;
        bool snapshotReady_ = false;
        std::unique_ptr<Replay::LockstepRecorder> recorder_;
        /// The session tick the recorder's tick 0 is (a spectator's snapshot tick)
        std::uint32_t logStartTick_ = 0;
        /// A spectator with a reportPath: the snapshot it started from, as received (for a promoted one's report)
        std::vector<std::uint8_t> startSnapshot_;
        /// A promoted spectator with rollbackWindow: the join tick, where its rollback session starts
        std::optional<std::uint32_t> rollbackFrom_;
        N2Net::HashTreeHistory history_;
        std::unique_ptr<N2Net::BisectResponder> responder_;
        std::unique_ptr<N2Net::BisectClient> bisectClient_;
        SimulationClock clock_;
        std::uint32_t slot_ = 0;
        std::uint32_t slotCount_ = 0;
        /// The welcome's input delay (a spectator's scheduler has none; a promoted one samples by this)
        std::uint32_t inputDelay_ = 0;
        /// options_.spectate until a promotion
        bool spectating_ = false;
        bool promotionPending_ = false;
        RefuseReason promotionRefusal_ = RefuseReason::None;
        /// options_.rejoin: when it started asking, when it asks next, and whether it gave up
        bool rejoinStarted_ = false;
        bool rejoinOver_ = false;
        std::uint64_t rejoinSince_ = 0;
        std::uint64_t rejoinNextAt_ = 0;
        std::uint32_t hashInterval_ = 30;
        std::uint32_t tickRate_ = 60;
        N2Net::DropFill dropFill_ = N2Net::DropFill::Neutral;
        double step_ = 1.0 / 60.0;
        std::uint32_t relayAck_ = 0;
        std::uint64_t startedAt_ = 0;
        bool haveStartedAt_ = false;
        std::uint64_t lastSendAt_ = 0;
        std::uint64_t lastAckAt_ = 0;
        enum class StopPhase : std::uint8_t
        {
            None,
            Bisecting,
            Lingering,
        };
        StopPhase stopPhase_ = StopPhase::None;
        std::uint64_t lingerUntil_ = 0;
        std::unique_ptr<Coroutine> bisection_;
        bool recorderFull_ = false;
        std::uint64_t now_ = 0;
        std::optional<StopMessage> pendingStop_;
        std::optional<LockstepStopInfo> stop_;
        std::string error_;
        RefuseReason refusal_ = RefuseReason::None;
        std::optional<PluginMismatch> refusedPlugin_;
        LockstepRuntimeStats stats_;
    };
}
