#include "engine/diagnostics/ProfileRecorder.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <format>
#include <fstream>
#include <ostream>
#include <system_error>
#include <vector>

#include <nlohmann/json.hpp>

namespace N2Engine::Diagnostics
{
    namespace
    {
        using Profiling::EventKind;
        using Profiling::RawEvent;

        // Every platform the engine runs on is little-endian, as the file is: the events are written as they lie in memory
        static_assert(std::endian::native == std::endian::little);

        constexpr std::size_t kEventAlignment = 16;

        EventKind KindOf(const RawEvent &event)
        {
            return static_cast<EventKind>(event.kindAndName >> Profiling::kKindShift);
        }

        bool HasTime(const EventKind kind) { return kind != EventKind::Counter && kind != EventKind::Calls; }

        void Put32(std::ostream &stream, const std::uint32_t value)
        {
            stream.write(reinterpret_cast<const char *>(&value), sizeof value);
        }

        /// The first frame to keep, of a recording that waited for a slow one; 0: every one
        std::uint32_t FirstFrame(const ProfileCapture &capture)
        {
            return capture.slowFrame && *capture.slowFrame > capture.request.framesBefore
                       ? *capture.slowFrame - capture.request.framesBefore
                       : 0;
        }

        /// The time that frame began; 0: keep everything
        std::uint64_t KeepFrom(const ProfileCapture &capture)
        {
            if (!capture.slowFrame || capture.recording.lanes.empty())
            {
                return 0;
            }
            const std::uint32_t first = FirstFrame(capture);
            for (const RawEvent &event : capture.recording.lanes.front().events)
            {
                if (KindOf(event) == EventKind::FrameBegin && event.argument >= first)
                {
                    return event.time;
                }
            }
            return 0;
        }

        /// The index of the first event at or after `time`. Counters and call counts have no time: they go with what is
        /// before them.
        std::size_t FirstFrom(const std::vector<RawEvent> &events, const std::uint64_t time)
        {
            if (time == 0)
            {
                return 0;
            }
            for (std::size_t i = 0; i < events.size(); ++i)
            {
                if (HasTime(KindOf(events[i])) && events[i].time >= time)
                {
                    return i;
                }
            }
            return events.size();
        }

        std::size_t FirstOfFrame(const std::vector<RawEvent> &events, const std::uint32_t frame)
        {
            const auto begin = std::ranges::find_if(events, [frame](const RawEvent &event)
                                                    { return KindOf(event) == EventKind::FrameBegin && event.argument >= frame; });
            return static_cast<std::size_t>(begin - events.begin());
        }
    }

    void WriteProfileCapture(std::ostream &stream, const ProfileCapture &capture, const ProfileEnvironment &environment)
    {
        using nlohmann::json;
        const Profiling::Recording &recording = capture.recording;
        const std::uint64_t origin = recording.startTime;
        const auto since = [origin](const std::uint64_t time) { return time > origin ? time - origin : 0; };
        const std::uint64_t keepFrom = KeepFrom(capture);

        // Only what the events name: the process may have met many more
        std::vector<bool> namesUsed(recording.names.size());
        std::vector<bool> objectsUsed(recording.objects.size());
        json lanes = json::array();
        std::vector<std::size_t> starts;
        std::size_t offset = 0;
        for (const Profiling::Lane &lane : recording.lanes)
        {
            // The GPU draws a frame later than the CPU began it: by number there, not by time
            const std::size_t start = lane.gpu ? FirstOfFrame(lane.events, FirstFrame(capture)) : FirstFrom(lane.events, keepFrom);
            starts.push_back(start);
            const std::size_t count = lane.events.size() - start;
            for (std::size_t i = start; i < lane.events.size(); ++i)
            {
                const RawEvent &event = lane.events[i];
                if (const std::uint32_t name = event.kindAndName & Profiling::kNameMask; name < namesUsed.size())
                {
                    namesUsed[name] = true;
                }
                if (KindOf(event) == EventKind::Begin && event.argument < objectsUsed.size())
                {
                    objectsUsed[event.argument] = true;
                }
            }
            json entry{{"name", lane.name},
                       {"kind", lane.main ? "main" : lane.gpu ? "gpu" : "thread"},
                       {"offset", offset},
                       {"events", count},
                       {"dropped", lane.dropped},
                       {"overwritten", lane.overwritten}};
            if (lane.dropped > 0)
            {
                entry["firstDropTicks"] = since(lane.firstDropTime);
            }
            lanes.push_back(std::move(entry));
            offset += count * sizeof(RawEvent);
        }

        json names = json::array();
        for (std::size_t id = 1; id < namesUsed.size(); ++id)
        {
            if (namesUsed[id])
            {
                const Profiling::NameInfo &info = recording.names[id];
                json entry{{"id", id}, {"category", Profiling::ToString(info.category)}, {"name", info.name}};
                if (!info.source.empty())
                {
                    entry["source"] = info.source;
                }
                names.push_back(std::move(entry));
            }
        }
        json objects = json::array();
        for (std::size_t id = 1; id < objectsUsed.size(); ++id)
        {
            if (objectsUsed[id])
            {
                objects.push_back({{"id", id}, {"object", recording.objects[id].id}, {"name", recording.objects[id].name}});
            }
        }

        json settings{{"headless", environment.headless},
                      {"maxFrameRate", environment.maxFrameRate},
                      {"fixedFrameSeconds", environment.fixedFrameSeconds},
                      {"fixedTimestep", environment.fixedTimestep},
                      {"workers", environment.workers}};
        settings["input"] = environment.input.empty() ? json(nullptr) : json(environment.input);
        settings["vsync"] = environment.vsync ? json(*environment.vsync) : json(nullptr);

        json run{{"level", recording.level == Profiling::Level::Summary ? "summary" : "detailed"},
                 {"frames", capture.frames},
                 {"endedBy", ToString(capture.endedBy)},
                 {"warmupFrames", capture.request.warmupFrames},
                 {"requestedFrames", capture.request.frames},
                 {"requestedSeconds", capture.request.seconds},
                 {"slowerThanMs", capture.request.slowerThanMs},
                 {"stopTicks", since(recording.stopTime)},
                 {"ticksPerSecond", recording.ticksPerSecond},
                 {"clock", recording.clock},
                 {"clockStepNs", recording.clockStepNs},
                 {"scopeNs", recording.scopeNs},
                 {"scopeInsideNs", recording.scopeInsideNs}};
        run["gpu"] = {{"timed", recording.gpuTimed}};
        if (!recording.gpuReason.empty())
        {
            run["gpu"]["reason"] = recording.gpuReason;
        }
        if (capture.slowFrame)
        {
            run["slowFrame"] = *capture.slowFrame;
        }

        const json header{
            {"format", "n2prof"},
            {"major", ProfileFormatMajor},
            {"minor", ProfileFormatMinor},
            {"engine",
             {{"version", environment.engineVersion},
              {"build", environment.build},
              {"platform", environment.platform},
              {"architecture", environment.architecture},
              {"logicalCores", environment.logicalCores}}},
            {"game", {{"name", environment.game}, {"scene", environment.scene}, {"host", environment.host}}},
            {"renderer",
             {{"name", environment.renderer},
              {"device", environment.device},
              {"width", environment.width},
              {"height", environment.height}}},
            {"settings", std::move(settings)},
            {"recording", std::move(run)},
            {"names", std::move(names)},
            {"objects", std::move(objects)},
            {"lanes", std::move(lanes)}};

        // Names come from scripts: bytes that are no UTF-8 are replaced, they must not lose the capture. Spaces behind the
        // header put the events at a multiple of their size.
        std::string text = header.dump(-1, ' ', false, json::error_handler_t::replace);
        constexpr std::size_t kPreamble = 16;
        text.append((kEventAlignment - (kPreamble + text.size()) % kEventAlignment) % kEventAlignment, ' ');
        stream.write("N2PROF\r\n", 8);
        Put32(stream, ProfileFormatMajor);
        Put32(stream, static_cast<std::uint32_t>(text.size()));
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));

        std::vector<RawEvent> block;
        block.reserve(4096);
        for (std::size_t lane = 0; lane < recording.lanes.size(); ++lane)
        {
            const std::vector<RawEvent> &events = recording.lanes[lane].events;
            for (std::size_t i = starts[lane]; i < events.size();)
            {
                block.clear();
                for (; i < events.size() && block.size() < block.capacity(); ++i)
                {
                    RawEvent event = events[i];
                    if (HasTime(KindOf(event)))
                    {
                        event.time = since(event.time);
                    }
                    block.push_back(event);
                }
                stream.write(reinterpret_cast<const char *>(block.data()),
                             static_cast<std::streamsize>(block.size() * sizeof(RawEvent)));
            }
        }
    }

    std::string WriteProfileCapture(const std::filesystem::path &file, const ProfileCapture &capture,
                                    const ProfileEnvironment &environment)
    {
        std::error_code error;
        std::filesystem::path partial = file;
        partial += ".part";
        {
            std::ofstream stream(partial, std::ios::binary | std::ios::trunc);
            if (stream)
            {
                WriteProfileCapture(stream, capture, environment);
                stream.close();
            }
            if (!stream)
            {
                std::filesystem::remove(partial, error);
                return std::format("The capture could not be written to {}", file.string());
            }
        }
        std::filesystem::rename(partial, file, error);
        if (error)
        {
            const std::string why = error.message();
            std::filesystem::remove(partial, error);
            return std::format("The capture could not be written to {}: {}", file.string(), why);
        }
        return {};
    }
}
