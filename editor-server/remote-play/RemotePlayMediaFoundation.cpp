// H.264 through Media Foundation, the Windows side of the play stream's encoders (RemotePlayCodecs.hpp). The system's
// encoder transforms (MFTs) are asked for in order: the GPU's hardware encoder (asynchronous: it says when it wants a
// frame and when one is ready, through its event queue), then Microsoft's software encoder (synchronous). Either is set
// up for a stream a person plays: baseline profile, no B-frames, low-latency mode, constant bit rate, a keyframe every
// keyframeInterval frames and whenever one is asked for. What comes out is Annex B; a keyframe that comes without its
// sequence and picture parameter sets gets the output type's sequence header in front, so a decoder can start at any
// keyframe (WebCodecs reads the profile from the SPS).
//
// The environment variable N2_PLAY_STREAM_ENCODER=software skips the hardware encoders (to compare, or to get round a
// driver that misbehaves).
#ifdef _WIN32

#include "RemotePlayCodecs.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <strmif.h>
#include <wrl/client.h>
// The CODECAPI_* GUIDs are defined here (and only here) rather than taken from a library
#include <initguid.h>
#include <codecapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <format>
#include <mutex>

namespace N2Engine::RemotePlay
{
    namespace
    {
        using Microsoft::WRL::ComPtr;

        std::string HrText(const HRESULT hr)
        {
            return std::format("0x{:08X}", static_cast<uint32_t>(hr));
        }

        /// RGBA8 (alpha ignored) to NV12 in BT.601 limited range: Y, then U and V interleaved, each chroma sample the
        /// average of its 2x2 block (the same arithmetic as RgbaToI420)
        void RgbaToNv12(const std::span<const uint8_t> rgba, const uint32_t width, const uint32_t height,
                        std::vector<uint8_t> &out)
        {
            out.resize(static_cast<size_t>(width) * height * 3 / 2);
            uint8_t *const y = out.data();
            uint8_t *const uv = out.data() + static_cast<size_t>(width) * height;
            const auto luma = [](const int r, const int g, const int b)
            { return static_cast<uint8_t>(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16); };
            for (uint32_t row = 0; row < height; row += 2)
            {
                const uint8_t *top = rgba.data() + static_cast<size_t>(row) * width * 4;
                const uint8_t *bottom = top + static_cast<size_t>(width) * 4;
                uint8_t *yTop = y + static_cast<size_t>(row) * width;
                uint8_t *yBottom = yTop + width;
                uint8_t *chroma = uv + static_cast<size_t>(row / 2) * width;
                for (uint32_t column = 0; column < width; column += 2)
                {
                    const uint8_t *a = top + static_cast<size_t>(column) * 4;
                    const uint8_t *b = bottom + static_cast<size_t>(column) * 4;
                    yTop[column] = luma(a[0], a[1], a[2]);
                    yTop[column + 1] = luma(a[4], a[5], a[6]);
                    yBottom[column] = luma(b[0], b[1], b[2]);
                    yBottom[column + 1] = luma(b[4], b[5], b[6]);
                    const int r = (a[0] + a[4] + b[0] + b[4] + 2) / 4;
                    const int g = (a[1] + a[5] + b[1] + b[5] + 2) / 4;
                    const int bl = (a[2] + a[6] + b[2] + b[6] + 2) / 4;
                    chroma[column] = static_cast<uint8_t>(((-38 * r - 74 * g + 112 * bl + 128) >> 8) + 128);
                    chroma[column + 1] = static_cast<uint8_t>(((112 * r - 94 * g - 18 * bl + 128) >> 8) + 128);
                }
            }
        }

        /// The NAL unit types in an Annex B access unit
        std::vector<int> NalTypes(const std::span<const uint8_t> data)
        {
            std::vector<int> types;
            for (size_t i = 0; i + 3 < data.size(); ++i)
            {
                if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1)
                {
                    types.push_back(data[i + 3] & 0x1F);
                    i += 3;
                }
            }
            return types;
        }

        bool Contains(const std::vector<int> &types, const int type)
        {
            return std::ranges::find(types, type) != types.end();
        }

        /// A hardware encoder's events (METransformNeedInput, METransformHaveOutput), queued from Media Foundation's
        /// own thread. Reference counted as COM wants: Media Foundation holds it while a BeginGetEvent is pending
        class EventPump final : public IMFAsyncCallback
        {
        public:
            explicit EventPump(ComPtr<IMFMediaEventGenerator> generator) : _generator(std::move(generator)) {}

            STDMETHODIMP QueryInterface(REFIID riid, void **object) override
            {
                if (object == nullptr)
                {
                    return E_POINTER;
                }
                if (riid == __uuidof(IUnknown) || riid == __uuidof(IMFAsyncCallback))
                {
                    *object = static_cast<IMFAsyncCallback *>(this);
                    AddRef();
                    return S_OK;
                }
                *object = nullptr;
                return E_NOINTERFACE;
            }
            STDMETHODIMP_(ULONG) AddRef() override { return ++_references; }
            STDMETHODIMP_(ULONG) Release() override
            {
                const ULONG left = --_references;
                if (left == 0)
                {
                    delete this;
                }
                return left;
            }
            STDMETHODIMP GetParameters(DWORD *, DWORD *) override { return E_NOTIMPL; }

            STDMETHODIMP Invoke(IMFAsyncResult *result) override
            {
                ComPtr<IMFMediaEvent> event;
                HRESULT hr = _generator->EndGetEvent(result, &event);
                MediaEventType type = MEUnknown;
                HRESULT status = S_OK;
                if (SUCCEEDED(hr))
                {
                    event->GetType(&type);
                    event->GetStatus(&status);
                }
                bool again = false;
                {
                    const std::lock_guard lock(_mutex);
                    if (FAILED(hr))
                    {
                        // MF_E_SHUTDOWN once the encoder is shut down: the end, not a failure
                        if (hr != MF_E_SHUTDOWN && SUCCEEDED(_failure))
                        {
                            _failure = hr;
                        }
                    }
                    else if (FAILED(status))
                    {
                        _failure = status;
                    }
                    else
                    {
                        _events.push_back(type);
                        again = !_stopped;
                    }
                }
                _wake.notify_all();
                if (again)
                {
                    hr = _generator->BeginGetEvent(this, nullptr);
                    if (FAILED(hr) && hr != MF_E_SHUTDOWN)
                    {
                        const std::lock_guard lock(_mutex);
                        _failure = hr;
                        _wake.notify_all();
                    }
                }
                return S_OK;
            }

            HRESULT Start() { return _generator->BeginGetEvent(this, nullptr); }

            void Stop()
            {
                const std::lock_guard lock(_mutex);
                _stopped = true;
            }

            /// The next event, waiting at most `wait`; MEUnknown when none came. A failure of the encoder is its HRESULT
            std::expected<MediaEventType, HRESULT> Next(const std::chrono::milliseconds wait)
            {
                std::unique_lock lock(_mutex);
                _wake.wait_for(lock, wait, [this] { return !_events.empty() || FAILED(_failure); });
                if (FAILED(_failure))
                {
                    return std::unexpected(_failure);
                }
                if (_events.empty())
                {
                    return MEUnknown;
                }
                const MediaEventType type = _events.front();
                _events.pop_front();
                return type;
            }

        private:
            ~EventPump() = default;

            std::atomic<ULONG> _references{1};
            ComPtr<IMFMediaEventGenerator> _generator;
            std::mutex _mutex;
            std::condition_variable _wake;
            std::deque<MediaEventType> _events;
            HRESULT _failure = S_OK;
            bool _stopped = false;
        };

        class MediaFoundationH264Encoder final : public VideoEncoder
        {
        public:
            explicit MediaFoundationH264Encoder(const VideoSettings &settings) : _settings(settings) {}

            ~MediaFoundationH264Encoder() override
            {
                if (_transform)
                {
                    _transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
                }
                Reset();
                if (_started)
                {
                    MFShutdown();
                }
            }

            std::optional<std::string> Open()
            {
                // Media Foundation's objects are free-threaded; a thread that is already single-threaded keeps that
                const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (FAILED(com) && com != RPC_E_CHANGED_MODE)
                {
                    return "Media Foundation: COM didn't start (" + HrText(com) + ")";
                }
                if (const HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_LITE); FAILED(hr))
                {
                    return "Media Foundation didn't start (" + HrText(hr) + "): is this an N edition of Windows without "
                           "the Media Feature Pack?";
                }
                _started = true;

                const char *choice = std::getenv("N2_PLAY_STREAM_ENCODER");
                const bool softwareOnly = choice != nullptr && std::string_view(choice) == "software";
                std::vector<std::string> tried;
                if (!softwareOnly && TryEncoders(MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, tried))
                {
                    return std::nullopt;
                }
                if (TryEncoders(MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER, tried))
                {
                    return std::nullopt;
                }
                std::string why = "No H.264 encoder of Media Foundation takes this stream";
                for (const std::string &attempt : tried)
                {
                    why += "; " + attempt;
                }
                if (tried.empty())
                {
                    why += " (none is installed: an N edition of Windows needs the Media Feature Pack)";
                }
                return why;
            }

            std::expected<EncodedFrame, std::string> Encode(const std::span<const uint8_t> rgba,
                                                            const bool forceKeyframe) override
            {
                if (rgba.size() != static_cast<size_t>(_settings.width) * _settings.height * 4)
                {
                    return std::unexpected(std::format("The frame has {} bytes; {}x{} RGBA is {}", rgba.size(),
                                                       _settings.width, _settings.height,
                                                       static_cast<size_t>(_settings.width) * _settings.height * 4));
                }
                RgbaToNv12(rgba, _settings.width, _settings.height, _nv12);
                auto sample = InputSample();
                if (!sample)
                {
                    return std::unexpected(sample.error());
                }
                if ((forceKeyframe || _frameIndex == 0) && _codecApi)
                {
                    VARIANT value{};
                    value.vt = VT_UI4;
                    value.ulVal = 1;
                    _codecApi->SetValue(&CODECAPI_AVEncVideoForceKeyFrame, &value);
                }
                ++_frameIndex;
                const auto fed = _pump != nullptr ? FeedAsync(*sample) : FeedSync(*sample);
                if (!fed)
                {
                    return std::unexpected(fed.error());
                }
                if (_ready.empty())
                {
                    return EncodedFrame{};
                }
                EncodedFrame frame = std::move(_ready.front());
                _ready.pop_front();
                return frame;
            }

            [[nodiscard]] const VideoSettings &Settings() const override { return _settings; }
            [[nodiscard]] std::string Implementation() const override { return _name; }

        private:
            bool TryEncoders(const UINT32 flags, std::vector<std::string> &tried)
            {
                MFT_REGISTER_TYPE_INFO input{MFMediaType_Video, MFVideoFormat_NV12};
                MFT_REGISTER_TYPE_INFO output{MFMediaType_Video, MFVideoFormat_H264};
                IMFActivate **activates = nullptr;
                UINT32 count = 0;
                if (FAILED(MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, &input, &output, &activates, &count)))
                {
                    return false;
                }
                bool chosen = false;
                for (UINT32 i = 0; i < count; ++i)
                {
                    if (!chosen)
                    {
                        if (const auto error = Configure(activates[i], (flags & MFT_ENUM_FLAG_HARDWARE) != 0))
                        {
                            tried.push_back(*error);
                            Reset();
                        }
                        else
                        {
                            chosen = true;
                        }
                    }
                    activates[i]->Release();
                }
                CoTaskMemFree(activates);
                return chosen;
            }

            void Reset()
            {
                if (_pump != nullptr)
                {
                    _pump->Stop();
                }
                if (_transform)
                {
                    ComPtr<IMFShutdown> shutdown;
                    if (SUCCEEDED(_transform.As(&shutdown)))
                    {
                        shutdown->Shutdown();
                    }
                }
                if (_activate)
                {
                    _activate->ShutdownObject();
                }
                if (_pump != nullptr)
                {
                    _pump->Release();
                    _pump = nullptr;
                }
                _codecApi.Reset();
                _transform.Reset();
                _activate.Reset();
            }

            std::optional<std::string> Configure(IMFActivate *activate, const bool hardware)
            {
                _name = hardware ? "hardware H.264 encoder" : "software H.264 encoder";
                {
                    LPWSTR friendly = nullptr;
                    UINT32 length = 0;
                    if (SUCCEEDED(activate->GetAllocatedString(MFT_FRIENDLY_NAME_Attribute, &friendly, &length)))
                    {
                        const int bytes = WideCharToMultiByte(CP_UTF8, 0, friendly, static_cast<int>(length), nullptr, 0,
                                                              nullptr, nullptr);
                        std::string utf8(static_cast<size_t>(std::max(bytes, 0)), '\0');
                        WideCharToMultiByte(CP_UTF8, 0, friendly, static_cast<int>(length), utf8.data(), bytes, nullptr,
                                            nullptr);
                        CoTaskMemFree(friendly);
                        _name = utf8 + (hardware ? " (hardware)" : " (software)");
                    }
                }
                const auto failed = [this](const char *step, const HRESULT hr)
                { return std::format("{}: {} failed ({})", _name, step, HrText(hr)); };

                _activate = activate;
                HRESULT hr = activate->ActivateObject(IID_PPV_ARGS(&_transform));
                if (FAILED(hr))
                {
                    return failed("activating it", hr);
                }
                ComPtr<IMFAttributes> attributes;
                bool async = false;
                if (SUCCEEDED(_transform->GetAttributes(&attributes)) && attributes)
                {
                    async = MFGetAttributeUINT32(attributes.Get(), MF_TRANSFORM_ASYNC, FALSE) != FALSE;
                    if (async)
                    {
                        hr = attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
                        if (FAILED(hr))
                        {
                            return failed("unlocking its asynchronous mode", hr);
                        }
                    }
                    attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
                }

                DWORD inputs = 0;
                DWORD outputs = 0;
                if (SUCCEEDED(_transform->GetStreamCount(&inputs, &outputs)) && (inputs != 1 || outputs != 1))
                {
                    return std::format("{}: it has {} inputs and {} outputs, not one of each", _name, inputs, outputs);
                }
                hr = _transform->GetStreamIDs(1, &_inputStream, 1, &_outputStream);
                if (hr == E_NOTIMPL)
                {
                    _inputStream = 0;
                    _outputStream = 0;
                }
                else if (FAILED(hr))
                {
                    return failed("asking its stream ids", hr);
                }

                // Before the media types: some encoders take their rate control only then
                if (SUCCEEDED(_transform.As(&_codecApi)))
                {
                    const auto set = [this](const GUID &api, const ULONG number)
                    {
                        VARIANT value{};
                        value.vt = VT_UI4;
                        value.ulVal = number;
                        _codecApi->SetValue(&api, &value);
                    };
                    VARIANT on{};
                    on.vt = VT_BOOL;
                    on.boolVal = VARIANT_TRUE;
                    _codecApi->SetValue(&CODECAPI_AVLowLatencyMode, &on);
                    set(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
                    set(CODECAPI_AVEncCommonMeanBitRate, _settings.bitrateKbps * 1000);
                    set(CODECAPI_AVEncMPVGOPSize, _settings.keyframeInterval);
                    set(CODECAPI_AVEncMPVDefaultBPictureCount, 0);
                }

                ComPtr<IMFMediaType> outputType;
                MFCreateMediaType(&outputType);
                outputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                outputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
                outputType->SetUINT32(MF_MT_AVG_BITRATE, _settings.bitrateKbps * 1000);
                MFSetAttributeSize(outputType.Get(), MF_MT_FRAME_SIZE, _settings.width, _settings.height);
                MFSetAttributeRatio(outputType.Get(), MF_MT_FRAME_RATE, _settings.fps, 1);
                MFSetAttributeRatio(outputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
                outputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
                outputType->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Base);
                hr = _transform->SetOutputType(_outputStream, outputType.Get(), 0);
                if (FAILED(hr))
                {
                    return failed(std::format("taking {}x{} at {} fps", _settings.width, _settings.height,
                                              _settings.fps).c_str(),
                                  hr);
                }

                ComPtr<IMFMediaType> inputType;
                MFCreateMediaType(&inputType);
                inputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
                inputType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
                MFSetAttributeSize(inputType.Get(), MF_MT_FRAME_SIZE, _settings.width, _settings.height);
                MFSetAttributeRatio(inputType.Get(), MF_MT_FRAME_RATE, _settings.fps, 1);
                MFSetAttributeRatio(inputType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
                inputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
                hr = _transform->SetInputType(_inputStream, inputType.Get(), 0);
                if (FAILED(hr))
                {
                    return failed("taking NV12 frames", hr);
                }

                MFT_OUTPUT_STREAM_INFO info{};
                hr = _transform->GetOutputStreamInfo(_outputStream, &info);
                if (FAILED(hr))
                {
                    return failed("describing its output", hr);
                }
                _providesSamples = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES |
                                                    MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
                _outputSize = std::max<DWORD>(info.cbSize, _settings.width * _settings.height * 3 / 2);

                if (async)
                {
                    ComPtr<IMFMediaEventGenerator> generator;
                    hr = _transform.As(&generator);
                    if (FAILED(hr))
                    {
                        return failed("reaching its event queue", hr);
                    }
                    _pump = new EventPump(generator);
                    hr = _pump->Start();
                    if (FAILED(hr))
                    {
                        return failed("listening to its events", hr);
                    }
                }
                hr = _transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
                if (SUCCEEDED(hr))
                {
                    hr = _transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
                }
                if (FAILED(hr))
                {
                    return failed("starting to stream", hr);
                }
                return std::nullopt;
            }

            std::expected<ComPtr<IMFSample>, std::string> InputSample()
            {
                ComPtr<IMFMediaBuffer> buffer;
                HRESULT hr = MFCreateMemoryBuffer(static_cast<DWORD>(_nv12.size()), &buffer);
                BYTE *bytes = nullptr;
                if (SUCCEEDED(hr))
                {
                    hr = buffer->Lock(&bytes, nullptr, nullptr);
                }
                if (FAILED(hr))
                {
                    return std::unexpected("Media Foundation: no buffer for a frame (" + HrText(hr) + ")");
                }
                std::memcpy(bytes, _nv12.data(), _nv12.size());
                buffer->Unlock();
                buffer->SetCurrentLength(static_cast<DWORD>(_nv12.size()));
                ComPtr<IMFSample> sample;
                MFCreateSample(&sample);
                sample->AddBuffer(buffer.Get());
                const LONGLONG duration = 10'000'000LL / _settings.fps;
                sample->SetSampleTime(static_cast<LONGLONG>(_frameIndex) * duration);
                sample->SetSampleDuration(duration);
                return sample;
            }

            /// The software encoder: in, then everything it has
            std::expected<void, std::string> FeedSync(const ComPtr<IMFSample> &sample)
            {
                HRESULT hr = _transform->ProcessInput(_inputStream, sample.Get(), 0);
                if (hr == MF_E_NOTACCEPTING)
                {
                    if (auto drained = DrainAll(); !drained)
                    {
                        return drained;
                    }
                    hr = _transform->ProcessInput(_inputStream, sample.Get(), 0);
                }
                if (FAILED(hr))
                {
                    return std::unexpected(std::format("{} refused a frame ({})", _name, HrText(hr)));
                }
                return DrainAll();
            }

            std::expected<void, std::string> DrainAll()
            {
                for (;;)
                {
                    auto got = DrainOne();
                    if (!got)
                    {
                        return std::unexpected(got.error());
                    }
                    if (!*got)
                    {
                        return {};
                    }
                }
            }

            /// The hardware encoder: wait until it wants a frame, give it, then wait briefly for what it makes
            std::expected<void, std::string> FeedAsync(const ComPtr<IMFSample> &sample)
            {
                using namespace std::chrono;
                const auto handle = [this](const MediaEventType type) -> std::expected<void, std::string>
                {
                    if (type == METransformNeedInput)
                    {
                        ++_wanted;
                    }
                    else if (type == METransformHaveOutput)
                    {
                        if (auto got = DrainOne(); !got)
                        {
                            return std::unexpected(got.error());
                        }
                    }
                    return {};
                };
                const auto failure = [this](const HRESULT hr)
                { return std::format("{} failed ({})", _name, HrText(hr)); };

                const auto inputDeadline = steady_clock::now() + seconds(2);
                while (_wanted == 0)
                {
                    const auto left = duration_cast<milliseconds>(inputDeadline - steady_clock::now());
                    if (left.count() <= 0)
                    {
                        return std::unexpected(_name + " stopped asking for frames");
                    }
                    auto event = _pump->Next(left);
                    if (!event)
                    {
                        return std::unexpected(failure(event.error()));
                    }
                    if (auto handled = handle(*event); !handled)
                    {
                        return handled;
                    }
                }
                const size_t before = _ready.size();
                const HRESULT hr = _transform->ProcessInput(_inputStream, sample.Get(), 0);
                if (FAILED(hr))
                {
                    return std::unexpected(std::format("{} refused a frame ({})", _name, HrText(hr)));
                }
                --_wanted;

                // Its picture usually comes at once. An encoder that keeps one frame back would make every call wait
                // out the deadline, so after it once did, only what is already there is taken
                const auto outputDeadline = steady_clock::now() + (_lagging ? milliseconds(0) : milliseconds(50));
                while (_ready.size() == before)
                {
                    const auto left = duration_cast<milliseconds>(outputDeadline - steady_clock::now());
                    auto event = _pump->Next(std::max(left, milliseconds(0)));
                    if (!event)
                    {
                        return std::unexpected(failure(event.error()));
                    }
                    if (*event == MEUnknown)
                    {
                        _lagging = true;
                        break;
                    }
                    if (auto handled = handle(*event); !handled)
                    {
                        return handled;
                    }
                }
                if (_ready.size() > before)
                {
                    _lagging = false;
                }
                return {};
            }

            /// One output, if there is one: false when the encoder wants more input first
            std::expected<bool, std::string> DrainOne()
            {
                MFT_OUTPUT_DATA_BUFFER output{};
                output.dwStreamID = _outputStream;
                ComPtr<IMFSample> ours;
                if (!_providesSamples)
                {
                    ComPtr<IMFMediaBuffer> buffer;
                    if (FAILED(MFCreateMemoryBuffer(_outputSize, &buffer)) || FAILED(MFCreateSample(&ours)))
                    {
                        return std::unexpected("Media Foundation: no buffer for an encoded frame");
                    }
                    ours->AddBuffer(buffer.Get());
                    output.pSample = ours.Get();
                }
                DWORD status = 0;
                HRESULT hr = _transform->ProcessOutput(0, 1, &output, &status);
                if (output.pEvents != nullptr)
                {
                    output.pEvents->Release();
                }
                ComPtr<IMFSample> theirs;
                if (_providesSamples && output.pSample != nullptr)
                {
                    theirs.Attach(output.pSample);
                }
                if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT)
                {
                    return false;
                }
                if (hr == MF_E_TRANSFORM_STREAM_CHANGE)
                {
                    // The encoder changed its output type (some do once it starts): take what it offers now
                    ComPtr<IMFMediaType> type;
                    hr = _transform->GetOutputAvailableType(_outputStream, 0, &type);
                    if (SUCCEEDED(hr))
                    {
                        hr = _transform->SetOutputType(_outputStream, type.Get(), 0);
                    }
                    if (FAILED(hr))
                    {
                        return std::unexpected(std::format("{} changed its output and didn't take it back ({})", _name,
                                                           HrText(hr)));
                    }
                    _sequenceHeader.clear();
                    return true;
                }
                if (FAILED(hr))
                {
                    return std::unexpected(std::format("{} failed to give a frame ({})", _name, HrText(hr)));
                }
                IMFSample *sample = _providesSamples ? theirs.Get() : ours.Get();
                if (sample == nullptr)
                {
                    return true;
                }
                ComPtr<IMFMediaBuffer> buffer;
                if (FAILED(sample->ConvertToContiguousBuffer(&buffer)))
                {
                    return std::unexpected(_name + ": an encoded frame couldn't be read");
                }
                BYTE *bytes = nullptr;
                DWORD length = 0;
                if (FAILED(buffer->Lock(&bytes, nullptr, &length)))
                {
                    return std::unexpected(_name + ": an encoded frame couldn't be read");
                }
                EncodedFrame frame;
                frame.data.assign(bytes, bytes + length);
                buffer->Unlock();
                const std::vector<int> types = NalTypes(frame.data);
                frame.keyframe = Contains(types, 5) || MFGetAttributeUINT32(sample, MFSampleExtension_CleanPoint, FALSE);
                if (frame.keyframe && !Contains(types, 7))
                {
                    const std::vector<uint8_t> &header = SequenceHeader();
                    frame.data.insert(frame.data.begin(), header.begin(), header.end());
                }
                if (!frame.data.empty())
                {
                    _ready.push_back(std::move(frame));
                }
                return true;
            }

            /// The SPS and PPS of the current output type, Annex B
            const std::vector<uint8_t> &SequenceHeader()
            {
                if (_sequenceHeader.empty())
                {
                    ComPtr<IMFMediaType> type;
                    UINT32 size = 0;
                    if (SUCCEEDED(_transform->GetOutputCurrentType(_outputStream, &type)) &&
                        SUCCEEDED(type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &size)) && size > 0)
                    {
                        _sequenceHeader.resize(size);
                        if (FAILED(type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, _sequenceHeader.data(), size, &size)))
                        {
                            _sequenceHeader.clear();
                        }
                    }
                }
                return _sequenceHeader;
            }

            VideoSettings _settings;
            std::string _name;
            bool _started = false;
            ComPtr<IMFActivate> _activate;
            ComPtr<IMFTransform> _transform;
            ComPtr<ICodecAPI> _codecApi;
            EventPump *_pump = nullptr;
            DWORD _inputStream = 0;
            DWORD _outputStream = 0;
            bool _providesSamples = false;
            DWORD _outputSize = 0;
            std::vector<uint8_t> _nv12;
            std::vector<uint8_t> _sequenceHeader;
            std::deque<EncodedFrame> _ready;
            uint64_t _frameIndex = 0;
            int _wanted = 0;
            bool _lagging = false;
        };
    }

    std::expected<std::unique_ptr<VideoEncoder>, std::string> CreateMediaFoundationH264Encoder(const VideoSettings &settings)
    {
        auto encoder = std::make_unique<MediaFoundationH264Encoder>(settings);
        if (const auto error = encoder->Open())
        {
            return std::unexpected(*error);
        }
        return encoder;
    }
}

#endif
