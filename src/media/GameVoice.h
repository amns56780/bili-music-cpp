#pragma once

#include <memory>
#include <string>
#include <vector>

#include "media/PcmSink.h"

namespace media {

struct AudioCaptureDevice {
    std::string id;
    std::string name;
};

struct VirtualCableStatus {
    bool renderPresent = false;   // CABLE Input（播放设备）
    bool capturePresent = false;  // 虚拟麦克风（VB-CABLE 录音端点，显示名 BILIMUSIC）
    std::string renderId;
    std::string captureId;
    std::string renderName;
    std::string captureName;
};

// 游戏内放歌的虚拟麦克风引擎：把 VLC 回调送来的音乐与（可选）实体主麦在 BiliMusic 内混音，
// 一路渲染到虚拟声卡 CABLE Input（给游戏/QQ/微信当麦克风），一路只播放音乐给本机监听。
class GameVoiceEngine : public PcmSink {
public:
    GameVoiceEngine();
    ~GameVoiceEngine() override;

    GameVoiceEngine(const GameVoiceEngine&) = delete;
    GameVoiceEngine& operator=(const GameVoiceEngine&) = delete;

    // 检测 VB-CABLE 端点（按设备名/接口名识别，兼容录音端点被改名为 BILIMUSIC 的情况）
    static VirtualCableStatus probeVirtualCable();
    // 把 VB-CABLE 录音端点的 Windows 显示名改成 newName（需要管理员权限；写端点属性）。
    static bool renameVirtualCableCapture(const std::wstring& newName, std::string* error);
    // 可选作主麦的录音设备（排除虚拟声卡端点，避免自录自放形成回环）
    static std::vector<AudioCaptureDevice> captureDevices();

    // monitorDeviceId 为空 = 系统默认输出；mixMic 为 true 时才打开并混入实体主麦
    bool start(const std::string& monitorDeviceId, const std::string& micDeviceId, bool mixMic,
               int musicPercent, int micPercent, std::string* error);
    void stop();
    bool running() const;
    bool micActive() const;

    // 监听输出设备热切换（主麦/混音模式变更由 App 重启整个引擎处理）
    bool setMonitorDevice(const std::string& deviceId, std::string* error);
    void setMusicPercent(int percent);
    void setMicPercent(int percent);

    // PcmSink
    int addStream() override;
    void removeStream(int streamId) override;
    void pushPcm(int streamId, const int16_t* samples, unsigned frameCount) override;
    void flushStream(int streamId) override;
    void setStreamGain(int streamId, float gain) override;
    void drainStream(int streamId) override;
    void setPaused(bool paused) override;
    bool allDrained() override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace media
