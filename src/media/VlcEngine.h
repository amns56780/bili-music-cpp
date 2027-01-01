#pragma once

#include <chrono>
#include <cstdint>
#include <string>

#include "media/AppVolume.h"

namespace media {
class PcmSink;
}

// libVLC 播放内核封装。
//
// 设计取舍：不链接 vlc 的 .lib，而是运行时 LoadLibrary + GetProcAddress。
//   1) 打包时用户机器上有没有 VLC 的 SDK 都无所谓，只要有 libvlc.dll；
//   2) 可以按「程序目录/vlc → 系统安装的 VLC」顺序找内核，和 Java 版的行为一致。
// 等 UI 稳定后再换成官方头文件（include/vlc/*.h）以拿到完整结构体/事件。
class VlcEngine {
public:
    VlcEngine();
    ~VlcEngine();

    VlcEngine(const VlcEngine&) = delete;
    VlcEngine& operator=(const VlcEngine&) = delete;

    // 加载 libvlc 并创建实例；失败时 error 里是排查信息（尝试过哪些路径）
    bool init(std::string* error);
    void shutdown();

    bool ready() const { return instance_ != nullptr; }
    std::string version() const;            // 例如 "3.0.21 Vetinari"
    std::wstring libraryDir() const { return libraryDir_; }

    bool playPath(const std::wstring& path, std::string* error);                     // 本地文件
    bool playUrl(const std::string& url, const std::string& referrer,
                 const std::string& userAgent, std::string* error);                  // 网络流

    // 网络缓存范围（毫秒）：越大越抗卡顿，但拖动进度条后重新出声越慢
    void setNetworkCacheMs(int ms) { networkCacheMs_ = ms < 1000 ? 1000 : ms; }
    int networkCacheMs() const { return networkCacheMs_; }

    // 音频输出设备（WASAPI/mmdevice）：列设备、切设备（换设备在下一首/恢复时生效）
    struct AudioDevice {
        std::string id;
        std::string name;
    };
    std::vector<AudioDevice> audioOutputDevices() const;
    void setAudioOutputDevice(const std::string& id) {
        if (id != outputDeviceId_) confirmedDeviceId_.clear();
        outputDeviceId_ = id;
    }
    std::string audioOutputDevice() const { return outputDeviceId_; }
    void applyOutputDevice();  // 对当前播放器应用已选设备
    // 按设备重建整个 libvlc 实例（--mmdevice-audio-device / --aout=mmdevice）：
    // VLC 3 的 aout 在"起播前设设备"之外的场景会忽略设置，重建实例是唯一确定生效的路子。
    // 会先释放当前播放器，调用方需要重新起播。
    bool switchAudioDevice(const std::string& id);
    // 本进程音频会话实际挂在哪个设备上（空串 = 还没出声）
    std::string outputDeviceInUse() { return appVolume_.findSessionDeviceId(); }
    // 目标设备是否已经确认生效过（起播后校验通过）
    bool outputDeviceConfirmed() const {
        return !outputDeviceId_.empty() && confirmedDeviceId_ == outputDeviceId_;
    }

    // 游戏内放歌：进入 PCM 回调输出模式，把解码后的 S16/48k/立体声交给混音器；
    // nullptr = 恢复正常输出。切换后当前 player 会被释放，调用方需要重新起播当前曲目。
    bool setPcmSink(media::PcmSink* sink);
    bool pcmMode() const { return pcmSink_ != nullptr; }

    void togglePause();
    void resumeByPlay();  // 用 libvlc_media_player_play 恢复（自检对比用）
    void pause();
    void resume();
    void stop();

    bool isPlaying() const;
    bool ended() const;        // libvlc 状态 == Ended（当前曲目自然播完）
    bool userPaused() const { return pausedRequested_; }
    int64_t positionMs() const;
    int64_t lengthMs() const;
    int seekMs(int64_t ms);  // 0 成功，<0 表示当前媒体不可 seek（例如流还没拿到可 seek 的信息）

    // 倍速（VLC rate）：设置后立即作用到当前播放器；新起播/重建实例会沿用。
    bool setPlaybackRate(float rate);
    float playbackRate() const { return playbackRate_; }
    // 是否保持音调（VLC audio-time-stretch，默认 true = 只变速不变调）。
    // 该选项在 libvlc 实例创建时读取，切换会重建实例并释放当前 player，调用方需重载当前曲。
    bool setPreservePitch(bool preserve);
    bool preservePitch() const { return preservePitch_; }

    // 音量：优先走 WASAPI 应用级音量（绕开 VLC，立即生效）；不可用时回退 libvlc。
    // App 每帧调用 pumpVolume()，保证 VLC 自己重置会话音量时也能被纠正回来。
    int volume() const { return volume_; }
    void setVolume(int value);
    void pumpVolume();
    // 输出设备热切换后，把音量会话改绑到新设备并重新下发音量
    bool setVolumeDevice(const std::wstring& deviceId);

private:
    void releasePlayer();
    void cancelRateTransition();
    bool startRateTransition(float target);
    void advanceRateTransition();
    void* createLibvlcInstance(bool directSound, std::string* error);
    bool createInstance(std::string* error);
    void applyDeviceMediaOptions();  // 把设备写进 media 选项（aout 会继承）
    bool beginPlayback(std::string* error);
    bool attachPcmCallbacks(void* player, int* streamId);
    struct PcmCallbackCtx;
    static void pcmPlayCb(void* opaque, const void* samples, unsigned count, int64_t pts);
    static void pcmPauseCb(void* opaque, int64_t pts);
    static void pcmResumeCb(void* opaque, int64_t pts);
    static void pcmFlushCb(void* opaque, int64_t pts);
    static void pcmDrainCb(void* opaque);

    void* library_ = nullptr;                 // HMODULE
    void* instance_ = nullptr;                // libvlc_instance_t*
    void* media_ = nullptr;                   // libvlc_media_t*
    void* player_ = nullptr;                  // libvlc_media_player_t*
    std::wstring libraryDir_;

    struct Api;
    Api* api_ = nullptr;

    // 暂停/恢复：暂停久了再直接 set_pause(0) 容易在恢复瞬间断断续续，
    // 恢复前先 seek 到当前位置强制刷新 demux/音频输出。
    bool pausedRequested_ = false;
    std::chrono::steady_clock::time_point pausedAt_{};
    media::PcmSink* pcmSink_ = nullptr;
    bool pcmCallbacksAvailable_ = false;
    int primaryStreamId_ = -1;
    int shadowStreamId_ = -1;
    std::vector<PcmCallbackCtx*> pcmCbContexts_;
    std::string outputDeviceId_;
    int networkCacheMs_ = 5000;
    float playbackRate_ = 1.0f;
    bool preservePitch_ = true;
    bool sourceIsLocalFile_ = false;
    // 无感变速：旧速播放器继续响，后台用另一个 libvlc 实例（directsound/mmdevice 交替，
    // 音量互相独立）从当前位置以新倍速预热，再做 80ms 交叉淡变。仅默认输出+本地曲目启用。
    bool instanceIsDirectSound_ = false;
    bool rateTransitionActive_ = false;
    bool rateTransitionFading_ = false;
    bool bypassSessionVolume_ = false;  // 走影子变速后改用等效的 VLC 音量，避免和 AppVolume 双写同一会话
    int rateFadeTop_ = 100;             // 淡变起点（VLC 音量 percent，等效于 AppVolume 当前响度）
    uint64_t rateTransitionStartTick_ = 0;
    uint64_t rateFadeStartTick_ = 0;
    float rateTransitionTarget_ = 1.0f;
    // 刚切到影子时 VLC get_time/get_length 有 ~300ms 返回 0；App 进度/hasMedia 不闪回 0。
    mutable int64_t lastPositionMs_ = 0;
    mutable int64_t lastLengthMs_ = 0;
    uint64_t positionCarryUntilTick_ = 0;
    void* rateShadowPlayer_ = nullptr;
    void* rateShadowMedia_ = nullptr;
    void* rateShadowInstance_ = nullptr;

    media::AppVolume appVolume_;
    bool sessionVolumeEnabled_ = false;
    int volume_ = 80;

    // 音量：每帧读回会话 / VLC 的真实音量，只有真的不一致时才写（写才会产生可闻跳变）。
    // 旧版每 250ms 才检查一次，换曲后系统把会话音量重置回 100% 时会有最长 250ms 的炸音。
    bool volumeDirty_ = true;
    bool volumeApplied_ = false;
    int lastVlcVolume_ = -1;
    // 切换输出设备后回读校验（确认 VLC 真的换了，而不是只在界面上显示换了）
    void verifyOutputDevice();
    uint64_t deviceVerifyTick_ = 0;
    bool deviceVerifyLogged_ = false;
    int deviceVerifyAttempts_ = 0;
    uint64_t deviceWatchUntil_ = 0;   // 切换后 12 秒内每秒采样一次真实会话设备
    uint64_t deviceWatchNextTick_ = 0;
    std::string deviceWatchLast_;
    // 已经确认生效过的设备 id：确认过就不再每首歌重复核对（避免每次起播都动一下 aout）
    std::string confirmedDeviceId_;
};
