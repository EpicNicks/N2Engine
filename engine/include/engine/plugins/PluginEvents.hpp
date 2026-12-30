#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace N2Engine::Plugins
{
    struct Plugin;

    /**
     * What plugins say to the game's scripts (n2_host.post_event; docs/scripting-lua.html#native-plugins-events). Any thread
     * posts; the engine's main thread calls the subscribers when a frame starts (Application::Tick), in the order of the
     * posts. Not part of a rollback snapshot. Everything but Post is for the main thread.
     */
    namespace PluginEvents
    {
        /// The most bytes of one event's data
        inline constexpr std::size_t MaxEventBytes = 64 * 1024;
        /// The most events of one plugin that wait, and their data together
        inline constexpr std::size_t MaxWaitingEvents = 1024;
        inline constexpr std::size_t MaxWaitingBytes = 4 * 1024 * 1024;

        /// Takes events from now on (the state a process starts in). Application::Init calls it.
        void Open();
        /// Drops the events that wait and every subscriber, and refuses events until Open, without a log line.
        /// Application::Shutdown calls it, and an editor host that only edits, which runs no frames.
        void Close();

        /**
         * Copies an event into the queue; false when it is refused: a name that is no function name (letters, digits and
         * '_', not first a digit, at most 64), too much data, too many waiting, or closed. Never waits for the game and
         * never throws. The first refusal of a plugin is logged. `source` is its address only; `label` is for the log.
         */
        bool Post(const Plugin *source, std::string_view label, const char *name, const void *data, std::uint32_t size) noexcept;

        using Callback = std::function<void(std::string_view)>;

        /// Calls `callback` with the data of each event of that name from the plugin, until Unsubscribe, or until `alive`
        /// (may be empty) says no
        std::uint64_t Subscribe(const Plugin *source, std::string name, Callback callback, std::function<bool()> alive = {});
        /// False when there is none of that number for the plugin
        bool Unsubscribe(const Plugin *source, std::uint64_t id);
        /// Ends every subscription, one whose event is being delivered included
        void DropSubscribers();
        [[nodiscard]] std::size_t SubscriberCount();

        /// Calls the subscribers for the events that wait now. What they post comes with the next call. An event that nobody
        /// subscribed to is dropped.
        void Deliver();
    }
}
