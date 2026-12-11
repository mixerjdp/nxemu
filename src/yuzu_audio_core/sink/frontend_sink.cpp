// SPDX-License-Identifier: GPL-3.0-or-later
#include "frontend_sink.h"
#include <algorithm>
#include <array>
#include <chrono>

namespace AudioCore::Sink {
namespace {
std::atomic<bool> enabled{};
std::mutex output_mutex;
std::deque<s16> output;
constexpr size_t block_frames = 240;
class Stream final : public SinkStream {
public:
    Stream(Core::System& system, StreamType type) : SinkStream(system, type) {}
    void Start(bool) override { paused = false; }
    void Stop() override { SignalPause(); std::scoped_lock lock{mutex}; }
    void ClearQueue() override { std::scoped_lock lock{mutex}; SinkStream::ClearQueue(); }
    void Pull(std::span<s16> data) {
        std::scoped_lock lock{mutex};
        if (paused) return;
        if (type == StreamType::In) ProcessAudioIn(data, block_frames);
        else ProcessAudioOutAndRender(data, block_frames);
    }
private:
    std::mutex mutex;
};
}
bool FrontendAudioEnabled() { return enabled.load(std::memory_order_acquire); }
void EnableFrontendAudio(bool active) {
    enabled.store(active, std::memory_order_release);
    std::scoped_lock lock{output_mutex}; output.clear();
}
size_t ReadFrontendAudio(s16* data, size_t frames) {
    std::scoped_lock lock{output_mutex};
    frames = std::min(frames, output.size() / 2);
    for (size_t i = 0; i < frames * 2; ++i) { data[i] = output.front(); output.pop_front(); }
    return frames;
}
FrontendSink::FrontendSink() : consumer([this](std::stop_token stop) { Consume(stop); }) {}
FrontendSink::~FrontendSink() {
    consumer.request_stop();
    if (consumer.joinable()) consumer.join();
    CloseStreams();
}
SinkStream* FrontendSink::AcquireSinkStream(Core::System& system, u32 channels,
    const std::string&, StreamType type) {
    std::scoped_lock lock{mutex};
    auto stream = std::make_unique<Stream>(system, type);
    stream->SetSystemChannels(channels);
    stream->SetDeviceVolume(device_volume);
    stream->SetSystemVolume(system_volume);
    auto* result = stream.get(); streams.push_back(std::move(stream)); return result;
}
void FrontendSink::CloseStream(SinkStream* stream) {
    std::scoped_lock lock{mutex};
    std::erase_if(streams, [stream](const auto& item) { return item.get() == stream; });
}
void FrontendSink::CloseStreams() { std::scoped_lock lock{mutex}; streams.clear(); }
void FrontendSink::SetDeviceVolume(f32 volume) {
    std::scoped_lock lock{mutex}; device_volume = volume;
    for (auto& stream : streams) stream->SetDeviceVolume(volume);
}
void FrontendSink::SetSystemVolume(f32 volume) {
    std::scoped_lock lock{mutex}; system_volume = volume;
    for (auto& stream : streams) stream->SetSystemVolume(volume);
}
void FrontendSink::Consume(std::stop_token stop) {
    auto next = std::chrono::steady_clock::now();
    while (!stop.stop_requested()) {
        next += std::chrono::milliseconds(5);
        std::this_thread::sleep_until(next);
        std::array<int32_t, block_frames * 2> mixed{};
        bool has_output = false;
        {
            std::scoped_lock lock{mutex};
            for (auto& stream : streams) {
                std::array<s16, block_frames * 2> block{};
                static_cast<Stream*>(stream.get())->Pull(block);
                if (stream->GetType() != StreamType::In) {
                    has_output = true;
                    for (size_t i = 0; i < block.size(); ++i) mixed[i] += block[i];
                }
            }
        }
        if (has_output && FrontendAudioEnabled()) {
            std::scoped_lock lock{output_mutex};
            for (auto sample : mixed) output.push_back(static_cast<s16>(std::clamp(sample, -32768, 32767)));
            // Bounded latency after a pause: keep at most 100 ms, never old seconds of audio.
            while (output.size() > 4800 * 2) output.pop_front();
        }
        next = std::max(next, std::chrono::steady_clock::now() - std::chrono::milliseconds(50));
    }
}
}
