#include "engine/plugins/PluginEvents.hpp"

#include <algorithm>
#include <deque>
#include <format>
#include <iterator>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "engine/Logger.hpp"
#include "engine/plugins/PluginRegistry.hpp"

namespace N2Engine::Plugins
{
    namespace
    {
        struct Event
        {
            const Plugin *source;
            std::string name;
            std::string data;
        };

        struct Waiting
        {
            std::size_t events = 0;
            std::size_t bytes = 0;
        };

        struct Subscriber
        {
            std::uint64_t id;
            const Plugin *source;
            std::string name;
            PluginEvents::Callback callback;
            std::function<bool()> alive;
            bool ended = false;

            [[nodiscard]] bool Ended() const { return ended || (alive && !alive()); }
        };

        struct State
        {
            std::mutex mutex; // guards the queue; never held while a callback or the Logger runs
            bool open = true;
            std::deque<Event> queue;
            std::unordered_map<const Plugin *, Waiting> waiting;
            std::unordered_set<const Plugin *> refusalLogged;

            // The main thread's
            std::vector<std::shared_ptr<Subscriber>> subscribers;
            std::uint64_t lastId = 0;
        };

        /// Never destroyed: a plugin's thread may post while the process ends
        State &GetState()
        {
            static auto *state = new State();
            return *state;
        }

        void Prune(State &state)
        {
            std::erase_if(state.subscribers, [](const auto &subscriber) { return subscriber->Ended(); });
        }
    }

    void PluginEvents::Open()
    {
        State &state = GetState();
        const std::lock_guard lock(state.mutex);
        state.open = true;
    }

    void PluginEvents::Close()
    {
        State &state = GetState();
        {
            const std::lock_guard lock(state.mutex);
            state.open = false;
            state.queue.clear();
            state.waiting.clear();
        }
        DropSubscribers();
    }

    void PluginEvents::DropSubscribers()
    {
        State &state = GetState();
        for (const auto &subscriber : state.subscribers)
        {
            subscriber->ended = true; // for a delivery that is under way
        }
        state.subscribers.clear();
    }

    bool PluginEvents::Post(const Plugin *source, const std::string_view label, const char *name, const void *data,
                            const std::uint32_t size) noexcept
    {
        try
        {
            State &state = GetState();
            // One character past the longest name is enough to know that it is too long
            std::size_t length = 0;
            while (name != nullptr && length <= PluginRegistry::MaxNameLength && name[length] != '\0')
            {
                ++length;
            }
            const std::string_view called = name != nullptr ? std::string_view(name, length) : std::string_view();
            std::string why;
            if (!PluginRegistry::IsFunctionName(called))
            {
                why = "its name is not letters, digits and '_' (not first a digit), at most 64";
            }
            else if (size > MaxEventBytes || (data == nullptr && size != 0))
            {
                why = std::format("'{}' comes with {} bytes of data, and an event has at most {}", called, size, MaxEventBytes);
            }

            {
                const std::lock_guard lock(state.mutex);
                if (!state.open)
                {
                    return false;
                }
                if (why.empty())
                {
                    Waiting &waiting = state.waiting[source];
                    if (waiting.events < MaxWaitingEvents && waiting.bytes + size <= MaxWaitingBytes)
                    {
                        state.queue.push_back({source, std::string(called),
                                               size != 0 ? std::string(static_cast<const char *>(data), size) : std::string()});
                        ++waiting.events;
                        waiting.bytes += size;
                        return true;
                    }
                    why = std::format("'{}' came while {} events with {} bytes waited for the game", called, waiting.events,
                                      waiting.bytes);
                }
                if (!state.refusalLogged.insert(source).second)
                {
                    return false;
                }
            }
            Logger::Warn(std::format("Plugin {}: an event is refused: {}. Later refusals are not logged.", label, why));
        }
        catch (...)
        {
            // Out of memory: refused, and nothing may be thrown into the plugin
        }
        return false;
    }

    std::uint64_t PluginEvents::Subscribe(const Plugin *source, std::string name, Callback callback, std::function<bool()> alive)
    {
        State &state = GetState();
        Prune(state);
        state.subscribers.push_back(std::make_shared<Subscriber>(
            Subscriber{++state.lastId, source, std::move(name), std::move(callback), std::move(alive)}));
        return state.lastId;
    }

    bool PluginEvents::Unsubscribe(const Plugin *source, const std::uint64_t id)
    {
        State &state = GetState();
        const auto found = std::ranges::find_if(state.subscribers, [&](const auto &subscriber)
                                                { return subscriber->id == id && subscriber->source == source; });
        if (found == state.subscribers.end())
        {
            return false;
        }
        (*found)->ended = true; // for a delivery that is under way
        state.subscribers.erase(found);
        return true;
    }

    std::size_t PluginEvents::SubscriberCount()
    {
        return GetState().subscribers.size();
    }

    void PluginEvents::Deliver()
    {
        State &state = GetState();
        std::deque<Event> events;
        {
            const std::lock_guard lock(state.mutex);
            if (state.queue.empty())
            {
                return;
            }
            events.swap(state.queue);
            state.waiting.clear();
        }
        Prune(state);
        for (const Event &event : events)
        {
            // A copy: a callback may subscribe, unsubscribe and close
            std::vector<std::shared_ptr<Subscriber>> called;
            std::ranges::copy_if(state.subscribers, std::back_inserter(called), [&event](const auto &subscriber)
                                 { return subscriber->source == event.source && subscriber->name == event.name; });
            for (const auto &subscriber : called)
            {
                if (!subscriber->Ended())
                {
                    subscriber->callback(event.data);
                }
            }
        }
    }
}
