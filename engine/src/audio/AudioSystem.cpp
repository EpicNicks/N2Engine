#include "engine/audio/AudioSystem.hpp"
#include "engine/audio/AudioClip.hpp"
#include "engine/audio/AudioSource.hpp"
#include "engine/Logger.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <ranges>
#include <string_view>
#include <utility>

#if defined(N2ENGINE_PLATFORM_WEB) && defined(N2ENGINE_WEB_WEBAUDIO)
#include <emscripten.h>

// The AudioContext lives inside Emscripten's OpenAL port (library_openal.js, the `AL` object); asking it is the one way
// to know whether the browser lets it run. Returns 0 when there is no context to ask (nothing initialized, or the port
// keeps its state elsewhere), 1 when it is running, 2 when it is not (suspended before the first user gesture or while
// the page is hidden, or Safari's "interrupted"). The page's loader (web/n2-loader.js) resumes it on the first gesture.
EM_JS_DEPS(n2_web_audio_deps, "$AL");
EM_JS(int, N2WebAudioContextState, (), {
    try {
        var current = AL.currentCtx;
        if (!current || !current.audioCtx) return 0;
        return current.audioCtx.state === 'running' ? 1 : 2;
    } catch (error) {
        return 0;
    }
});

// The web build's DSP clock: the AudioContext's currentTime (seconds of audio the browser has rendered), or -1 when
// there is no context to ask
EM_JS(double, N2WebAudioCurrentTime, (), {
    try {
        var current = AL.currentCtx;
        if (!current || !current.audioCtx) return -1;
        return current.audioCtx.currentTime;
    } catch (error) {
        return -1;
    }
});
#endif

namespace N2Engine::Audio
{
    namespace
    {
        /// Frames rendered per alcRenderSamplesSOFT call while pacing (bounds the scratch buffer)
        constexpr std::uint32_t StreamChunkFrames = 1024;

        std::uint32_t StreamCapacityFrames(const LoopbackFormat &format)
        {
            return format.sampleRate * AudioSystem::StreamBufferMilliseconds / 1000u;
        }

        constexpr std::int64_t NanosecondsPerSecond = 1'000'000'000;

        /// OpenAL Soft's device clock (nanoseconds) as a sample count, rounded to the nearest sample. The clock is a
        /// whole-sample count truncated to nanoseconds, so rounding recovers the exact count. Split into whole seconds
        /// so nothing overflows.
        [[maybe_unused]] std::uint64_t NanosecondsToSamples(const std::int64_t ns, const std::uint32_t rate)
        {
            if (ns <= 0 || rate == 0)
            {
                return 0;
            }
            const auto seconds = static_cast<std::uint64_t>(ns / NanosecondsPerSecond);
            const auto rest = static_cast<std::uint64_t>(ns % NanosecondsPerSecond);
            return seconds * rate + (rest * rate + NanosecondsPerSecond / 2) / NanosecondsPerSecond;
        }

        /// A sample index as a device clock time, rounded to the nearest nanosecond. The mixer starts a scheduled voice
        /// round((start - now) * rate) samples into its update, so this lands on the sample itself.
        [[maybe_unused]] std::int64_t SamplesToNanoseconds(const std::uint64_t samples, const std::uint32_t rate)
        {
            if (rate == 0)
            {
                return 0;
            }
            const std::uint64_t seconds = samples / rate;
            const std::uint64_t rest = samples % rate;
            return static_cast<std::int64_t>(seconds) * NanosecondsPerSecond +
                   static_cast<std::int64_t>((rest * NanosecondsPerSecond + rate / 2) / rate);
        }
    }

    float AudioSystem::ClampPitch(const float pitch)
    {
        if (std::isnan(pitch))
        {
            return 1.0f;
        }
        return std::clamp(pitch, MinPitch, MaxPitch);
    }

    void AudioSystem::LoadClockFunctions()
    {
        _getInteger64 = nullptr;
        _playAtTime = nullptr;
        _dspHighWater = 0;
        _pendingStarts.clear();

        if (_output == AudioOutput::Loopback)
        {
            _outputSampleRate = _loopbackFormat.sampleRate;
        }
        else
        {
            ALCint rate = 0;
            alcGetIntegerv(_device, ALC_FREQUENCY, 1, &rate);
            _outputSampleRate = rate > 0 ? static_cast<std::uint32_t>(rate) : LoopbackSampleRate;
        }

#if !(defined(N2ENGINE_PLATFORM_WEB) && defined(N2ENGINE_WEB_WEBAUDIO))
        // Emscripten's OpenAL has neither extension (nor alcGetProcAddress): the web reads the AudioContext's clock
        if (alcIsExtensionPresent(_device, "ALC_SOFT_device_clock") == ALC_TRUE)
        {
            _getInteger64 = reinterpret_cast<LPALCGETINTEGER64VSOFT>(alcGetProcAddress(_device, "alcGetInteger64vSOFT"));
        }
        if (_getInteger64)
        {
            _playAtTime = reinterpret_cast<LPALSOURCEPLAYATTIMESOFT>(alcGetProcAddress(_device, "alSourcePlayAtTimeSOFT"));
        }
#endif
    }

    std::uint64_t AudioSystem::GetDspSampleCount() const
    {
        if (!_initialized)
        {
            return 0;
        }
        std::uint64_t samples = 0;
#if defined(N2ENGINE_PLATFORM_WEB) && defined(N2ENGINE_WEB_WEBAUDIO)
        if (const double seconds = N2WebAudioCurrentTime(); seconds > 0.0)
        {
            samples = static_cast<std::uint64_t>(std::llround(seconds * static_cast<double>(_outputSampleRate)));
        }
#else
        if (_getInteger64)
        {
            ALCint64SOFT ns = 0;
            _getInteger64(_device, ALC_DEVICE_CLOCK_SOFT, 1, &ns);
            samples = NanosecondsToSamples(static_cast<std::int64_t>(ns), _outputSampleRate);
        }
#endif
        _dspHighWater = std::max(_dspHighWater, samples);
        return _dspHighWater;
    }

    double AudioSystem::GetDspTime() const
    {
        const std::uint32_t rate = GetOutputSampleRate();
        return rate == 0 ? 0.0 : static_cast<double>(GetDspSampleCount()) / static_cast<double>(rate);
    }

    std::uint64_t AudioSystem::DspTimeToSamples(const double dspTime) const
    {
        // !(x > 0) also catches NaN
        if (!(dspTime > 0.0) || _outputSampleRate == 0)
        {
            return 0;
        }
        const double samples = dspTime * static_cast<double>(_outputSampleRate);
        if (samples >= 9.0e18)
        {
            return std::numeric_limits<std::uint64_t>::max() / 2;
        }
        return static_cast<std::uint64_t>(std::llround(samples));
    }

    void AudioSystem::StartSourceAt(const ALuint source, const double dspTime)
    {
        if (!_initialized || source == 0)
        {
            return;
        }
        CancelScheduledStart(source);

        const std::uint64_t target = DspTimeToSamples(dspTime);
        if (target <= GetDspSampleCount())
        {
            alSourcePlay(source); // already due: now
            return;
        }
        if (_playAtTime)
        {
            // The mixer starts the voice on this exact output sample (AL_SOFT_source_start_delay)
            _playAtTime(source, static_cast<ALint64SOFT>(SamplesToNanoseconds(target, _outputSampleRate)));
            return;
        }
        // No start-at-time in this OpenAL (the web): Update starts it once the clock reaches the time
        _pendingStarts.push_back(PendingStart{.source = source, .sample = target});
    }

    void AudioSystem::CancelScheduledStart(const ALuint source)
    {
        std::erase_if(_pendingStarts, [source](const PendingStart &pending) { return pending.source == source; });
    }

    void AudioSystem::StartDueSources()
    {
        if (_pendingStarts.empty())
        {
            return;
        }
        const std::uint64_t now = GetDspSampleCount();
        std::erase_if(_pendingStarts, [now](const PendingStart &pending)
        {
            if (pending.sample > now)
            {
                return false;
            }
            alSourcePlay(pending.source);
            return true;
        });
    }

    float AudioSystem::GetOneShotTime(const AudioHandle handle) const
    {
        const auto it = _oneShots.find(handle);
        if (it == _oneShots.end())
        {
            return 0.0f;
        }
        ALfloat seconds = 0.0f;
        alGetSourcef(it->second.source, AL_SEC_OFFSET, &seconds);
        return seconds;
    }

    AudioSystem& AudioSystem::Instance()
    {
        // Never destroyed: AudioSources unregister in their destructors, which can run during static
        // destruction (SceneManager's loaded scene). When AudioSystem was first used after SceneManager
        // was created (headless, where Init skips audio), a function-local static died first.
        static AudioSystem *instance = new AudioSystem();
        return *instance;
    }

    // The audio module (N2ENGINE_USE_AUDIO, defined on this file only by engine/CMakeLists.txt). Without it OpenAL is the no-op
    // stub, Initialize refuses before opening anything, and so nothing below ever has a device or a context.
    bool AudioSystem::IsInBuild()
    {
#ifdef N2ENGINE_AUDIO_ENABLED
        return true;
#else
        return false;
#endif
    }

    void AudioSystem::WarnIfNotInBuild(const std::string_view who)
    {
#ifdef N2ENGINE_AUDIO_ENABLED
        static_cast<void>(who);
#else
        static bool warned = false;
        if (!std::exchange(warned, true))
        {
            Logger::Warn(std::format("{}: this build has no audio module (N2ENGINE_USE_AUDIO is OFF), so audio keeps its data "
                                     "and plays nothing",
                                     who));
        }
#endif
    }

    bool AudioSystem::Initialize(AudioOutput output)
    {
#ifndef N2ENGINE_AUDIO_ENABLED
        static_cast<void>(output);
        WarnIfNotInBuild("AudioSystem::Initialize");
        return false;
#else
        if (_initialized)
        {
            if (output != _output)
            {
                Logger::Warn("AudioSystem is already initialized with another output; call Shutdown first");
                return false;
            }
            return true;
        }

        _output = output;
        const bool opened = output == AudioOutput::Loopback ? OpenLoopbackDevice() : OpenDevice();
        if (!opened || !FinishInitialize())
        {
            ResetLoopbackState();
            _output = AudioOutput::Device;
            return false;
        }
        return true;
#endif
    }

    bool AudioSystem::OpenDevice()
    {
        _device = alcOpenDevice(nullptr);
        if (!_device)
        {
#ifdef N2ENGINE_PLATFORM_WEB
            // Logged as Info: the caller reports the one warning (Application: "Subsystem Audio failed")
            Logger::Info("Failed to open an OpenAL device (no WebAudio here: a browser without AudioContext, or a run under node)");
#else
            Logger::Error("Failed to open OpenAL device");
#endif
            return false;
        }

        _context = alcCreateContext(_device, nullptr);
        if (!_context)
        {
#ifdef N2ENGINE_PLATFORM_WEB
            Logger::Info("Failed to create an OpenAL context (the browser refused to create an AudioContext)");
#else
            Logger::Error("Failed to create OpenAL context");
#endif
            alcCloseDevice(_device);
            _device = nullptr;
            return false;
        }
        return true;
    }

    bool AudioSystem::IsLoopbackSupported()
    {
#if defined(N2ENGINE_PLATFORM_WEB) && defined(N2ENGINE_WEB_WEBAUDIO)
        // Emscripten's OpenAL (WebAudio) has no ALC_SOFT_loopback (and no alcGetProcAddress to load it with)
        return false;
#else
        // A device-independent extension, so it can be asked without a device
        return alcIsExtensionPresent(nullptr, "ALC_SOFT_loopback") == ALC_TRUE;
#endif
    }

#if defined(N2ENGINE_PLATFORM_WEB) && defined(N2ENGINE_WEB_WEBAUDIO)
    bool AudioSystem::OpenLoopbackDevice()
    {
        // Not in the WebAudio build at all: the port lacks alcGetProcAddress, so this function's extension loading cannot
        // even link. The audio system reports the missing capability and stays disabled (the editor host, the only user
        // of the loopback stream, is not built for the web). docs/web-build.html
        Logger::Info("The web build's OpenAL (WebAudio) has no ALC_SOFT_loopback extension; there is no streamed audio output");
        return false;
    }
#else
    bool AudioSystem::OpenLoopbackDevice()
    {
        if (!IsLoopbackSupported())
        {
            Logger::Error("OpenAL has no ALC_SOFT_loopback extension; audio is disabled (nothing to stream)");
            return false;
        }

        // Extension entry points are loaded at run time (the import library needn't export them)
        const auto openLoopback = reinterpret_cast<LPALCLOOPBACKOPENDEVICESOFT>(
            alcGetProcAddress(nullptr, "alcLoopbackOpenDeviceSOFT"));
        const auto isFormatSupported = reinterpret_cast<LPALCISRENDERFORMATSUPPORTEDSOFT>(
            alcGetProcAddress(nullptr, "alcIsRenderFormatSupportedSOFT"));
        const auto renderSamples = reinterpret_cast<LPALCRENDERSAMPLESSOFT>(
            alcGetProcAddress(nullptr, "alcRenderSamplesSOFT"));
        if (!openLoopback || !isFormatSupported || !renderSamples)
        {
            Logger::Error("OpenAL reports ALC_SOFT_loopback but lacks its functions; audio is disabled");
            return false;
        }

        ALCdevice *device = openLoopback(nullptr);
        if (!device)
        {
            Logger::Error("Failed to open an OpenAL loopback device; audio is disabled");
            return false;
        }

        // Float keeps the mix's headroom and needs no dither; 16-bit is the fallback every build supports
        constexpr auto rate = static_cast<ALCsizei>(LoopbackSampleRate);
        static_assert(LoopbackChannels == 2, "the loopback device is opened as ALC_STEREO_SOFT");
        LoopbackFormat format{.sampleRate = LoopbackSampleRate, .channels = LoopbackChannels};
        ALCenum type = ALC_FLOAT_SOFT;
        if (isFormatSupported(device, rate, ALC_STEREO_SOFT, ALC_FLOAT_SOFT) == ALC_TRUE)
        {
            format.sampleFormat = SampleFormat::Float32;
        }
        else if (isFormatSupported(device, rate, ALC_STEREO_SOFT, ALC_SHORT_SOFT) == ALC_TRUE)
        {
            format.sampleFormat = SampleFormat::Int16;
            type = ALC_SHORT_SOFT;
        }
        else
        {
            Logger::Error("The OpenAL loopback device supports neither float32 nor int16 stereo at 48 kHz; audio is disabled");
            alcCloseDevice(device);
            return false;
        }

        const ALCint attributes[] = {
            ALC_FORMAT_CHANNELS_SOFT, ALC_STEREO_SOFT,
            ALC_FORMAT_TYPE_SOFT, type,
            ALC_FREQUENCY, rate,
            0,
        };
        _context = alcCreateContext(device, attributes);
        if (!_context)
        {
            Logger::Error("Failed to create an OpenAL context on the loopback device; audio is disabled");
            alcCloseDevice(device);
            return false;
        }

        _device = device;
        _renderSamples = renderSamples;
        _loopbackFormat = format;
        _streamAccumulator = 0.0;
        _streamRing.assign(static_cast<std::size_t>(StreamCapacityFrames(format)) * format.BytesPerFrame(), 0);
        _streamStart = 0;
        _streamSize = 0;
        _streamDroppedFrames = 0;
        Logger::Info(std::format("OpenAL loopback device: {} Hz, {} channels, {}", format.sampleRate, format.channels,
                                 ToString(format.sampleFormat)));
        return true;
    }
#endif

    bool AudioSystem::FinishInitialize()
    {
        if (!alcMakeContextCurrent(_context))
        {
            Logger::Error("Failed to make OpenAL context current");
            alcDestroyContext(_context);
            alcCloseDevice(_device);
            _context = nullptr;
            _device = nullptr;
            return false;
        }

        // Pre-allocate source pool
        _sourcePool.reserve(MaxPooledSources);
        for (std::size_t i = 0; i < MaxPooledSources; ++i)
        {
            ALuint source;
            alGenSources(1, &source);
            if (alGetError() == AL_NO_ERROR)
            {
                _sourcePool.push_back(source);
            }
        }

        InitializeDefaultGroups();
        LoadClockFunctions();

        // A new context starts with listener gain 1; restore the master volume
        alListenerf(AL_GAIN, _masterVolume);

        _initialized = true;
        ++_contextGeneration;
        Logger::Info(std::format("AudioSystem initialized with {} pooled sources", _sourcePool.size()));

        return true;
    }

    void AudioSystem::Shutdown()
    {
        if (!_initialized)
        {
            return;
        }

        // Stop and delete all one-shot sources
        for (auto& [handle, oneShot] : _oneShots)
        {
            alSourceStop(oneShot.source);
            alDeleteSources(1, &oneShot.source);
        }
        _oneShots.clear();
        _pendingStarts.clear();

        // Delete pooled sources
        for (ALuint source : _sourcePool)
        {
            alDeleteSources(1, &source);
        }
        _sourcePool.clear();

        // Sources held by components die with the context; drop their ids, so after a later Initialize
        // they don't play through an id that now belongs to someone else
        for (AudioSource *source : _sources)
        {
            if (const ALuint held = source->GetSourceHandle(); held != 0)
            {
                alSourceStop(held);
                alDeleteSources(1, &held);
                source->ForgetSource();
            }
        }

        alcMakeContextCurrent(nullptr);

        if (_context)
        {
            alcDestroyContext(_context);
            _context = nullptr;
        }

        if (_device)
        {
            alcCloseDevice(_device);
            _device = nullptr;
        }

        _initialized = false;
        ResetLoopbackState();
        _output = AudioOutput::Device;
        Logger::Info("AudioSystem shutdown");
    }

    bool AudioSystem::IsOutputSuspended() const
    {
#if defined(N2ENGINE_PLATFORM_WEB) && defined(N2ENGINE_WEB_WEBAUDIO)
        // Only a device output has an AudioContext of the browser's; the loopback one is never created on the web
        return _initialized && _output == AudioOutput::Device && N2WebAudioContextState() == 2;
#else
        return false;
#endif
    }

    bool AudioSystem::SetOutputPaused([[maybe_unused]] const bool paused)
    {
#if defined(N2ENGINE_PLATFORM_WEB) && defined(N2ENGINE_WEB_WEBAUDIO)
        return false; // no alcGetProcAddress to load it with
#else
        if (!_initialized || _output != AudioOutput::Device || alcIsExtensionPresent(_device, "ALC_SOFT_pause_device") != ALC_TRUE)
        {
            return false;
        }
        const auto change = reinterpret_cast<LPALCDEVICEPAUSESOFT>(
            alcGetProcAddress(_device, paused ? "alcDevicePauseSOFT" : "alcDeviceResumeSOFT"));
        if (change == nullptr)
        {
            return false;
        }
        change(_device); // LPALCDEVICERESUMESOFT is the same type
        Logger::Info(paused ? "The audio output is paused" : "The audio output goes on");
        return true;
#endif
    }

    bool AudioSystem::RefuseWhileSuspended()
    {
        if (!IsOutputSuspended())
        {
            return false;
        }
        if (!_suspendedDropLogged)
        {
            _suspendedDropLogged = true;
            Logger::Info("A sound was dropped: the browser keeps audio suspended until the page gets a click, key press "
                         "or touch (or while the tab is hidden). Sounds asked for in that time are not queued.");
        }
        return true;
    }

    void AudioSystem::Update()
    {
        if (!_initialized)
        {
            return;
        }

        StartDueSources();
        CleanupFinishedSources();
    }

    void AudioSystem::ResetLoopbackState()
    {
        _renderSamples = nullptr;
        _loopbackFormat = {};
        _streamAccumulator = 0.0;
        _streamRing.clear();
        _streamRing.shrink_to_fit();
        _streamStart = 0;
        _streamSize = 0;
        _streamDroppedFrames = 0;
        _streamScratch.clear();
        _streamScratch.shrink_to_fit();
    }

    bool AudioSystem::RenderSamples(void *buffer, std::uint32_t frameCount)
    {
        if (!IsLoopback() || !_renderSamples || !buffer)
        {
            return false;
        }

        // ALCsizei is an int: render a larger request in pieces
        constexpr auto maxPerCall = static_cast<std::uint32_t>(std::numeric_limits<ALCsizei>::max() / 16);
        auto *out = static_cast<std::uint8_t *>(buffer);
        const std::size_t frameBytes = _loopbackFormat.BytesPerFrame();
        while (frameCount > 0)
        {
            const std::uint32_t frames = std::min(frameCount, maxPerCall);
            _renderSamples(_device, out, static_cast<ALCsizei>(frames));
            out += static_cast<std::size_t>(frames) * frameBytes;
            frameCount -= frames;
        }
        return true;
    }

    void AudioSystem::AdvanceStream(double unscaledSeconds)
    {
        // !(x > 0) also rejects NaN
        if (!IsLoopback() || !(unscaledSeconds > 0.0))
        {
            return;
        }

        _streamAccumulator += std::min(unscaledSeconds, MaxStreamAdvanceSeconds) *
                              static_cast<double>(_loopbackFormat.sampleRate);
        const double whole = std::floor(_streamAccumulator);
        _streamAccumulator -= whole;
        RenderIntoStream(static_cast<std::uint64_t>(whole));
    }

    void AudioSystem::RenderIntoStream(std::uint64_t frames)
    {
        const std::size_t frameBytes = _loopbackFormat.BytesPerFrame();
        _streamScratch.resize(static_cast<std::size_t>(StreamChunkFrames) * frameBytes);
        while (frames > 0)
        {
            // Every frame is rendered (that is what moves the clock), even those the buffer then discards
            const auto chunk = static_cast<std::uint32_t>(std::min<std::uint64_t>(frames, StreamChunkFrames));
            _renderSamples(_device, _streamScratch.data(), static_cast<ALCsizei>(chunk));
            PushStream(_streamScratch.data(), static_cast<std::size_t>(chunk) * frameBytes);
            frames -= chunk;
        }
    }

    void AudioSystem::PushStream(const std::uint8_t *data, std::size_t bytes)
    {
        const std::size_t capacity = _streamRing.size();
        const std::size_t frameBytes = _loopbackFormat.BytesPerFrame();
        if (capacity == 0 || bytes == 0)
        {
            return;
        }

        if (bytes >= capacity)
        {
            // Only the newest capacity bytes survive: everything held, and the head of data, is dropped
            _streamDroppedFrames += (_streamSize + (bytes - capacity)) / frameBytes;
            data += bytes - capacity;
            bytes = capacity;
            _streamStart = 0;
            _streamSize = 0;
        }
        else if (_streamSize + bytes > capacity)
        {
            // Discard the oldest frames to make room (capacity and bytes are whole frames)
            const std::size_t overflow = _streamSize + bytes - capacity;
            _streamStart = (_streamStart + overflow) % capacity;
            _streamSize -= overflow;
            _streamDroppedFrames += overflow / frameBytes;
        }

        const std::size_t writeAt = (_streamStart + _streamSize) % capacity;
        const std::size_t first = std::min(bytes, capacity - writeAt);
        std::memcpy(_streamRing.data() + writeAt, data, first);
        if (bytes > first)
        {
            std::memcpy(_streamRing.data(), data + first, bytes - first);
        }
        _streamSize += bytes;
    }

    StreamedAudio AudioSystem::TakeStreamedAudio()
    {
        StreamedAudio out;
        if (!IsLoopback())
        {
            return out;
        }

        const std::size_t capacity = _streamRing.size();
        out.samples.resize(_streamSize);
        if (_streamSize > 0)
        {
            const std::size_t first = std::min(_streamSize, capacity - _streamStart);
            std::memcpy(out.samples.data(), _streamRing.data() + _streamStart, first);
            if (_streamSize > first)
            {
                std::memcpy(out.samples.data() + first, _streamRing.data(), _streamSize - first);
            }
        }
        out.frameCount = static_cast<std::uint32_t>(_streamSize / _loopbackFormat.BytesPerFrame());
        out.droppedFrames = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(_streamDroppedFrames, std::numeric_limits<std::uint32_t>::max()));

        _streamStart = 0;
        _streamSize = 0;
        _streamDroppedFrames = 0;
        return out;
    }

    void AudioSystem::ClearStream()
    {
        _streamStart = 0;
        _streamSize = 0;
        _streamDroppedFrames = 0;
    }

    std::uint32_t AudioSystem::GetStreamedFrameCount() const
    {
        if (!IsLoopback())
        {
            return 0;
        }
        return static_cast<std::uint32_t>(_streamSize / _loopbackFormat.BytesPerFrame());
    }

    std::uint32_t AudioSystem::GetStreamCapacityFrames() const
    {
        return IsLoopback() ? StreamCapacityFrames(_loopbackFormat) : 0u;
    }

    void AudioSystem::InitializeDefaultGroups()
    {
        CreateMixerGroup("Master");
        CreateMixerGroup("Music", { .maxConcurrent = 2 });
        CreateMixerGroup("SFX");
        CreateMixerGroup("UI", { .maxSourceVolume = 0.8f });
        CreateMixerGroup("Voice", { .maxConcurrent = 4 });
        CreateMixerGroup("Ambient");
    }

    void AudioSystem::CreateMixerGroup(const std::string& name, const AudioMixerGroupSettings& settings)
    {
        _mixerGroups[name] = AudioMixerGroup{
            .name = name,
            .settings = settings
        };
    }

    void AudioSystem::SetGroupVolume(const std::string& group, float volume)
    {
        if (auto* g = GetMixerGroup(group))
        {
            g->settings.volume = std::clamp(volume, 0.0f, 1.0f);
            RefreshGroup(group);
        }
    }

    void AudioSystem::SetGroupMaxVolume(const std::string& group, float maxVolume)
    {
        if (auto* g = GetMixerGroup(group))
        {
            g->settings.maxSourceVolume = std::clamp(maxVolume, 0.0f, 1.0f);
            RefreshGroup(group);
        }
    }

    void AudioSystem::SetGroupPitch(const std::string& group, float pitch)
    {
        if (auto* g = GetMixerGroup(group))
        {
            g->settings.pitch = ClampPitch(pitch);
            RefreshGroup(group);
        }
    }

    void AudioSystem::SetGroupMuted(const std::string& group, bool muted)
    {
        if (auto* g = GetMixerGroup(group))
        {
            g->settings.muted = muted;
            RefreshGroup(group);
        }
    }

    void AudioSystem::SetGroupMaxConcurrent(const std::string& group, std::uint32_t max)
    {
        if (auto* g = GetMixerGroup(group))
        {
            g->settings.maxConcurrent = max;
        }
    }

    AudioMixerGroup* AudioSystem::GetMixerGroup(const std::string& name)
    {
        auto it = _mixerGroups.find(name);
        return it != _mixerGroups.end() ? &it->second : nullptr;
    }

    const AudioMixerGroup* AudioSystem::GetMixerGroup(const std::string& name) const
    {
        auto it = _mixerGroups.find(name);
        return it != _mixerGroups.end() ? &it->second : nullptr;
    }

    void AudioSystem::SetMasterVolume(float volume)
    {
        _masterVolume = std::clamp(volume, 0.0f, 1.0f);
        // Without a context there's no listener; Initialize applies the stored value
        if (_initialized)
        {
            alListenerf(AL_GAIN, _masterVolume);
        }
    }

    float AudioSystem::ComputeFinalVolume(float sourceVolume, const std::string& group) const
    {
        float final = sourceVolume;

        if (const auto* g = GetMixerGroup(group))
        {
            if (g->settings.muted)
            {
                return 0.0f;
            }

            final = std::min(final, g->settings.maxSourceVolume);
            final *= g->settings.volume;
        }

        // Master volume is applied once, via the listener gain (see SetMasterVolume)
        return final;
    }

    AudioHandle AudioSystem::PlayOneShot(const std::shared_ptr<AudioClip>& clip, const PlaybackParams& params)
    {
        return StartOneShot(clip, params, std::nullopt);
    }

    AudioHandle AudioSystem::PlayOneShotAt(const std::shared_ptr<AudioClip>& clip, const double dspTime,
                                           const PlaybackParams& params)
    {
        return StartOneShot(clip, params, dspTime);
    }

    AudioHandle AudioSystem::StartOneShot(const std::shared_ptr<AudioClip>& clip, const PlaybackParams& params,
                                          const std::optional<double> at)
    {
        if (!_initialized || !clip || !clip->IsLoaded())
        {
            return AudioHandle{};
        }

        // Web: the browser has not let the AudioContext run (yet): drop the sound (IsOutputSuspended)
        if (RefuseWhileSuspended())
        {
            return AudioHandle{};
        }

        // Check concurrent limit
        if (const auto* group = GetMixerGroup(params.mixerGroup))
        {
            if (group->settings.maxConcurrent.has_value())
            {
                if (CountPlayingInGroup(params.mixerGroup) >= *group->settings.maxConcurrent)
                {
                    return AudioHandle{};
                }
            }
        }

        ALuint source = AcquireSource();
        if (source == 0)
        {
            Logger::Warn("No available audio sources for PlayOneShot");
            return AudioHandle{};
        }

        alSourcei(source, AL_BUFFER, static_cast<ALint>(clip->GetBuffer()));
        alSourcef(source, AL_GAIN, ComputeFinalVolume(params.volume, params.mixerGroup));
        alSourcef(source, AL_PITCH, ComputeFinalPitch(params.pitch, params.mixerGroup));
        alSourcei(source, AL_LOOPING, params.loop ? AL_TRUE : AL_FALSE);

        if (params.spatial)
        {
            alSourcei(source, AL_SOURCE_RELATIVE, AL_FALSE);
            alSource3f(source, AL_POSITION, params.x, params.y, params.z);
        }
        else
        {
            alSourcei(source, AL_SOURCE_RELATIVE, AL_TRUE);
            alSource3f(source, AL_POSITION, 0.0f, 0.0f, 0.0f);
            alSourcef(source, AL_ROLLOFF_FACTOR, 0.0f);
        }

        if (at)
        {
            StartSourceAt(source, *at);
        }
        else
        {
            alSourcePlay(source);
        }

        AudioHandle handle{ _nextHandleId++ };
        _oneShots[handle] = OneShot{
            .source = source,
            .group = params.mixerGroup,
            .volume = params.volume,
            .pitch = params.pitch,
            .clip = clip,
        };

        return handle;
    }

    void AudioSystem::Stop(AudioHandle handle)
    {
        auto it = _oneShots.find(handle);
        if (it != _oneShots.end())
        {
            alSourceStop(it->second.source);
            ReleaseSource(it->second.source);
            _oneShots.erase(it);
        }
    }

    ALuint AudioSystem::GetOneShotSource(AudioHandle handle) const
    {
        const auto it = _oneShots.find(handle);
        return it != _oneShots.end() ? it->second.source : 0;
    }

    bool AudioSystem::IsPlaying(AudioHandle handle) const
    {
        auto it = _oneShots.find(handle);
        if (it != _oneShots.end())
        {
            ALint state;
            alGetSourcei(it->second.source, AL_SOURCE_STATE, &state);
            return state == AL_PLAYING;
        }
        return false;
    }

    void AudioSystem::SetListenerPosition(float x, float y, float z)
    {
        // No context, no listener (an AudioListener pushes its pose again every LateUpdate)
        if (!_initialized)
        {
            return;
        }
        alListener3f(AL_POSITION, x, y, z);
    }

    void AudioSystem::SetListenerOrientation(float forwardX, float forwardY, float forwardZ,
                                              float upX, float upY, float upZ)
    {
        if (!_initialized)
        {
            return;
        }
        ALfloat orientation[] = { forwardX, forwardY, forwardZ, upX, upY, upZ };
        alListenerfv(AL_ORIENTATION, orientation);
    }

    ALuint AudioSystem::AcquireSource()
    {
        if (!_initialized)
        {
            return 0;
        }

        if (!_sourcePool.empty())
        {
            ALuint source = _sourcePool.back();
            _sourcePool.pop_back();
            return source;
        }

        // Pool empty, try to create a new source. Clear any stale error first, or an unrelated earlier
        // failure would make this look failed and leak the source it just created.
        alGetError();
        ALuint source;
        alGenSources(1, &source);
        if (alGetError() != AL_NO_ERROR)
        {
            return 0;
        }
        return source;
    }

    void AudioSystem::ReleaseSource(ALuint source)
    {
        if (source == 0)
        {
            return;
        }
        CancelScheduledStart(source);

        // After Shutdown the context is gone and the id means nothing; pooling it would hand a stale
        // id out again (aliasing a fresh source) after the next Initialize
        if (!_initialized)
        {
            return;
        }

        // Reset source state (everything AudioSource/PlayOneShot may have set)
        alSourceStop(source);
        alSourcei(source, AL_BUFFER, 0);
        alSourcef(source, AL_GAIN, 1.0f);
        alSourcef(source, AL_PITCH, 1.0f);
        alSourcei(source, AL_LOOPING, AL_FALSE);
        alSourcei(source, AL_SOURCE_RELATIVE, AL_FALSE);
        alSource3f(source, AL_POSITION, 0.0f, 0.0f, 0.0f);
        alSourcef(source, AL_ROLLOFF_FACTOR, 1.0f);
        alSourcef(source, AL_REFERENCE_DISTANCE, 1.0f);
        alSourcef(source, AL_MAX_DISTANCE, std::numeric_limits<float>::max());

        if (_sourcePool.size() < MaxPooledSources)
        {
            _sourcePool.push_back(source);
        }
        else
        {
            alDeleteSources(1, &source);
        }
    }

    std::uint32_t AudioSystem::CountPlayingInGroup(const std::string& group) const
    {
        // One-shots and AudioSource components both count (sources used to be ignored)
        std::uint32_t count = 0;
        for (const auto& [handle, oneShot] : _oneShots)
        {
            if (oneShot.group == group && IsPlaying(handle))
            {
                ++count;
            }
        }
        for (const AudioSource* source : _sources)
        {
            if (source->GetMixerGroup() == group && source->IsPlaying())
            {
                ++count;
            }
        }
        return count;
    }

    void AudioSystem::CleanupFinishedSources()
    {
        std::vector<AudioHandle> finished;

        for (const auto& [handle, oneShot] : _oneShots)
        {
            ALint state;
            alGetSourcei(oneShot.source, AL_SOURCE_STATE, &state);
            if (state == AL_STOPPED)
            {
                finished.push_back(handle);
            }
        }

        for (AudioHandle handle : finished)
        {
            ReleaseSource(_oneShots[handle].source);
            _oneShots.erase(handle); // releases the clip it kept alive
        }
    }

    void AudioSystem::RefreshGroup(const std::string& group)
    {
        if (!_initialized)
        {
            return;
        }
        for (const auto& oneShot : _oneShots | std::views::values)
        {
            if (oneShot.group == group)
            {
                alSourcef(oneShot.source, AL_GAIN, ComputeFinalVolume(oneShot.volume, group));
                alSourcef(oneShot.source, AL_PITCH, ComputeFinalPitch(oneShot.pitch, group));
            }
        }
        for (AudioSource* source : _sources)
        {
            if (source->GetMixerGroup() == group)
            {
                source->ApplyMixing();
            }
        }
    }

    float AudioSystem::ComputeFinalPitch(float sourcePitch, const std::string& group) const
    {
        // A group's pitch scales every sound in it (it used to be stored but never applied)
        const auto* g = GetMixerGroup(group);
        return ClampPitch(ClampPitch(sourcePitch) * (g ? g->settings.pitch : 1.0f));
    }

    void AudioSystem::RegisterSource(AudioSource* source)
    {
        _sources.insert(source);
    }

    void AudioSystem::UnregisterSource(AudioSource* source)
    {
        _sources.erase(source);
    }
}