#pragma once

#include <string>

namespace media {

// 本地音频文件（含整首缓存 .m4s）自动识别的音质信息；只读文件头，不解码音频。
struct LocalAudioInfo {
    bool recognized = false;
    std::string codec;   // FLAC / ALAC / MP3 / AAC / WAV ...
    bool lossless = false;
    int sampleRate = 0;
    int channels = 0;
    int bitDepth = 0;
    int bitrateKbps = 0;
    long long durationMs = 0;
};

// knownDurationMs：歌单记录的时长，用于 fMP4 等缺少总时长字段的缓存文件估算码率。
LocalAudioInfo probeLocalAudioFile(const std::wstring& path, long long knownDurationMs = 0);

// 播放条胶囊上的短标签（FLAC / Hi-Res / 24bit / 320K / 本地），详情放在悬停提示里。
std::string localAudioBadgeLabel(const LocalAudioInfo& info);
std::string localAudioTooltip(const LocalAudioInfo& info, bool cached);

}  // namespace media