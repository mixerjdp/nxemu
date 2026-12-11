// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "yuzu_audio_core/sink/sink.h"
#include "yuzu_audio_core/sink/sink_stream.h"
#include <atomic>
#include <deque>
#include <mutex>
#include <thread>

namespace AudioCore::Sink {
bool FrontendAudioEnabled();
void EnableFrontendAudio(bool enabled);
size_t ReadFrontendAudio(s16* stereo, size_t frames);

// Like Eden's libretro sink, owns no audio device and delivers mixed stereo to
// the frontend thread. A real-time consumer keeps guest completion events moving
// even while RetroArch has stopped calling retro_run (pause/menu/context reset).
class FrontendSink final : public Sink {
public:
    FrontendSink();
    ~FrontendSink() override;
    SinkStream* AcquireSinkStream(Core::System&, u32, const std::string&, StreamType) override;
    void CloseStream(SinkStream*) override;
    void CloseStreams() override;
    f32 GetDeviceVolume() const override { return device_volume; }
    void SetDeviceVolume(f32) override;
    void SetSystemVolume(f32) override;
private:
    void Consume(std::stop_token stop);
    std::mutex mutex;
    std::vector<SinkStreamPtr> streams;
    std::jthread consumer;
    f32 device_volume{1.f}, system_volume{1.f};
};
}
