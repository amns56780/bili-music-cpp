#include "media/AudioFileInfo.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace media {

namespace {

uint16_t be16(const uint8_t* p) { return (uint16_t)((p[0] << 8) | p[1]); }
uint32_t be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}
uint64_t be64(const uint8_t* p) {
    return ((uint64_t)be32(p) << 32) | (uint64_t)be32(p + 4);
}
uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
bool fourccIs(const uint8_t* p, const char* tag) { return std::memcmp(p, tag, 4) == 0; }

class FileReader {
public:
    explicit FileReader(const std::wstring& path) {
        handle_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle_ != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER size{};
            if (GetFileSizeEx(handle_, &size)) size_ = (uint64_t)size.QuadPart;
        }
    }
    ~FileReader() {
        if (handle_ != INVALID_HANDLE_VALUE) CloseHandle(handle_);
    }
    FileReader(const FileReader&) = delete;
    FileReader& operator=(const FileReader&) = delete;

    bool ok() const { return handle_ != INVALID_HANDLE_VALUE; }
    uint64_t size() const { return size_; }
    size_t read(uint64_t offset, void* buffer, size_t length) const {
        if (!ok() || offset >= size_ || length == 0) return 0;
        if (offset + length > size_) length = (size_t)(size_ - offset);
        LARGE_INTEGER pos{};
        pos.QuadPart = (LONGLONG)offset;
        if (!SetFilePointerEx(handle_, pos, nullptr, FILE_BEGIN)) return 0;
        DWORD got = 0;
        if (!ReadFile(handle_, buffer, (DWORD)length, &got, nullptr)) return 0;
        return (size_t)got;
    }
    std::vector<uint8_t> readVec(uint64_t offset, size_t length) const {
        std::vector<uint8_t> out(length, 0);
        const size_t got = read(offset, out.data(), length);
        out.resize(got);
        return out;
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    uint64_t size_ = 0;
};

uint64_t id3v2TotalSize(const uint8_t* header) {
    if (std::memcmp(header, "ID3", 3) != 0) return 0;
    const uint64_t body = ((uint64_t)(header[6] & 0x7F) << 21) | ((uint64_t)(header[7] & 0x7F) << 14) |
                          ((uint64_t)(header[8] & 0x7F) << 7) | (uint64_t)(header[9] & 0x7F);
    return 10 + body + ((header[5] & 0x10) != 0 ? 10 : 0);
}

bool parseStreamInfo(const uint8_t* p, size_t length, LocalAudioInfo* info) {
    if (length < 34) return false;
    const uint64_t packed = be64(p + 10);
    const int rate = (int)((packed >> 44) & 0xFFFFF);
    const int channels = (int)((packed >> 41) & 0x7) + 1;
    const int bits = (int)((packed >> 36) & 0x1F) + 1;
    const uint64_t totalSamples = packed & 0xFFFFFFFFFULL;
    if (rate <= 0) return false;
    info->sampleRate = rate;
    info->channels = channels;
    info->bitDepth = bits;
    info->durationMs = (long long)(totalSamples * 1000ULL / (uint64_t)rate);
    return true;
}

void fillBitrateFromSize(LocalAudioInfo* info, uint64_t fileSize, long long fallbackDurationMs) {
    if (info->durationMs <= 0) info->durationMs = fallbackDurationMs;
    if (info->bitrateKbps <= 0 && info->durationMs > 0 && fileSize > 0) {
        info->bitrateKbps = (int)std::lround((double)fileSize * 8.0 / (double)info->durationMs);
    }
}

bool parseFlac(const FileReader& file, LocalAudioInfo* info) {
    uint64_t offset = 0;
    uint8_t head[64] = {};
    size_t got = file.read(0, head, sizeof(head));
    if (got >= 10) offset = id3v2TotalSize(head);
    uint8_t prefix[8] = {};
    if (file.read(offset, prefix, sizeof(prefix)) < 8) return false;
    if (std::memcmp(prefix, "fLaC", 4) != 0) return false;
    const int blockType = prefix[4] & 0x7F;
    const size_t blockLength = ((size_t)prefix[5] << 16) | ((size_t)prefix[6] << 8) | prefix[7];
    if (blockType != 0 || blockLength < 34) return false;
    uint8_t streamInfo[34] = {};
    if (file.read(offset + 8, streamInfo, sizeof(streamInfo)) < 34) return false;
    info->recognized = true;
    info->codec = "FLAC";
    info->lossless = true;
    parseStreamInfo(streamInfo, sizeof(streamInfo), info);
    fillBitrateFromSize(info, file.size(), 0);
    return true;
}

struct Mp3Frame {
    int bitrateKbps = 0;
    int sampleRate = 0;
    int channels = 0;
    int version = 1;  // 1 / 2 / 25
    int layer = 3;    // 1 / 2 / 3
    size_t frameLength = 0;
};

bool parseMp3FrameHeader(const uint8_t* b, Mp3Frame* out) {
    if (b[0] != 0xFF || (b[1] & 0xE0) != 0xE0) return false;
    const int versionBits = (b[1] >> 3) & 0x3;
    const int layerBits = (b[1] >> 1) & 0x3;
    const int bitrateIndex = (b[2] >> 4) & 0xF;
    const int sampleIndex = (b[2] >> 2) & 0x3;
    if (versionBits == 1 || layerBits == 0 || bitrateIndex == 0 || bitrateIndex == 15 || sampleIndex == 3) {
        return false;
    }
    static const int kMpeg1L1[16] = {0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448, 0};
    static const int kMpeg1L2[16] = {0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384, 0};
    static const int kMpeg1L3[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
    static const int kMpeg2L1[16] = {0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256, 0};
    static const int kMpeg2L23[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
    const int version = versionBits == 3 ? 1 : (versionBits == 2 ? 2 : 25);
    const int layer = layerBits == 3 ? 1 : (layerBits == 2 ? 2 : 3);
    int bitrate = 0;
    if (layer == 1) bitrate = version == 1 ? kMpeg1L1[bitrateIndex] : kMpeg2L1[bitrateIndex];
    else if (layer == 2) bitrate = version == 1 ? kMpeg1L2[bitrateIndex] : kMpeg2L23[bitrateIndex];
    else bitrate = version == 1 ? kMpeg1L3[bitrateIndex] : kMpeg2L23[bitrateIndex];
    static const int kRateMpeg1[3] = {44100, 48000, 32000};
    static const int kRateMpeg2[3] = {22050, 24000, 16000};
    static const int kRateMpeg25[3] = {11025, 12000, 8000};
    const int sampleRate = version == 1 ? kRateMpeg1[sampleIndex]
                                        : (version == 2 ? kRateMpeg2[sampleIndex] : kRateMpeg25[sampleIndex]);
    const int channelMode = (b[3] >> 6) & 0x3;
    int frameLength = 0;
    const int padding = (b[2] >> 1) & 0x1;
    if (layer == 1) frameLength = (12 * bitrate * 1000 / sampleRate + padding) * 4;
    else if (layer == 2) frameLength = 144 * bitrate * 1000 / sampleRate + padding;
    else frameLength = (version == 1 ? 144 : 72) * bitrate * 1000 / sampleRate + padding;
    out->bitrateKbps = bitrate;
    out->sampleRate = sampleRate;
    out->channels = channelMode == 3 ? 1 : 2;
    out->version = version;
    out->layer = layer;
    out->frameLength = (size_t)std::max(4, frameLength);
    return true;
}

bool parseMp3(const FileReader& file, LocalAudioInfo* info) {
    uint64_t audioStart = 0;
    uint8_t head[10] = {};
    if (file.read(0, head, sizeof(head)) >= 10) audioStart = id3v2TotalSize(head);
    const std::vector<uint8_t> probe = file.readVec(audioStart, 64 * 1024);
    if (probe.size() < 4) return false;
    for (size_t i = 0; i + 4 <= probe.size(); ++i) {
        Mp3Frame frame;
        if (!parseMp3FrameHeader(probe.data() + i, &frame)) continue;
        info->recognized = true;
        info->codec = "MP3";
        info->lossless = false;
        info->bitrateKbps = frame.bitrateKbps;
        info->sampleRate = frame.sampleRate;
        info->channels = frame.channels;
        // VBR 文件首帧带 Xing/Info 头：用总帧数算平均码率，比首帧码率接近实际。
        const size_t sideInfo = frame.version == 1 ? (frame.channels == 1 ? 17 : 32)
                                                     : (frame.channels == 1 ? 9 : 17);
        const size_t xingOffset = i + 4 + sideInfo;
        if (frame.layer == 3 && xingOffset + 12 <= probe.size() &&
            (std::memcmp(probe.data() + xingOffset, "Xing", 4) == 0 ||
             std::memcmp(probe.data() + xingOffset, "Info", 4) == 0)) {
            const uint32_t flags = be32(probe.data() + xingOffset + 4);
            if ((flags & 0x1) != 0) {
                const uint32_t frames = be32(probe.data() + xingOffset + 8);
                const int samplesPerFrame = frame.version == 1 ? 1152 : 576;
                if (frames > 0 && frame.sampleRate > 0) {
                    const long long durationMs = (long long)frames * samplesPerFrame * 1000LL / frame.sampleRate;
                    info->durationMs = durationMs;
                    fillBitrateFromSize(info, file.size() - audioStart, 0);
                }
            }
        }
        // CBR MP3 没有 Xing 帧数字段：按音频字节数 / 帧头码率估算时长（1 字节/毫秒 = 8/码率）。
        if (info->durationMs <= 0 && frame.bitrateKbps > 0 && file.size() > audioStart) {
            long long audioBytes = (long long)file.size() - (long long)audioStart;
            uint8_t tail[128] = {};
            if (audioBytes > 128 && file.read(file.size() - 128, tail, sizeof(tail)) == sizeof(tail) &&
                std::memcmp(tail, "TAG", 3) == 0) {
                audioBytes -= 128;  // 去掉 ID3v1 尾标签
            }
            if (audioBytes > 0) info->durationMs = audioBytes * 8 / frame.bitrateKbps;
        }
        return true;
    }
    return false;
}

bool parseWav(const FileReader& file, LocalAudioInfo* info) {
    const std::vector<uint8_t> data = file.readVec(0, 128 * 1024);
    if (data.size() < 44 || std::memcmp(data.data(), "RIFF", 4) != 0 ||
        std::memcmp(data.data() + 8, "WAVE", 4) != 0) {
        return false;
    }
    bool haveFmt = false;
    uint32_t byteRate = 0;
    size_t pos = 12;
    while (pos + 8 <= data.size()) {
        const uint32_t chunkSize = le32(data.data() + pos + 4);
        const uint8_t* id = data.data() + pos;
        if (std::memcmp(id, "fmt ", 4) == 0 && chunkSize >= 16 && pos + 8 + 16 <= data.size()) {
            const uint8_t* fmt = data.data() + pos + 8;
            const int format = le16(fmt);
            const int channels = le16(fmt + 2);
            const int rate = (int)le32(fmt + 4);
            byteRate = le32(fmt + 8);
            const int bits = le16(fmt + 14);
            info->recognized = true;
            info->codec = "WAV";
            info->lossless = format == 1 || format == 3 || format == 0xFFFE;
            info->channels = channels;
            info->sampleRate = rate;
            info->bitDepth = bits;
            info->bitrateKbps = (int)std::lround((double)byteRate * 8.0 / 1000.0);
            haveFmt = true;
        } else if (std::memcmp(id, "data", 4) == 0 && haveFmt && byteRate > 0) {
            info->durationMs = (long long)((uint64_t)chunkSize * 1000ULL / byteRate);
            break;
        }
        const uint64_t next = (uint64_t)pos + 8 + chunkSize + (chunkSize & 1);
        if (next <= pos) break;
        pos = (size_t)std::min<uint64_t>(next, data.size() + 1);
    }
    if (!haveFmt) return false;
    if (info->durationMs <= 0 && byteRate > 0 && file.size() > 44) {
        info->durationMs = (long long)((file.size() - 44) * 1000ULL / byteRate);
    }
    fillBitrateFromSize(info, file.size(), 0);
    return true;
}

struct BoxRef {
    uint32_t type = 0;
    const uint8_t* payload = nullptr;
    size_t size = 0;
};

std::vector<BoxRef> childBoxes(const uint8_t* data, size_t size) {
    std::vector<BoxRef> out;
    size_t pos = 0;
    while (pos + 8 <= size) {
        uint64_t boxSize = be32(data + pos);
        const uint32_t type = be32(data + pos + 4);
        size_t header = 8;
        if (boxSize == 1) {
            if (pos + 16 > size) break;
            boxSize = be64(data + pos + 8);
            header = 16;
        } else if (boxSize == 0) {
            boxSize = size - pos;
        }
        if (boxSize < header || pos + boxSize > size) break;
        out.push_back({type, data + pos + header, (size_t)boxSize - header});
        pos += (size_t)boxSize;
    }
    return out;
}

const BoxRef* findChild(const std::vector<BoxRef>& boxes, uint32_t type) {
    for (const BoxRef& box : boxes) {
        if (box.type == type) return &box;
    }
    return nullptr;
}

void parseEsdsDescriptors(const uint8_t* data, size_t size, int* objectType, int* avgBitrate) {
    size_t pos = 0;
    int guard = 0;
    while (pos < size && guard++ < 64) {
        const uint8_t tag = data[pos++];
        size_t length = 0;
        for (int i = 0; i < 4 && pos < size; ++i) {
            const uint8_t b = data[pos++];
            length = (length << 7) | (size_t)(b & 0x7F);
            if ((b & 0x80) == 0) break;
        }
        if (pos + length > size) length = size - pos;
        if (tag == 0x03 && length >= 3) {
            uint8_t flags = data[pos + 2];
            size_t nested = pos + 3;
            if (flags & 0x80) nested += 2;
            if (flags & 0x40) {
                if (nested < pos + length) nested += 1 + data[nested];
            }
            if (flags & 0x20) nested += 2;
            if (nested < pos + length) {
                parseEsdsDescriptors(data + nested, (pos + length) - nested, objectType, avgBitrate);
            }
        } else if (tag == 0x04 && length >= 13) {
            if (objectType != nullptr) *objectType = data[pos];
            const uint32_t avg = be32(data + pos + 9);
            if (avgBitrate != nullptr && avg > 0) *avgBitrate = (int)(avg / 1000);
        }
        pos += length;
    }
}

uint32_t fourcc(const char* text) {
    return ((uint32_t)(uint8_t)text[0] << 24) | ((uint32_t)(uint8_t)text[1] << 16) |
           ((uint32_t)(uint8_t)text[2] << 8) | (uint32_t)(uint8_t)text[3];
}

bool parseMp4(const FileReader& file, LocalAudioInfo* info, long long knownDurationMs) {
    // 顶层找 moov：缓存 fMP4 的 moov 在文件开头；普通 m4a 可能在末尾，按 box 头跳转读取。
    uint8_t moovHeader[16] = {};
    uint64_t pos = 0;
    uint64_t moovOffset = 0;
    uint64_t moovSize = 0;
    while (pos + 8 <= file.size()) {
        if (file.read(pos, moovHeader, 16) < 8) break;
        uint64_t boxSize = be32(moovHeader);
        const uint32_t type = be32(moovHeader + 4);
        size_t header = 8;
        if (boxSize == 1) {
            if (file.read(pos, moovHeader, 16) < 16) break;
            boxSize = be64(moovHeader + 8);
            header = 16;
        } else if (boxSize == 0) {
            boxSize = file.size() - pos;
        }
        if (boxSize < header) break;
        if (type == fourcc("moov")) {
            moovOffset = pos + header;
            moovSize = boxSize - header;
            break;
        }
        pos += boxSize;
    }
    if (moovSize == 0 || moovSize > 32u * 1024u * 1024u) return false;
    const std::vector<uint8_t> moov = file.readVec(moovOffset, (size_t)moovSize);
    if (moov.size() < 8) return false;
    const std::vector<BoxRef> moovChildren = childBoxes(moov.data(), moov.size());
    long long durationMs = 0;
    if (const BoxRef* mvhd = findChild(moovChildren, fourcc("mvhd"))) {
        if (mvhd->size >= 20) {
            const int version = mvhd->payload[0];
            uint32_t timescale = 0;
            uint64_t duration = 0;
            if (version == 1 && mvhd->size >= 32) {
                timescale = be32(mvhd->payload + 20);
                duration = be64(mvhd->payload + 24);
            } else {
                timescale = be32(mvhd->payload + 12);
                duration = be32(mvhd->payload + 16);
            }
            if (timescale > 0 && duration > 0) durationMs = (long long)(duration * 1000ULL / timescale);
        }
    }
    if (durationMs <= 0) durationMs = knownDurationMs;

    for (const BoxRef& trak : moovChildren) {
        if (trak.type != fourcc("trak")) continue;
        const std::vector<BoxRef> trakChildren = childBoxes(trak.payload, trak.size);
        const BoxRef* mdia = findChild(trakChildren, fourcc("mdia"));
        if (mdia == nullptr) continue;
        const std::vector<BoxRef> mdiaChildren = childBoxes(mdia->payload, mdia->size);
        const BoxRef* hdlr = findChild(mdiaChildren, fourcc("hdlr"));
        if (hdlr == nullptr || hdlr->size < 12 || !fourccIs(hdlr->payload + 8, "soun")) continue;
        const BoxRef* minf = findChild(mdiaChildren, fourcc("minf"));
        if (minf == nullptr) continue;
        const std::vector<BoxRef> minfChildren = childBoxes(minf->payload, minf->size);
        const BoxRef* stbl = findChild(minfChildren, fourcc("stbl"));
        if (stbl == nullptr) continue;
        const std::vector<BoxRef> stblChildren = childBoxes(stbl->payload, stbl->size);
        const BoxRef* stsd = findChild(stblChildren, fourcc("stsd"));
        if (stsd == nullptr || stsd->size < 16) continue;
        const uint8_t* entry = stsd->payload + 8;
        const size_t entrySize = stsd->size - 8;
        if (entrySize < 36) continue;
        const uint32_t format = be32(entry + 4);
        const int channels = be16(entry + 24);
        const int sampleBits = be16(entry + 26);
        const int sampleRate = (int)(be32(entry + 32) >> 16);
        info->channels = channels;
        info->sampleRate = sampleRate;
        info->bitDepth = sampleBits;
        info->durationMs = durationMs;
        info->recognized = true;
        const char* codec = "MP4 音频";
        bool lossless = false;
        if (format == fourcc("mp4a")) { codec = "AAC"; }
        else if (format == fourcc("alac")) { codec = "ALAC"; lossless = true; }
        else if (format == fourcc("fLaC")) { codec = "FLAC"; lossless = true; }
        else if (format == fourcc("ec-3")) { codec = "E-AC-3"; }
        else if (format == fourcc("ac-3")) { codec = "AC-3"; }
        else if (format == fourcc("Opus")) { codec = "Opus"; }
        else if (format == fourcc("lpcm") || format == fourcc("sowt") || format == fourcc("twos")) {
            codec = "PCM";
            lossless = true;
        }
        info->codec = codec;
        info->lossless = lossless;
        const std::vector<BoxRef> entryChildren = childBoxes(entry + 36, entrySize - 36);
        if (format == fourcc("fLaC")) {
            if (const BoxRef* dfla = findChild(entryChildren, fourcc("dfLa"))) {
                if (dfla->size >= 4 + 34) parseStreamInfo(dfla->payload + 4, dfla->size - 4, info);
                if (info->bitDepth <= 0) info->bitDepth = sampleBits;
            }
        }
        int objectType = -1;
        int esdsAvgKbps = 0;
        if (const BoxRef* esds = findChild(entryChildren, fourcc("esds"))) {
            if (esds->size > 4) parseEsdsDescriptors(esds->payload + 4, esds->size - 4, &objectType, &esdsAvgKbps);
        }
        if (format == fourcc("mp4a") && (objectType == 0x6B || objectType == 0x69)) {
            info->codec = "MP3";
        }
        if (esdsAvgKbps > 0) info->bitrateKbps = esdsAvgKbps;
        fillBitrateFromSize(info, file.size(), durationMs);
        return true;
    }
    return false;
}

std::string formatSampleRate(int hz) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.2f", hz / 1000.0);
    std::string text = buffer;
    while (!text.empty() && text.back() == '0') text.pop_back();
    if (!text.empty() && text.back() == '.') text.pop_back();
    return text + " kHz";
}

}  // namespace

LocalAudioInfo probeLocalAudioFile(const std::wstring& path, long long knownDurationMs) {
    LocalAudioInfo info;
    FileReader file(path);
    if (!file.ok() || file.size() == 0) return info;
    if (parseFlac(file, &info)) return info;
    if (parseWav(file, &info)) return info;
    if (parseMp4(file, &info, knownDurationMs)) return info;
    if (parseMp3(file, &info)) return info;
    info = LocalAudioInfo{};
    return info;
}

std::string localAudioBadgeLabel(const LocalAudioInfo& info) {
    if (!info.recognized) return "本地";
    if (info.lossless) {
        if (info.sampleRate > 48000) return "Hi-Res";
        if (info.bitDepth >= 24) return "24bit";
        if (!info.codec.empty()) return info.codec;
        return "无损";
    }
    if (info.bitrateKbps > 0) return std::to_string(info.bitrateKbps) + "K";
    if (!info.codec.empty()) return info.codec;
    return "本地";
}

std::string localAudioTooltip(const LocalAudioInfo& info, bool cached) {
    const std::string prefix = cached ? "本地缓存音质：" : "本地音质：";
    if (!info.recognized) return prefix + "未能识别的音频格式（仅显示为本地）";
    std::string text = prefix;
    std::string codec = info.codec.empty() ? "未知编码" : info.codec;
    codec += info.lossless ? " 无损" : " 有损";
    text += codec;
    if (info.bitDepth > 0 && info.lossless) text += " · " + std::to_string(info.bitDepth) + " bit";
    if (info.sampleRate > 0) text += " · " + formatSampleRate(info.sampleRate);
    if (info.bitrateKbps > 0) text += " · " + std::to_string(info.bitrateKbps) + " kbps";
    if (info.channels > 0) {
        if (info.channels == 1) text += " · 单声道";
        else if (info.channels == 2) text += " · 立体声";
        else text += " · " + std::to_string(info.channels) + " 声道";
    }
    return text;
}

}  // namespace media