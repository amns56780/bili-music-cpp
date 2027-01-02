#include "ui/ImageCache.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <GLFW/glfw3.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <utility>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "net/HttpClient.h"
#include "ui/AppIcon.h"
#include "util/AppLog.h"

namespace Ui {

namespace {

constexpr int kMaxConcurrentDownloads = 6;
constexpr size_t kMaxTextures = 160;

struct Entry {
    ImTextureID texture = 0;
    std::vector<unsigned char> readyBytes;
    int width = 0;
    int height = 0;
    bool ready = false;   // 字节已就绪，等待主线程上传
    bool started = false; // 已发起下载
    bool failed = false;
    ColorPalette palette = {{255, 176, 124}, {255, 93, 122}, {75, 31, 99}, {26, 12, 9}};
    bool hasPalette = false;
};

std::mutex gMutex;
std::map<std::string, Entry> gEntries;
std::atomic<int> gInFlight{0};

// 壁纸库缩略图：与封面缓存分开，后台解码并缩放，主线程只上传小纹理。
struct ThumbEntry {
    ImTextureID texture = 0;
    std::vector<unsigned char> readyPixels;
    int width = 0;
    int height = 0;
    bool ready = false;
    bool failed = false;
};
struct ThumbJob {
    std::string key;
    std::string path;
    int width = 0;
    int height = 0;
};
std::map<std::string, ThumbEntry> gThumbs;
std::mutex gThumbMutex;
std::condition_variable gThumbCv;
std::deque<ThumbJob> gThumbJobs;
bool gThumbWorkersStarted = false;

std::wstring utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0);
    std::wstring out((size_t)size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size);
    return out;
}

std::vector<unsigned char> readWholeFile(const std::string& path) {
    std::vector<unsigned char> bytes;
    std::FILE* file = _wfopen(utf8ToWide(path).c_str(), L"rb");
    if (file == nullptr) return bytes;
    std::fseek(file, 0, SEEK_END);
    const long size = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    if (size > 0) {
        bytes.resize((size_t)size);
        const size_t read = std::fread(bytes.data(), 1, bytes.size(), file);
        bytes.resize(read);
    }
    std::fclose(file);
    return bytes;
}

std::vector<unsigned char> makeCoverThumb(const unsigned char* src, int sw, int sh, int tw, int th) {
    std::vector<unsigned char> out((size_t)tw * (size_t)th * 4, 0);
    if (src == nullptr || sw <= 0 || sh <= 0 || tw <= 0 || th <= 0) return out;
    const double targetAspect = (double)tw / (double)th;
    const double srcAspect = (double)sw / (double)sh;
    int cw = sw;
    int ch = sh;
    if (srcAspect > targetAspect) cw = (int)std::lround((double)sh * targetAspect);
    else ch = (int)std::lround((double)sw / targetAspect);
    cw = std::max(1, std::min(sw, cw));
    ch = std::max(1, std::min(sh, ch));
    const int ox = (sw - cw) / 2;
    const int oy = (sh - ch) / 2;
    for (int y = 0; y < th; ++y) {
        for (int x = 0; x < tw; ++x) {
            unsigned acc[4] = {0, 0, 0, 0};
            int n = 0;
            for (int sy = 0; sy < 4; ++sy) {
                const int py = std::min(sh - 1, std::max(0, oy + (int)(((double)y + (sy + 0.5) / 4.0) * ch / th)));
                for (int sx = 0; sx < 4; ++sx) {
                    const int px = std::min(sw - 1, std::max(0, ox + (int)(((double)x + (sx + 0.5) / 4.0) * cw / tw)));
                    const unsigned char* p = src + ((size_t)py * (size_t)sw + (size_t)px) * 4;
                    acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2]; acc[3] += p[3];
                    ++n;
                }
            }
            unsigned char* d = out.data() + ((size_t)y * (size_t)tw + (size_t)x) * 4;
            d[0] = (unsigned char)(acc[0] / n);
            d[1] = (unsigned char)(acc[1] / n);
            d[2] = (unsigned char)(acc[2] / n);
            d[3] = (unsigned char)(acc[3] / n);
        }
    }
    return out;
}

void thumbWorker() {
    for (;;) {
        ThumbJob job;
        {
            std::unique_lock<std::mutex> lock(gThumbMutex);
            gThumbCv.wait(lock, [] { return !gThumbJobs.empty(); });
            job = std::move(gThumbJobs.front());
            gThumbJobs.pop_front();
        }
        std::vector<unsigned char> bytes = readWholeFile(job.path);
        int sw = 0, sh = 0, n = 0;
        unsigned char* pixels = nullptr;
        if (!bytes.empty()) {
            pixels = stbi_load_from_memory(bytes.data(), (int)bytes.size(), &sw, &sh, &n, 4);
        }
        std::vector<unsigned char> scaled;
        if (pixels != nullptr && sw > 0 && sh > 0) {
            scaled = makeCoverThumb(pixels, sw, sh, job.width, job.height);
            stbi_image_free(pixels);
        }
        std::lock_guard<std::mutex> lock(gMutex);
        auto it = gThumbs.find(job.key);
        if (it == gThumbs.end()) continue;
        if (!scaled.empty()) {
            it->second.readyPixels = std::move(scaled);
            it->second.width = job.width;
            it->second.height = job.height;
            it->second.ready = true;
        } else {
            it->second.failed = true;
        }
    }
}

uint32_t hashSeed(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

struct PaletteCand {
    double weight = 0.0;
    double r = 0.0, g = 0.0, b = 0.0;
};

float clampf01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

void rgbToHsv(float r, float g, float b, float* h, float* s, float* v) {
    const float maxc = std::max(r, std::max(g, b));
    const float minc = std::min(r, std::min(g, b));
    const float delta = maxc - minc;
    *v = maxc;
    *s = maxc > 0.0001f ? delta / maxc : 0.0f;
    if (delta < 0.0001f) { *h = 0.0f; return; }
    if (maxc == r) *h = (g - b) / delta + (g < b ? 6.0f : 0.0f);
    else if (maxc == g) *h = (b - r) / delta + 2.0f;
    else *h = (r - g) / delta + 4.0f;
    *h /= 6.0f;
}

void hsvToRgb(float h, float s, float v, float* r, float* g, float* b) {
    if (s <= 0.0001f) { *r = *g = *b = v; return; }
    float hh = std::fmod(h * 6.0f, 6.0f);
    if (hh < 0.0f) hh += 6.0f;
    const int i = (int)hh;
    const float f = hh - (float)i;
    const float p = v * (1.0f - s);
    const float q = v * (1.0f - s * f);
    const float t = v * (1.0f - s * (1.0f - f));
    switch (i % 6) {
        case 0: *r = v; *g = t; *b = p; break;
        case 1: *r = q; *g = v; *b = p; break;
        case 2: *r = p; *g = v; *b = t; break;
        case 3: *r = p; *g = q; *b = v; break;
        case 4: *r = t; *g = p; *b = v; break;
        default: *r = v; *g = p; *b = q; break;
    }
}

void makeAccent(const float src[3], float hueShift, float satBoost, float minValue, unsigned char out[3]) {
    float h = 0.0f, s = 0.0f, v = 0.0f;
    rgbToHsv(src[0] / 255.0f, src[1] / 255.0f, src[2] / 255.0f, &h, &s, &v);
    h += hueShift;
    while (h < 0.0f) h += 1.0f;
    while (h >= 1.0f) h -= 1.0f;
    s = clampf01(s * satBoost + 0.12f);
    v = std::max(v, minValue);
    v = std::min(v, 0.95f);
    float r = 0.0f, g = 0.0f, b = 0.0f;
    hsvToRgb(h, s, v, &r, &g, &b);
    out[0] = (unsigned char)std::lround(clampf01(r) * 255.0f);
    out[1] = (unsigned char)std::lround(clampf01(g) * 255.0f);
    out[2] = (unsigned char)std::lround(clampf01(b) * 255.0f);
}

ColorPalette fallbackPalette(const std::string& seed) {
    static const ColorPalette kFallback[] = {
        {{255, 176, 124}, {255, 93, 122}, {75, 31, 99}, {21, 10, 18}},
        {{125, 211, 252}, {99, 102, 241}, {30, 27, 75}, {8, 10, 28}},
        {{253, 230, 138}, {251, 146, 60}, {124, 45, 18}, {26, 11, 5}},
        {{134, 239, 172}, {20, 184, 166}, {19, 78, 74}, {4, 25, 26}},
        {{249, 168, 212}, {192, 132, 252}, {88, 28, 135}, {24, 8, 38}},
        {{147, 197, 253}, {56, 189, 248}, {12, 74, 110}, {3, 23, 37}},
        {{252, 165, 165}, {244, 63, 94}, {127, 29, 29}, {30, 7, 7}},
        {{196, 181, 253}, {139, 92, 246}, {49, 46, 129}, {13, 11, 42}},
        {{253, 186, 116}, {249, 115, 22}, {124, 45, 18}, {27, 10, 4}},
        {{165, 243, 252}, {34, 211, 238}, {21, 94, 117}, {6, 32, 41}}
    };
    return kFallback[hashSeed(seed) % (sizeof(kFallback) / sizeof(kFallback[0]))];
}

ColorPalette paletteFromPixels(const unsigned char* pixels, int width, int height) {
    struct Bin {
        double weight = 0.0;
        double r = 0.0, g = 0.0, b = 0.0;
    };
    Bin bins[6][6][6];
    const int step = std::max(1, std::max(width, height) / 96);
    int samples = 0;
    for (int y = 0; y < height; y += step) {
        for (int x = 0; x < width; x += step) {
            const unsigned char* p = pixels + ((size_t)y * width + x) * 4;
            if (p[3] < 100) continue;
            const float r = p[0], g = p[1], b = p[2];
            const float maxc = std::max(r, std::max(g, b));
            const float minc = std::min(r, std::min(g, b));
            const float sat = maxc > 1.0f ? (maxc - minc) / maxc : 0.0f;
            const float lum = (r + g + b) / 765.0f;
            if (maxc < 16.0f) continue;
            const float weight = 0.18f + sat * 1.15f + lum * 0.28f;
            Bin& bin = bins[p[0] * 6 / 256][p[1] * 6 / 256][p[2] * 6 / 256];
            bin.weight += weight;
            bin.r += r * weight;
            bin.g += g * weight;
            bin.b += b * weight;
            ++samples;
        }
    }
    if (samples == 0) return fallbackPalette("default");
    std::vector<PaletteCand> cands;
    for (int ri = 0; ri < 6; ++ri) {
        for (int gi = 0; gi < 6; ++gi) {
            for (int bi = 0; bi < 6; ++bi) {
                const Bin& bin = bins[ri][gi][bi];
                if (bin.weight <= 0.0) continue;
                PaletteCand c;
                c.weight = bin.weight;
                c.r = bin.r / bin.weight;
                c.g = bin.g / bin.weight;
                c.b = bin.b / bin.weight;
                cands.push_back(c);
            }
        }
    }
    std::sort(cands.begin(), cands.end(), [](const PaletteCand& a, const PaletteCand& b) { return a.weight > b.weight; });
    ColorPalette pal = fallbackPalette("default");
    float p1[3] = {(float)cands[0].r, (float)cands[0].g, (float)cands[0].b};
    float p2[3] = {p1[0], p1[1], p1[2]};
    float p3[3] = {p1[0], p1[1], p1[2]};
    bool have2 = false, have3 = false;
    auto dist = [](const float a[3], const PaletteCand& b) {
        const float dr = a[0] - (float)b.r, dg = a[1] - (float)b.g, db = a[2] - (float)b.b;
        return std::sqrt(dr * dr + dg * dg + db * db);
    };
    for (size_t i = 1; i < cands.size(); ++i) {
        if (!have2 && dist(p1, cands[i]) > 88.0) {
            p2[0] = (float)cands[i].r; p2[1] = (float)cands[i].g; p2[2] = (float)cands[i].b;
            have2 = true;
            continue;
        }
        if (have2 && !have3 && dist(p1, cands[i]) > 80.0 && dist(p2, cands[i]) > 72.0) {
            p3[0] = (float)cands[i].r; p3[1] = (float)cands[i].g; p3[2] = (float)cands[i].b;
            have3 = true;
            break;
        }
    }
    makeAccent(p1, 0.0f, 1.18f, 0.62f, pal.a);
    if (have2) makeAccent(p2, 0.0f, 1.15f, 0.52f, pal.b);
    else makeAccent(p1, 0.09f, 1.2f, 0.52f, pal.b);
    if (have3) makeAccent(p3, 0.0f, 1.1f, 0.45f, pal.c);
    else makeAccent(p1, -0.12f, 1.15f, 0.36f, pal.c);
    pal.d[0] = (unsigned char)std::lround(clampf01((p1[0] * 0.16f + 11.0f) / 255.0f) * 255.0f);
    pal.d[1] = (unsigned char)std::lround(clampf01((p1[1] * 0.16f + 9.0f) / 255.0f) * 255.0f);
    pal.d[2] = (unsigned char)std::lround(clampf01((p1[2] * 0.16f + 13.0f) / 255.0f) * 255.0f);
    return pal;
}

void uploadTexture(Entry& entry) {
    if (entry.readyBytes.empty()) {
        entry.failed = true;
        return;
    }
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* pixels = stbi_load_from_memory(entry.readyBytes.data(),
                                                  (int)entry.readyBytes.size(), &width, &height,
                                                  &channels, 4);
    entry.readyBytes.clear();
    entry.readyBytes.shrink_to_fit();
    if (pixels == nullptr) {
        entry.failed = true;
        return;
    }
    entry.palette = paletteFromPixels(pixels, width, height);
    entry.hasPalette = true;
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    stbi_image_free(pixels);
    entry.texture = (ImTextureID)(intptr_t)texture;
    entry.width = width;
    entry.height = height;
    entry.ready = false;
    AppLog::info("ImageCache", "封面上传成功 " + std::to_string(width) + "x" +
                                   std::to_string(height));
}

void startDownload(const std::string& url) {
    gInFlight.fetch_add(1);
    std::thread([url]() {
        net::HttpResponse response;
        std::string error;
        const std::vector<std::pair<std::string, std::string>> headers = {
            {"User-Agent",
             "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
             "Chrome/126.0.0.0 Safari/537.36"},
            {"Referer", "https://www.bilibili.com/"},
        };
        const bool ok = net::httpGet(url, headers, &response, &error);
        std::lock_guard<std::mutex> lock(gMutex);
        auto it = gEntries.find(url);
        if (it != gEntries.end()) {
            if (ok && !response.body.empty()) {
                it->second.readyBytes.assign(response.body.begin(), response.body.end());
                it->second.ready = true;
            } else {
                it->second.failed = true;
                if (!ok) AppLog::info("ImageCache", "封面下载失败 " + error);
            }
        }
        gInFlight.fetch_sub(1);
    }).detach();
}

}  // namespace

ImTextureID CoverTextureFor(const std::string& coverUrl, const std::string& coverPath) {
    std::lock_guard<std::mutex> lock(gMutex);
    if (!coverPath.empty()) {
        const std::string key = "path:" + coverPath;
        auto it = gEntries.find(key);
        if (it != gEntries.end()) return it->second.texture;
        if (gEntries.size() > kMaxTextures) return 0;
        Entry entry;
        entry.readyBytes = readWholeFile(coverPath);
        gEntries[key] = std::move(entry);
        auto inserted = gEntries.find(key);
        uploadTexture(inserted->second);
        return inserted->second.texture;
    }
    if (coverUrl.empty()) return 0;
    auto it = gEntries.find(coverUrl);
    if (it != gEntries.end()) {
        if (it->second.ready) uploadTexture(it->second);
        return it->second.texture;
    }
    if (gEntries.size() > kMaxTextures) return 0;
    if (gInFlight.load() >= kMaxConcurrentDownloads) return 0;
    Entry entry;
    entry.started = true;
    gEntries[coverUrl] = std::move(entry);
    startDownload(coverUrl);
    return 0;
}

ImTextureID ThumbnailTextureFor(const std::string& path, int width, int height) {
    if (path.empty()) return 0;
    const int w = std::max(16, std::min(512, width));
    const int h = std::max(16, std::min(512, height));
    const std::string key = std::to_string(w) + "x" + std::to_string(h) + "|" + path;
    std::lock_guard<std::mutex> lock(gMutex);
    auto it = gThumbs.find(key);
    if (it != gThumbs.end()) return it->second.texture;
    if (gThumbs.size() >= 400) return 0;
    if (!gThumbWorkersStarted) {
        gThumbWorkersStarted = true;
        for (int i = 0; i < 2; ++i) std::thread(thumbWorker).detach();
    }
    gThumbs[key] = ThumbEntry();
    {
        std::lock_guard<std::mutex> qlock(gThumbMutex);
        gThumbJobs.push_back(ThumbJob{key, path, w, h});
    }
    gThumbCv.notify_one();
    return 0;
}

namespace {
std::wstring wallpaperCacheFileW() {
    wchar_t home[32768] = {};
    const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", home, (DWORD)(sizeof(home) / sizeof(home[0])));
    std::filesystem::path dir;
    if (n > 0) {
        dir = std::filesystem::path(std::wstring(home, n)) / L".bilimusic" / L"cache";
    } else {
        wchar_t tempPath[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, tempPath);
        dir = std::filesystem::path(tempPath) / L"bilimusic";
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return (dir / L"wallpaper-last.bin").wstring();
}
}  // namespace

bool WallpaperLastFrameLoad(const std::string& key, std::vector<unsigned char>* rgb, int* width,
                            int* height) {
    if (width != nullptr) *width = 0;
    if (height != nullptr) *height = 0;
    if (key.empty() || rgb == nullptr) return false;
    FILE* f = _wfopen(wallpaperCacheFileW().c_str(), L"rb");
    if (f == nullptr) return false;
    char magic[8] = {};
    int w = 0, h = 0, keyLen = 0;
    bool ok = std::fread(magic, 1, 8, f) == 8 && std::memcmp(magic, "BMWBG001", 8) == 0 &&
              std::fread(&w, sizeof(int), 1, f) == 1 && std::fread(&h, sizeof(int), 1, f) == 1 &&
              std::fread(&keyLen, sizeof(int), 1, f) == 1;
    if (!ok || w <= 0 || h <= 0 || w > 4096 || h > 4096 || keyLen <= 0 || keyLen > (1 << 20)) {
        std::fclose(f);
        return false;
    }
    std::string storedKey((size_t)keyLen, '\0');
    ok = std::fread(storedKey.data(), 1, (size_t)keyLen, f) == (size_t)keyLen;
    if (!ok || storedKey != key) {
        std::fclose(f);
        return false;
    }
    const size_t bytes = (size_t)w * (size_t)h * 3;
    rgb->resize(bytes);
    ok = std::fread(rgb->data(), 1, bytes, f) == bytes;
    std::fclose(f);
    if (!ok) {
        rgb->clear();
        return false;
    }
    if (width != nullptr) *width = w;
    if (height != nullptr) *height = h;
    return true;
}

void WallpaperLastFrameSaveAsync(const std::string& key, const unsigned char* rgb, int width,
                                 int height) {
    if (key.empty() || rgb == nullptr || width <= 0 || height <= 0) return;
    static std::atomic<bool> saving{false};
    if (saving.exchange(true)) return;
    int tw = width;
    int th = height;
    if (tw > 1600) {
        th = std::max(1, (int)std::lround((double)height * 1600.0 / (double)width));
        tw = 1600;
    }
    std::vector<unsigned char> src(rgb, rgb + (size_t)width * (size_t)height * 3);
    std::thread([key, src = std::move(src), width, height, tw, th]() {
        std::vector<unsigned char> out((size_t)tw * (size_t)th * 3);
        for (int y = 0; y < th; ++y) {
            const int sy = std::min(height - 1, (int)((long long)y * height / th));
            for (int x = 0; x < tw; ++x) {
                const int sx = std::min(width - 1, (int)((long long)x * width / tw));
                const unsigned char* p = src.data() + ((size_t)sy * (size_t)width + (size_t)sx) * 3;
                unsigned char* d = out.data() + ((size_t)y * (size_t)tw + (size_t)x) * 3;
                d[0] = p[0];
                d[1] = p[1];
                d[2] = p[2];
            }
        }
        static std::atomic<unsigned> seq{0};
        const std::wstring finalPath = wallpaperCacheFileW();
        const std::wstring tempPath = finalPath + L".tmp." +
                                      std::to_wstring((unsigned long)GetCurrentProcessId()) + L"." +
                                      std::to_wstring(seq.fetch_add(1));
        FILE* f = _wfopen(tempPath.c_str(), L"wb");
        bool ok = f != nullptr;
        if (ok) {
            const char magic[8] = {'B', 'M', 'W', 'B', 'G', '0', '0', '1'};
            const int keyLen = (int)key.size();
            ok = std::fwrite(magic, 1, 8, f) == 8 && std::fwrite(&tw, sizeof(int), 1, f) == 1 &&
                 std::fwrite(&th, sizeof(int), 1, f) == 1 &&
                 std::fwrite(&keyLen, sizeof(int), 1, f) == 1 &&
                 std::fwrite(key.data(), 1, (size_t)keyLen, f) == (size_t)keyLen &&
                 std::fwrite(out.data(), 1, out.size(), f) == out.size();
            std::fclose(f);
            if (ok) {
                ok = MoveFileExW(tempPath.c_str(), finalPath.c_str(),
                                 MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
            }
            if (!ok) DeleteFileW(tempPath.c_str());
        }
        saving.store(false);
    }).detach();
}

ImTextureID AppIconTexture() {
    static ImTextureID cached = 0;
    static bool tried = false;
    if (tried) return cached;
    tried = true;
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    const int size = Ui::AppIcon::kImages[0].width;
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, size, size, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 Ui::AppIcon::kImages[0].pixels);
    cached = (ImTextureID)(intptr_t)texture;
    return cached;
}

bool CoverTextureSize(ImTextureID texture, int* width, int* height) {
    if (texture == 0) return false;
    std::lock_guard<std::mutex> lock(gMutex);
    for (const auto& item : gEntries) {
        if (item.second.texture != texture) continue;
        if (width != nullptr) *width = item.second.width;
        if (height != nullptr) *height = item.second.height;
        return true;
    }
    return false;
}

void PumpImageCache() {
    std::lock_guard<std::mutex> lock(gMutex);
    for (auto& item : gEntries) {
        if (item.second.ready) uploadTexture(item.second);
    }
    for (auto& item : gThumbs) {
        ThumbEntry& t = item.second;
        if (!t.ready || t.readyPixels.empty() || t.width <= 0 || t.height <= 0) continue;
        GLuint texture = 0;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, t.width, t.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     t.readyPixels.data());
        t.texture = (ImTextureID)(intptr_t)texture;
        t.ready = false;
        t.readyPixels.clear();
        t.readyPixels.shrink_to_fit();
    }
}

void ClearImageCache() {
    std::lock_guard<std::mutex> lock(gMutex);
    for (auto& item : gEntries) {
        if (item.second.texture != 0) {
            GLuint texture = (GLuint)(intptr_t)item.second.texture;
            glDeleteTextures(1, &texture);
        }
    }
    gEntries.clear();
    for (auto& item : gThumbs) {
        if (item.second.texture != 0) {
            GLuint texture = (GLuint)(intptr_t)item.second.texture;
            glDeleteTextures(1, &texture);
        }
    }
    gThumbs.clear();
    {
        std::lock_guard<std::mutex> qlock(gThumbMutex);
        gThumbJobs.clear();
    }
}


namespace {

std::wstring readWallpaperPathW() {
    DWORD type = 0;
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"WallPaper", RRF_RT_REG_SZ,
                     &type, nullptr, &size) != ERROR_SUCCESS ||
        size == 0) {
        return {};
    }
    std::vector<wchar_t> buffer(size / sizeof(wchar_t) + 1, 0);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"WallPaper", RRF_RT_REG_SZ,
                     &type, buffer.data(), &size) != ERROR_SUCCESS) {
        return {};
    }
    return std::wstring(buffer.data());
}

std::string wideToUtf8Local(const std::wstring& text) {
    if (text.empty()) return {};
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size, nullptr,
                        nullptr);
    return out;
}

unsigned char* loadDownscaled(const std::vector<unsigned char>& bytes, int maxWidth, int* outWidth,
                              int* outHeight) {
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* pixels =
        stbi_load_from_memory(bytes.data(), (int)bytes.size(), &width, &height, &channels, 4);
    if (pixels == nullptr) return nullptr;
    if (width <= maxWidth) {
        *outWidth = width;
        *outHeight = height;
        return pixels;
    }
    const float scale = (float)maxWidth / (float)width;
    int newWidth = maxWidth;
    int newHeight = (int)(height * scale);
    if (newHeight < 1) newHeight = 1;
    auto* scaled = (unsigned char*)malloc((size_t)newWidth * newHeight * 4);
    for (int y = 0; y < newHeight; ++y) {
        const int srcY = (int)(y / scale);
        for (int x = 0; x < newWidth; ++x) {
            const int srcX = (int)(x / scale);
            memcpy(scaled + ((size_t)y * newWidth + x) * 4,
                   pixels + ((size_t)srcY * width + srcX) * 4, 4);
        }
    }
    stbi_image_free(pixels);
    *outWidth = newWidth;
    *outHeight = newHeight;
    return scaled;
}

void boxBlurPass(unsigned char* rgba, int width, int height, int radius) {
    std::vector<unsigned char> temp((size_t)width * height * 4);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int x0 = std::max(0, x - radius);
            const int x1 = std::min(width - 1, x + radius);
            int count = x1 - x0 + 1;
            int sumR = 0, sumG = 0, sumB = 0, sumA = 0;
            for (int sx = x0; sx <= x1; ++sx) {
                const unsigned char* src = rgba + ((size_t)y * width + sx) * 4;
                sumR += src[0];
                sumG += src[1];
                sumB += src[2];
                sumA += src[3];
            }
            unsigned char* dst = temp.data() + ((size_t)y * width + x) * 4;
            dst[0] = (unsigned char)(sumR / count);
            dst[1] = (unsigned char)(sumG / count);
            dst[2] = (unsigned char)(sumB / count);
            dst[3] = (unsigned char)(sumA / count);
        }
    }
    for (int x = 0; x < width; ++x) {
        for (int y = 0; y < height; ++y) {
            const int y0 = std::max(0, y - radius);
            const int y1 = std::min(height - 1, y + radius);
            int count = y1 - y0 + 1;
            int sumR = 0, sumG = 0, sumB = 0, sumA = 0;
            for (int sy = y0; sy <= y1; ++sy) {
                const unsigned char* src = temp.data() + ((size_t)sy * width + x) * 4;
                sumR += src[0];
                sumG += src[1];
                sumB += src[2];
                sumA += src[3];
            }
            unsigned char* dst = rgba + ((size_t)y * width + x) * 4;
            dst[0] = (unsigned char)(sumR / count);
            dst[1] = (unsigned char)(sumG / count);
            dst[2] = (unsigned char)(sumB / count);
            dst[3] = (unsigned char)(sumA / count);
        }
    }
}

struct BlurJob {
    std::mutex mutex;
    std::thread worker;
    bool running = false;
    bool finished = false;
    bool ok = false;
    int width = 0;
    int height = 0;
    std::string key;
    std::vector<unsigned char> pixels;
};

BlurJob& blurJob() {
    static BlurJob job;
    return job;
}

// 后台线程只做读文件 / 解码 / 模糊，Pixel 结果由主线程轮询后上传 GL 纹理
void runBlurJob(BlurJob* job, std::string key, std::string path) {
    std::vector<unsigned char> pixels;
    int outW = 0;
    int outH = 0;
    bool ok = false;
    const std::vector<unsigned char> bytes = readWholeFile(path);
    if (!bytes.empty()) {
        unsigned char* raw = loadDownscaled(bytes, 1280, &outW, &outH);
        if (raw != nullptr) {
            const int radius = std::max(4, std::min(24, std::min(outW, outH) / 60));
            boxBlurPass(raw, outW, outH, radius);
            boxBlurPass(raw, outW, outH, radius);
            pixels.assign(raw, raw + (size_t)outW * (size_t)outH * 4);
            free(raw);
            ok = true;
        }
    }
    std::lock_guard<std::mutex> lock(job->mutex);
    job->ok = ok;
    job->width = outW;
    job->height = outH;
    job->pixels = std::move(pixels);
    job->key = std::move(key);
    job->finished = true;
}

// 异步背景纹理：返回 0 表示正在加载或加载失败（调用方回退到封面氛围）
ImTextureID backgroundTextureAsync(const std::string& path, const std::string& key) {
    static std::string shownKey;
    static ImTextureID shownTex = 0;
    static std::string failedKey;
    BlurJob& job = blurJob();
    {
        std::lock_guard<std::mutex> lock(job.mutex);
        if (job.finished) {
            job.finished = false;
            if (job.worker.joinable()) job.worker.join();
            if (job.ok) {
                if (job.key == key) {
                    if (shownTex != 0) {
                        GLuint old = (GLuint)(intptr_t)shownTex;
                        glDeleteTextures(1, &old);
                        shownTex = 0;
                    }
                    GLuint texture = 0;
                    glGenTextures(1, &texture);
                    glBindTexture(GL_TEXTURE_2D, texture);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, job.width, job.height, 0, GL_RGBA,
                                 GL_UNSIGNED_BYTE, job.pixels.data());
                    shownTex = (ImTextureID)(intptr_t)texture;
                    shownKey = job.key;
                    AppLog::info("ImageCache", "模糊背景纹理 " + std::to_string(job.width) + "x" +
                                                   std::to_string(job.height) + " " + path);
                }
            } else {
                failedKey = job.key;
                if (job.key == key) {
                    AppLog::warn("ImageCache", "背景图片读取/解码失败，回退封面氛围：" + path);
                }
            }
            job.pixels.clear();
            job.pixels.shrink_to_fit();
            job.running = false;
        }
        if (shownKey != key && !job.running && failedKey != key) {
            job.running = true;
            job.ok = false;
            job.pixels.clear();
            job.key = key;
            job.worker = std::thread(runBlurJob, &job, key, path);
        }
    }
    return shownKey == key ? shownTex : (ImTextureID)0;
}


}  // namespace

namespace {

uint64_t fileStampW(const std::wstring& path, uint64_t* outSize) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
    if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) return 0;
    const uint64_t size = ((uint64_t)data.nFileSizeHigh << 32) | (uint64_t)data.nFileSizeLow;
    if (outSize != nullptr) *outSize = size;
    const uint64_t stamp = ((uint64_t)data.ftLastWriteTime.dwHighDateTime << 32) | (uint64_t)data.ftLastWriteTime.dwLowDateTime;
    return stamp;
}

void uploadRawTexture(GLuint* texture, int width, int height, const unsigned char* pixels) {
    glGenTextures(1, texture);
    glBindTexture(GL_TEXTURE_2D, *texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}

}  // namespace

ColorPalette PaletteForCover(const std::string& coverUrl, const std::string& coverPath,
                             const std::string& seed) {
    std::lock_guard<std::mutex> lock(gMutex);
    if (!coverPath.empty()) {
        auto it = gEntries.find("path:" + coverPath);
        if (it != gEntries.end() && it->second.hasPalette) return it->second.palette;
    }
    if (!coverUrl.empty()) {
        auto it = gEntries.find(coverUrl);
        if (it != gEntries.end() && it->second.hasPalette) return it->second.palette;
    }
    return fallbackPalette(seed);
}

ImTextureID AmbienceTexture(const ColorPalette& palette, const std::string& styleIn) {
    static std::map<std::string, ImTextureID> cache;
    static std::vector<std::string> order;
    const std::string style = (styleIn == "mist" || styleIn == "aurora") ? styleIn : "silk";
    char key[128];
    std::snprintf(key, sizeof(key), "%s:%02x%02x%02x:%02x%02x%02x:%02x%02x%02x:%02x%02x%02x",
                  style.c_str(), palette.a[0], palette.a[1], palette.a[2], palette.b[0], palette.b[1],
                  palette.b[2], palette.c[0], palette.c[1], palette.c[2], palette.d[0], palette.d[1],
                  palette.d[2]);
    auto found = cache.find(key);
    if (found != cache.end()) return found->second;
    constexpr int kW = 480;
    constexpr int kH = 270;
    std::vector<unsigned char> pixels((size_t)kW * kH * 4);
    const float a[3] = {(float)palette.a[0], (float)palette.a[1], (float)palette.a[2]};
    const float b[3] = {(float)palette.b[0], (float)palette.b[1], (float)palette.b[2]};
    const float c[3] = {(float)palette.c[0], (float)palette.c[1], (float)palette.c[2]};
    const float d[3] = {(float)palette.d[0], (float)palette.d[1], (float)palette.d[2]};
    auto glow = [](float fx, float fy, float cx, float cy, float rad) {
        const float dx = (fx - cx) / rad, dy = (fy - cy) / rad;
        return std::exp(-(dx * dx + dy * dy));
    };
    const float kTwoPi = 6.28318530718f;
    for (int y = 0; y < kH; ++y) {
        const float fy = (y + 0.5f) / (float)kH;
        for (int x = 0; x < kW; ++x) {
            const float fx = (x + 0.5f) / (float)kW;
            // 暗底：从主色暗部向更暗处过渡，让整个画面保持"封面取色"统一感
            float r = d[0] * (0.72f + 0.32f * (1.0f - fy)) + 4.0f;
            float g = d[1] * (0.72f + 0.32f * (1.0f - fy)) + 3.0f;
            float bl = d[2] * (0.72f + 0.32f * (1.0f - fy)) + 5.0f;
            const float g1 = glow(fx, fy, 0.16f, 0.28f, 0.42f);
            const float g2 = glow(fx, fy, 0.84f, 0.22f, 0.44f);
            const float g3 = glow(fx, fy, 0.55f, 0.98f, 0.52f);
            r += a[0] * g1 * 0.46f + b[0] * g2 * 0.36f + c[0] * g3 * 0.26f;
            g += a[1] * g1 * 0.46f + b[1] * g2 * 0.36f + c[1] * g3 * 0.26f;
            bl += a[2] * g1 * 0.46f + b[2] * g2 * 0.36f + c[2] * g3 * 0.26f;
            if (style == "silk") {
                const float phase = (fx * 1.9f + fy * 2.6f + std::sin(fy * 5.0f + 0.6f) * 0.42f) * kTwoPi;
                const float ribbon = std::pow(std::max(0.0f, std::sin(phase + 0.6f)), 7.0f);
                const float env = std::exp(-((fx - 0.70f) * (fx - 0.70f) / 0.17f + (fy - 0.38f) * (fy - 0.38f) / 0.13f));
                const float light = ribbon * env * 0.40f;
                r += (a[0] * 0.45f + 255.0f * 0.55f) * light;
                g += (a[1] * 0.45f + 255.0f * 0.55f) * light;
                bl += (a[2] * 0.45f + 255.0f * 0.55f) * light;
                const float phase2 = (fx * 2.9f - fy * 1.8f + 1.05f + std::sin(fy * 3.1f) * 0.30f) * kTwoPi;
                const float ribbon2 = std::pow(std::max(0.0f, std::sin(phase2)), 9.0f);
                const float env2 = std::exp(-((fx - 0.24f) * (fx - 0.24f) / 0.12f + (fy - 0.72f) * (fy - 0.72f) / 0.10f));
                const float light2 = ribbon2 * env2 * 0.24f;
                r += (b[0] * 0.5f + 255.0f * 0.5f) * light2;
                g += (b[1] * 0.5f + 255.0f * 0.5f) * light2;
                bl += (b[2] * 0.5f + 255.0f * 0.5f) * light2;
            } else if (style == "mist") {
                const float n1 = 0.5f + 0.25f * std::sin((fx * 1.8f + fy * 1.1f + 0.2f) * kTwoPi) +
                                 0.25f * std::sin((fx * 2.7f - fy * 1.6f + 0.6f) * kTwoPi);
                const float fog = clampf01(n1) * (0.35f + 0.45f * (1.0f - fy));
                r += (a[0] * 0.6f + b[0] * 0.4f) * fog * 0.26f;
                g += (a[1] * 0.6f + b[1] * 0.4f) * fog * 0.26f;
                bl += (a[2] * 0.6f + b[2] * 0.4f) * fog * 0.26f;
                const float cloud = std::exp(-((fx - 0.68f) * (fx - 0.68f) / 0.12f + (fy - 0.30f) * (fy - 0.30f) / 0.08f));
                r += 255.0f * cloud * 0.10f;
                g += 255.0f * cloud * 0.10f;
                bl += 255.0f * cloud * 0.10f;
            } else {
                const float wave = std::sin((fx * 2.5f + std::sin(fy * 3.0f + fx * 1.3f) * 0.55f + 0.25f) * kTwoPi);
                const float curtain = std::pow(std::max(0.0f, wave), 3.0f) * (0.35f + 0.65f * (1.0f - fy));
                r += a[0] * curtain * 0.34f + c[0] * curtain * 0.22f;
                g += a[1] * curtain * 0.34f + c[1] * curtain * 0.22f + 30.0f * curtain * 0.18f;
                bl += a[2] * curtain * 0.34f + c[2] * curtain * 0.22f;
                const float wave2 = std::sin((fx * 3.6f - fy * 1.2f + 0.55f) * kTwoPi);
                const float curtain2 = std::pow(std::max(0.0f, wave2), 5.0f) * (0.25f + 0.55f * (1.0f - fy));
                r += c[0] * curtain2 * 0.28f;
                g += (c[1] * 0.6f + 140.0f * 0.4f) * curtain2 * 0.28f;
                bl += (c[2] * 0.6f + 190.0f * 0.4f) * curtain2 * 0.28f;
            }
            const float dx = fx - 0.5f, dy = fy - 0.5f;
            const float vig = std::max(0.42f, 1.0f - 0.68f * (dx * dx * 1.25f + dy * dy * 1.5f));
            r *= vig; g *= vig; bl *= vig;
            const float grain = ((float)((x * 37 + y * 91 + (x ^ y) * 7) & 15) / 15.0f - 0.5f) * 3.5f;
            const size_t off = ((size_t)y * kW + x) * 4;
            pixels[off + 0] = (unsigned char)std::lround(std::max(0.0f, std::min(255.0f, r + grain)));
            pixels[off + 1] = (unsigned char)std::lround(std::max(0.0f, std::min(255.0f, g + grain)));
            pixels[off + 2] = (unsigned char)std::lround(std::max(0.0f, std::min(255.0f, bl + grain)));
            pixels[off + 3] = 255;
        }
    }
    GLuint texture = 0;
    uploadRawTexture(&texture, kW, kH, pixels.data());
    const ImTextureID id = (ImTextureID)(intptr_t)texture;
    cache[key] = id;
    order.push_back(key);
    while (order.size() > 20) {
        const std::string victim = order.front();
        order.erase(order.begin());
        auto it = cache.find(victim);
        if (it != cache.end()) {
            GLuint old = (GLuint)(intptr_t)it->second;
            if (old != 0) glDeleteTextures(1, &old);
            cache.erase(it);
        }
    }
    return id;
}

ImTextureID WallpaperBackgroundTexture() {
    static std::string lastKey;
    static std::string pollPath;
    static std::string pollKey;
    static ImTextureID lastTex = 0;
    static uint64_t nextCheck = 0;
    if (!lastKey.empty() && lastTex == 0) {
        lastTex = backgroundTextureAsync(pollPath, pollKey);
        if (lastTex != 0) return lastTex;
    }
    const uint64_t now = GetTickCount64();
    if (now < nextCheck) return lastTex;
    nextCheck = now + 800;
    const std::wstring path = readWallpaperPathW();
    if (path.empty()) {
        lastKey.clear();
        lastTex = 0;
        return 0;
    }
    uint64_t size = 0;
    const uint64_t stamp = fileStampW(path, &size);
    if (stamp == 0) {
        lastKey.clear();
        lastTex = 0;
        return 0;
    }
    const std::string utf8 = wideToUtf8Local(path);
    const std::string key = utf8 + "|" + std::to_string(stamp) + "|" + std::to_string(size);
    if (key != lastKey) {
        lastKey = key;
        pollPath = utf8;
        pollKey = "wallpaper:" + key;
        lastTex = backgroundTextureAsync(pollPath, pollKey);
    }
    return lastTex;
}

ImTextureID ImageBackgroundTexture(const std::string& path) {
    static std::string lastKey;
    static std::string pollKey;
    static ImTextureID lastTex = 0;
    if (!lastKey.empty() && lastTex == 0) {
        lastTex = backgroundTextureAsync(path, pollKey);
    }
    if (path.empty()) {
        lastKey.clear();
        lastTex = 0;
        return 0;
    }
    const std::wstring wide = utf8ToWide(path);
    uint64_t size = 0;
    const uint64_t stamp = fileStampW(wide, &size);
    if (stamp == 0) {
        lastKey.clear();
        lastTex = 0;
        return 0;
    }
    const std::string key = path + "|" + std::to_string(stamp) + "|" + std::to_string(size);
    if (key != lastKey) {
        lastKey = key;
        pollKey = "image:" + key;
        lastTex = backgroundTextureAsync(path, pollKey);
    }
    return lastTex;
}
ImTextureID BlurredWallpaperTexture() { return WallpaperBackgroundTexture(); }

ImTextureID BlurredImageTexture(const std::string& path) { return ImageBackgroundTexture(path); }

}  // namespace Ui
