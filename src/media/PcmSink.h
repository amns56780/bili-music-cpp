#pragma once

#include <cstdint>

namespace media {

// VlcEngine 在“游戏内放歌”模式下把解码后的 PCM（48kHz / 立体声 / S16）送进混音器。
// 回调来自 libVLC 的音频线程，实现必须线程安全。
class PcmSink {
public:
    virtual ~PcmSink() = default;
    virtual int addStream() = 0;
    virtual void removeStream(int streamId) = 0;
    virtual void pushPcm(int streamId, const int16_t* samples, unsigned frameCount) = 0;
    virtual void flushStream(int streamId) = 0;
    virtual void setStreamGain(int streamId, float gain) = 0;
    virtual void drainStream(int streamId) = 0;
    virtual void setPaused(bool paused) = 0;
    virtual bool allDrained() = 0;
};

}  // namespace media
