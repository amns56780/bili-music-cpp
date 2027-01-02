#include "ui/WeWallpaper.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <malloc.h>

#include <GLFW/glfw3.h>
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#include <nlohmann/json.hpp>

#include "ui/ImageCache.h"
#include "util/AppLog.h"

namespace Ui {
namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

std::wstring utf8ToWideLocal(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0);
    if (size <= 0) return {};
    std::wstring out((size_t)size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size);
    return out;
}

std::string wideToUtf8Local(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0,
                                         nullptr, nullptr);
    if (size <= 0) return {};
    std::string out((size_t)size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size, nullptr,
                        nullptr);
    return out;
}

std::string lowerAscii(std::string text) {
    for (char& c : text) c = (char)std::tolower((unsigned char)c);
    return text;
}

std::string trimAscii(const std::string& text) {
    size_t a = 0;
    size_t b = text.size();
    while (a < b && std::isspace((unsigned char)text[a])) ++a;
    while (b > a && std::isspace((unsigned char)text[b - 1])) --b;
    return text.substr(a, b - a);
}

std::string extOf(const std::string& path) {
    return lowerAscii(fs::path(utf8ToWideLocal(path)).extension().string());
}

bool isImageExt(const std::string& ext) {
    return ext == ".jpg" || ext == ".jpeg" || ext == ".png" || ext == ".bmp";
}

bool isVideoExt(const std::string& ext) {
    return ext == ".mp4" || ext == ".webm" || ext == ".mkv" || ext == ".mov" || ext == ".avi" ||
           ext == ".m4v" || ext == ".mpg" || ext == ".mpeg" || ext == ".wmv" || ext == ".flv";
}

bool isRegularFile(const fs::path& path) {
    std::error_code ec;
    return fs::is_regular_file(path, ec);
}

bool isDirectoryPath(const fs::path& path) {
    std::error_code ec;
    return fs::is_directory(path, ec);
}

std::string readTextFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::wstring stripTrailingSlashes(std::wstring path) {
    while (!path.empty() && (path.back() == L'\\' || path.back() == L'/')) path.pop_back();
    return path;
}

std::wstring regString(HKEY root, const wchar_t* subKey, const wchar_t* name) {
    wchar_t buffer[4096] = {};
    DWORD size = (DWORD)sizeof(buffer);
    DWORD type = 0;
    if (RegGetValueW(root, subKey, name, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, &type, buffer,
                     &size) != ERROR_SUCCESS) {
        return {};
    }
    return std::wstring(buffer);
}

std::wstring executableDir() {
    wchar_t buffer[4096] = {};
    const DWORD n = GetModuleFileNameW(nullptr, buffer, 4096);
    if (n == 0) return {};
    return fs::path(std::wstring(buffer, n)).parent_path().wstring();
}

// 从 Steam 注册表与 libraryfolders.vdf 解析所有 steamapps 目录，再补充常见库目录。
std::vector<std::wstring> steamAppsDirectories() {
    std::vector<std::wstring> libs;
    auto addLibraryPath = [&](std::wstring path) {
        if (path.empty()) return;
        std::replace(path.begin(), path.end(), L'/', L'\\');
        path = stripTrailingSlashes(path);
        std::wstring lower = path;
        for (wchar_t& c : lower) c = (wchar_t)std::towlower(c);
        const std::wstring suffix = L"\\steamapps";
        if (lower.size() < suffix.size() ||
            lower.compare(lower.size() - suffix.size(), suffix.size(), suffix) != 0) {
            path += L"\\steamapps";
        }
        if (isDirectoryPath(fs::path(path))) libs.push_back(path);
    };
    std::wstring steamPath = regString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath");
    if (steamPath.empty()) {
        steamPath = regString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam",
                              L"InstallPath");
    }
    if (steamPath.empty()) {
        steamPath = regString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath");
    }
    if (!steamPath.empty()) {
        addLibraryPath(steamPath);
        const std::string vdf = readTextFile(fs::path(steamPath) / L"steamapps" / L"libraryfolders.vdf");
        size_t pos = 0;
        while (true) {
            const size_t key = vdf.find("\"path\"", pos);
            if (key == std::string::npos) break;
            const size_t q1 = vdf.find('"', key + 6);
            if (q1 == std::string::npos) break;
            const size_t q2 = vdf.find('"', q1 + 1);
            if (q2 == std::string::npos) break;
            std::string value = vdf.substr(q1 + 1, q2 - q1 - 1);
            std::string unescaped;
            for (size_t i = 0; i < value.size(); ++i) {
                if (value[i] == '\\' && i + 1 < value.size() &&
                    (value[i + 1] == '\\' || value[i + 1] == '"')) {
                    unescaped += value[i + 1];
                    ++i;
                } else {
                    unescaped += value[i];
                }
            }
            addLibraryPath(utf8ToWideLocal(unescaped));
            pos = q2 + 1;
        }
    }
    // 注册表不可用或 Steam 装在其它盘时，扫描固定盘常见位置。
    wchar_t drives[512] = {};
    const DWORD n = GetLogicalDriveStringsW(511, drives);
    if (n > 0) {
        for (const wchar_t* d = drives; *d != L'\0'; d += std::wcslen(d) + 1) {
            if (GetDriveTypeW(d) != DRIVE_FIXED) continue;
            const std::wstring root(d);
            addLibraryPath(root + L"SteamLibrary");
            addLibraryPath(root + L"Steam");
            addLibraryPath(root + L"Games\\Steam");
            addLibraryPath(root + L"Program Files (x86)\\Steam");
            addLibraryPath(root + L"Program Files\\Steam");
        }
    }
    std::vector<std::wstring> unique;
    std::set<std::string> seen;
    for (const std::wstring& lib : libs) {
        const std::string key = lowerAscii(wideToUtf8Local(lib));
        if (seen.insert(key).second) unique.push_back(lib);
    }
    return unique;
}

std::string jsonString(const json& j, const char* key) {
    const auto it = j.find(key);
    if (it == j.end()) return {};
    if (it->is_string()) return it->get<std::string>();
    if (it->is_number_integer()) return std::to_string(it->get<long long>());
    return {};
}

void scanProjectDirectory(const fs::path& root, const std::string& source,
                          std::vector<WeWallpaperEntry>& out, std::set<std::string>& seen) {
    std::error_code ec;
    fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
    if (ec) return;
    const fs::directory_iterator end;
    for (; it != end && !ec; it.increment(ec)) {
        std::error_code entryEc;
        if (!it->is_directory(entryEc)) continue;
        const fs::path projectDir = it->path();
        const fs::path projectJson = projectDir / L"project.json";
        if (!isRegularFile(projectJson)) continue;
        const std::string text = readTextFile(projectJson);
        if (text.empty()) continue;
        json j = json::parse(text, nullptr, false);
        if (j.is_discarded() || !j.is_object()) continue;
        WeWallpaperEntry e;
        e.projectDir = wideToUtf8Local(projectDir.wstring());
        if (seen.count(e.projectDir) != 0) continue;
        e.title = trimAscii(jsonString(j, "title"));
        if (e.title.empty()) e.title = wideToUtf8Local(projectDir.filename().wstring());
        e.type = trimAscii(lowerAscii(jsonString(j, "type")));
        e.entryFile = jsonString(j, "file");
        e.source = source;
        if (source == "工坊") e.workshopId = wideToUtf8Local(projectDir.filename().wstring());
        const bool hasPreset = j.contains("preset") && j["preset"].is_object();
        const std::string dependency = jsonString(j, "dependency");
        if (e.type.empty()) {
            if (hasPreset) {
                e.type = "preset";
            } else if (!e.entryFile.empty()) {
                const std::string ext = extOf(e.entryFile);
                if (isVideoExt(ext)) e.type = "video";
                else if (ext == ".html" || ext == ".htm") e.type = "web";
                else if (ext == ".json") e.type = "scene";
                else if (isImageExt(ext)) e.type = "picture";
            }
        }
        if (e.type.empty()) e.type = "other";
        // 预览图：先用 project.json 的 preview（只接受 stb 能解码的 jpg/png），否则找 preview.jpg/png
        const std::string previewRel = jsonString(j, "preview");
        if (!previewRel.empty() && isImageExt(extOf(previewRel))) {
            const fs::path previewPath = projectDir / utf8ToWideLocal(previewRel);
            if (isRegularFile(previewPath)) e.previewPath = wideToUtf8Local(previewPath.wstring());
        }
        if (e.previewPath.empty()) {
            for (const wchar_t* cand : {L"preview.jpg", L"preview.png", L"preview.jpeg"}) {
                const fs::path previewPath = projectDir / cand;
                if (isRegularFile(previewPath)) {
                    e.previewPath = wideToUtf8Local(previewPath.wstring());
                    break;
                }
            }
        }
        // 分类与可用性：视频（libVLC）、场景/网页（WebView2 + WebWallGL）可直接作为背景。
        if (e.type == "video") {
            const std::string ext = extOf(e.entryFile);
            const fs::path videoPath = projectDir / utf8ToWideLocal(e.entryFile);
            if (e.entryFile.empty()) {
                e.hint = "视频入口文件未声明";
            } else if (!isRegularFile(videoPath)) {
                e.hint = "视频文件不存在：" + e.entryFile;
            } else if (!isVideoExt(ext)) {
                e.hint = "不支持的视频格式：" + ext;
            } else {
                e.playable = true;
                e.hint.clear();
            }
        } else if (e.type == "scene") {
            const bool hasPkg = isRegularFile(projectDir / L"scene.pkg");
            const bool hasJson = isRegularFile(projectDir / L"scene.json");
            bool hasEntry = false;
            if (!e.entryFile.empty() && e.entryFile != "scene.json" && e.entryFile != "scene.pkg") {
                hasEntry = isRegularFile(projectDir / utf8ToWideLocal(e.entryFile));
            }
            if (hasPkg || hasJson || hasEntry) {
                e.playable = true;
                e.hint.clear();
            } else {
                e.hint = "场景工程缺少 scene.pkg / scene.json，无法作为背景";
            }
        } else if (e.type == "web") {
            std::string entry = e.entryFile;
            if (entry.empty()) entry = "index.html";
            const fs::path entryPath = projectDir / utf8ToWideLocal(entry);
            if (!isRegularFile(entryPath)) {
                e.hint = "网页入口文件不存在：" + entry;
            } else {
                e.entryFile = entry;
                e.playable = true;
                e.hint.clear();
            }
        } else if (e.type == "preset") {
            e.hint = dependency.empty() ? "preset 预设壁纸：暂不支持独立使用"
                                        : "依赖型预设（依赖壁纸 " + dependency + "），不能独立作为背景";
        } else if (e.type == "picture" || e.type == "image") {
            e.hint = "Picture 图片壁纸：暂未启用";
        } else {
            e.hint = "类型 " + e.type + " 暂不支持";
        }
        seen.insert(e.projectDir);
        out.push_back(std::move(e));
    }
}

std::vector<WeWallpaperEntry> scanAllWallpapers() {
    std::vector<WeWallpaperEntry> out;
    std::set<std::string> seen;
    const std::vector<std::wstring> libs = steamAppsDirectories();
    for (const std::wstring& lib : libs) {
        const fs::path steamapps(lib);
        scanProjectDirectory(steamapps / L"workshop" / L"content" / L"431960", "工坊", out, seen);
    }
    for (const std::wstring& lib : libs) {
        const fs::path projects = fs::path(lib) / L"common" / L"wallpaper_engine" / L"projects";
        scanProjectDirectory(projects / L"myprojects", "自建", out, seen);
        scanProjectDirectory(projects / L"defaultprojects", "默认", out, seen);
    }
    auto rankOf = [](const std::string& type) {
        if (type == "video") return 0;
        if (type == "picture" || type == "image") return 1;
        if (type == "scene") return 2;
        if (type == "web") return 3;
        if (type == "preset") return 4;
        return 5;
    };
    std::stable_sort(out.begin(), out.end(), [&](const WeWallpaperEntry& a, const WeWallpaperEntry& b) {
        if (a.playable != b.playable) return a.playable > b.playable;
        const int ra = rankOf(a.type);
        const int rb = rankOf(b.type);
        if (ra != rb) return ra < rb;
        return lowerAscii(a.title) < lowerAscii(b.title);
    });
    return out;
}

std::vector<WeWallpaperEntry>& wallpaperCache() {
    static std::vector<WeWallpaperEntry> cache;
    return cache;
}

// ------------------------- Video 背景：libVLC vmem 解码 -------------------------

struct AlignedBuffer {
    unsigned char* data = nullptr;
    size_t size = 0;
    AlignedBuffer() = default;
    ~AlignedBuffer() { if (data != nullptr) _aligned_free(data); }
    AlignedBuffer(const AlignedBuffer&) = delete;
    AlignedBuffer& operator=(const AlignedBuffer&) = delete;
    void resize(size_t n) {
        if (n == size) return;
        if (data != nullptr) { _aligned_free(data); data = nullptr; size = 0; }
        if (n > 0) {
            data = (unsigned char*)_aligned_malloc(n, 64);
            if (data != nullptr) size = n;
        }
    }
    void swap(AlignedBuffer& other) {
        std::swap(data, other.data);
        std::swap(size, other.size);
    }
};

typedef void* (*VmemLockFn)(void*, void**);
typedef void (*VmemUnlockFn)(void*, void*, void* const*);
typedef void (*VmemDisplayFn)(void*, void*);
typedef unsigned (*VmemFormatFn)(void**, char*, unsigned*, unsigned*, unsigned*, unsigned*);
typedef void (*VmemCleanupFn)(void*);

typedef void* (*PfnVlcNew)(int, const char* const*);
typedef void (*PfnVlcRelease)(void*);
typedef void* (*PfnMediaNewPath)(void*, const char*);
typedef void (*PfnMediaAddOption)(void*, const char*);
typedef void (*PfnMediaRelease)(void*);
typedef void* (*PfnMediaPlayerNewFromMedia)(void*);
typedef void (*PfnMediaPlayerRelease)(void*);
typedef int (*PfnMediaPlayerPlay)(void*);
typedef void (*PfnMediaPlayerStop)(void*);
typedef void (*PfnMediaPlayerSetPause)(void*, int);
typedef void (*PfnVideoSetCallbacks)(void*, VmemLockFn, VmemUnlockFn, VmemDisplayFn, void*);
typedef void (*PfnVideoSetFormatCallbacks)(void*, VmemFormatFn, VmemCleanupFn);

struct VideoState {
    bool apiTried = false;
    bool apiOk = false;
    HMODULE lib = nullptr;
    PfnVlcNew vlcNew = nullptr;
    PfnVlcRelease vlcRelease = nullptr;
    PfnMediaNewPath mediaNewPath = nullptr;
    PfnMediaAddOption mediaAddOption = nullptr;
    PfnMediaRelease mediaRelease = nullptr;
    PfnMediaPlayerNewFromMedia playerNewFromMedia = nullptr;
    PfnMediaPlayerRelease playerRelease = nullptr;
    PfnMediaPlayerPlay playerPlay = nullptr;
    PfnMediaPlayerStop playerStop = nullptr;
    PfnMediaPlayerSetPause playerSetPause = nullptr;
    PfnVideoSetCallbacks videoSetCallbacks = nullptr;
    PfnVideoSetFormatCallbacks videoSetFormatCallbacks = nullptr;
    void* instance = nullptr;
    void* media = nullptr;
    void* player = nullptr;
    std::mutex mutex;
    AlignedBuffer back;
    AlignedBuffer front;
    int videoW = 0;
    int videoH = 0;
    int frontW = 0;
    int frontH = 0;
    uint64_t frameSeq = 0;
    uint64_t uploadedSeq = 0;
    uint64_t lastUploadTick = 0;
    uint64_t startTick = 0;
    GLuint texture = 0;
    int texW = 0;
    int texH = 0;
    std::atomic<int> targetW{1280};
    std::atomic<int> targetH{800};
    int requestedW = 1280;
    int requestedH = 800;
    std::string performance = "balanced";  // saver / balanced / high
    int uploadIntervalMs = 28;
    GLuint prevTexture = 0;
    int prevTexW = 0;
    int prevTexH = 0;
    uint64_t fadeStartTick = 0;
    bool needNewTexture = false;
    uint64_t lastCacheSaveTick = 0;
    int capW = 0;
    int capH = 0;
    int pendingW = 0;          // 待生效的目标分辨率（窗口拖动时做 250ms 防抖）
    int pendingH = 0;
    uint64_t pendingSince = 0;
    std::string path;
    bool failed = false;
    bool suspended = false;
    bool selfPaused = false;
    std::vector<unsigned char> scratch;
};

VideoState& videoState() {
    static VideoState st;
    return st;
}

void* vmemLock(void* opaque, void** planes) {
    VideoState* st = static_cast<VideoState*>(opaque);
    if (st == nullptr) return nullptr;
    std::lock_guard<std::mutex> lock(st->mutex);
    if (st->back.data == nullptr) return nullptr;
    planes[0] = st->back.data;
    return st->back.data;
}

void vmemUnlock(void* opaque, void* picture, void* const* planes) {
    (void)picture;
    (void)planes;
    VideoState* st = static_cast<VideoState*>(opaque);
    if (st == nullptr) return;
    std::lock_guard<std::mutex> lock(st->mutex);
    if (st->back.data == nullptr || st->front.data == nullptr) return;
    st->front.swap(st->back);
    st->frontW = st->videoW;
    st->frontH = st->videoH;
    st->frameSeq += 1;
}

void vmemDisplay(void* opaque, void* picture) {
    (void)opaque;
    (void)picture;
}

unsigned vmemFormat(void** opaque, char* chroma, unsigned* width, unsigned* height,
                    unsigned* pitches, unsigned* lines) {
    VideoState* st = (opaque != nullptr) ? static_cast<VideoState*>(*opaque) : nullptr;
    if (st == nullptr || width == nullptr || height == nullptr || pitches == nullptr ||
        lines == nullptr) {
        return 0;
    }
    unsigned w = *width;
    unsigned h = *height;
    if (w == 0 || h == 0 || w > 8192 || h > 8192) return 0;
    // 背景解码上限按当前渲染区域自适应（窗口/全屏各自覆盖，最高 3840×2160；详见 WeWallpaperSetTargetSize）。
    const unsigned maxW = (unsigned)std::max(320, st->targetW.load());
    const unsigned maxH = (unsigned)std::max(240, st->targetH.load());
    if (w > maxW || h > maxH) {
        const double sx = (double)maxW / (double)w;
        const double sy = (double)maxH / (double)h;
        const double scale = sx < sy ? sx : sy;
        unsigned nw = (unsigned)((double)w * scale);
        unsigned nh = (unsigned)((double)h * scale);
        if (nw < 2) nw = 2;
        if (nh < 2) nh = 2;
        nw &= ~1u;
        nh &= ~1u;
        w = nw;
        h = nh;
        *width = w;
        *height = h;
    }
    std::memcpy(chroma, "RV32", 4);
    std::lock_guard<std::mutex> lock(st->mutex);
    const size_t bytes = (size_t)w * (size_t)h * 4;
    st->back.resize(bytes);
    st->front.resize(bytes);
    if (st->back.data == nullptr || st->front.data == nullptr) return 0;
    st->videoW = (int)w;
    st->videoH = (int)h;
    pitches[0] = w * 4;
    lines[0] = h;
    return 1;
}

void vmemCleanup(void* opaque) {
    VideoState* st = static_cast<VideoState*>(opaque);
    if (st == nullptr) return;
    std::lock_guard<std::mutex> lock(st->mutex);
    st->back.resize(0);
    st->front.resize(0);
    st->videoW = 0;
    st->videoH = 0;
    st->frameSeq = 0;
    st->uploadedSeq = 0;
}

bool loadVideoApi(VideoState& st) {
    if (st.apiTried) return st.apiOk;
    st.apiTried = true;
    std::vector<std::wstring> candidates;
    wchar_t envBuffer[32768] = {};
    const DWORD envLen = GetEnvironmentVariableW(L"BILIMUSIC_VLC_DIR", envBuffer, 32767);
    if (envLen > 0) candidates.push_back(std::wstring(envBuffer) + L"\\libvlc.dll");
    const std::wstring exe = executableDir();
    candidates.push_back(exe + L"\\vlc\\libvlc.dll");
    candidates.push_back(exe + L"\\libvlc.dll");
    candidates.push_back(L"C:\\Program Files\\VideoLAN\\VLC\\libvlc.dll");
    candidates.push_back(L"C:\\Program Files (x86)\\VideoLAN\\VLC\\libvlc.dll");
    std::wstring dllPath;
    for (const std::wstring& candidate : candidates) {
        if (isRegularFile(fs::path(candidate))) { dllPath = candidate; break; }
    }
    if (dllPath.empty()) {
        AppLog::warn("WeWallpaper", "找不到 libvlc.dll，视频壁纸不可用");
        return false;
    }
    const std::wstring dir = fs::path(dllPath).parent_path().wstring();
    SetDllDirectoryW(dir.c_str());
    SetEnvironmentVariableW(L"VLC_PLUGIN_PATH", (dir + L"\\plugins").c_str());
    st.lib = LoadLibraryW(dllPath.c_str());
    if (st.lib == nullptr) {
        AppLog::warn("WeWallpaper", "加载 libvlc.dll 失败，视频壁纸不可用");
        return false;
    }
    auto load = [&](auto& out, const char* name) {
        out = reinterpret_cast<std::decay_t<decltype(out)>>(GetProcAddress(st.lib, name));
        return out != nullptr;
    };
    bool ok = true;
    ok = load(st.vlcNew, "libvlc_new") && ok;
    ok = load(st.vlcRelease, "libvlc_release") && ok;
    ok = load(st.mediaNewPath, "libvlc_media_new_path") && ok;
    ok = load(st.mediaAddOption, "libvlc_media_add_option") && ok;
    ok = load(st.mediaRelease, "libvlc_media_release") && ok;
    ok = load(st.playerNewFromMedia, "libvlc_media_player_new_from_media") && ok;
    ok = load(st.playerRelease, "libvlc_media_player_release") && ok;
    ok = load(st.playerPlay, "libvlc_media_player_play") && ok;
    ok = load(st.playerStop, "libvlc_media_player_stop") && ok;
    ok = load(st.playerSetPause, "libvlc_media_player_set_pause") && ok;
    ok = load(st.videoSetCallbacks, "libvlc_video_set_callbacks") && ok;
    ok = load(st.videoSetFormatCallbacks, "libvlc_video_set_format_callbacks") && ok;
    if (!ok) {
        AppLog::warn("WeWallpaper", "libvlc.dll 缺少 vmem 视频接口，视频壁纸不可用");
        return false;
    }
    st.apiOk = true;
    return true;
}

void stopVideo(VideoState& st) {
    if (st.player != nullptr && st.playerStop != nullptr) {
        st.playerStop(st.player);
    }
    if (st.player != nullptr && st.playerRelease != nullptr) st.playerRelease(st.player);
    st.player = nullptr;
    if (st.media != nullptr && st.mediaRelease != nullptr) st.mediaRelease(st.media);
    st.media = nullptr;
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.back.resize(0);
        st.front.resize(0);
        st.videoW = st.videoH = 0;
        st.frontW = st.frontH = 0;
        st.frameSeq = 0;
        st.uploadedSeq = 0;
    }
    st.scratch.clear();
    if (st.prevTexture != 0) {
        GLuint prev = st.prevTexture;
        glDeleteTextures(1, &prev);
        st.prevTexture = 0;
        st.prevTexW = 0;
        st.prevTexH = 0;
        st.fadeStartTick = 0;
    }
    st.needNewTexture = (st.texture != 0);
    st.path.clear();
    st.failed = false;
    st.selfPaused = false;
    st.startTick = 0;
    st.lastUploadTick = 0;
    st.capW = 0;
    st.capH = 0;
    st.pendingW = 0;
    st.pendingH = 0;
    st.pendingSince = 0;
}

bool startVideo(VideoState& st, const WeWallpaperEntry& entry) {
    stopVideo(st);
    const std::string projectDir = entry.projectDir;
    if (st.suspended) return false;
    if (!loadVideoApi(st)) {
        st.path = projectDir;
        st.failed = true;
        return false;
    }
    if (st.instance == nullptr) {
        const char* args[] = {"--no-audio", "--no-video-title-show", "--quiet", "--no-osd"};
        st.instance = st.vlcNew(4, args);
        if (st.instance == nullptr) {
            AppLog::warn("WeWallpaper", "创建 libvlc 视频实例失败，视频壁纸不可用");
            st.path = projectDir;
            st.failed = true;
            return false;
        }
    }
    const fs::path mediaPath = fs::path(utf8ToWideLocal(projectDir)) /
                               utf8ToWideLocal(entry.entryFile);
    st.media = st.mediaNewPath(st.instance, wideToUtf8Local(mediaPath.wstring()).c_str());
    if (st.media == nullptr) {
        AppLog::warn("WeWallpaper", "视频壁纸无法打开：" + wideToUtf8Local(mediaPath.wstring()));
        st.path = projectDir;
        st.failed = true;
        return false;
    }
    st.mediaAddOption(st.media, ":input-repeat=65535");
    st.mediaAddOption(st.media, ":no-audio");
    st.mediaAddOption(st.media, ":no-sub-autodetect-file");
    st.player = st.playerNewFromMedia(st.media);
    if (st.player == nullptr) {
        AppLog::warn("WeWallpaper", "视频壁纸无法创建播放器");
        st.mediaRelease(st.media);
        st.media = nullptr;
        st.path = projectDir;
        st.failed = true;
        return false;
    }
    st.videoSetCallbacks(st.player, &vmemLock, &vmemUnlock, &vmemDisplay, &st);
    st.videoSetFormatCallbacks(st.player, &vmemFormat, &vmemCleanup);
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.frameSeq = 0;
        st.uploadedSeq = 0;
        st.videoW = st.videoH = 0;
        st.frontW = st.frontH = 0;
    }
    st.startTick = GetTickCount64();
    st.capW = st.targetW.load();
    st.capH = st.targetH.load();
    st.path = projectDir;
    st.failed = false;
    if (st.playerPlay(st.player) != 0) {
        AppLog::warn("WeWallpaper", "视频壁纸起播失败：" + entry.title);
        stopVideo(st);
        st.path = projectDir;
        st.failed = true;
        return false;
    }
    AppLog::info("WeWallpaper", "开始视频壁纸：" + entry.title + "（" + wideToUtf8Local(mediaPath.wstring()) + "）");
    return true;
}

}  // namespace

std::string WeWallpaperTypeLabel(const std::string& type) {
    if (type == "video") return "视频";
    if (type == "scene") return "场景";
    if (type == "web") return "网页";
    if (type == "preset") return "预设";
    if (type == "picture" || type == "image") return "图片";
    return "其他";
}

const std::vector<WeWallpaperEntry>& WeWallpapers(bool refresh) {
    static bool scanned = false;
    std::vector<WeWallpaperEntry>& cache = wallpaperCache();
    if (!scanned || refresh) {
        const uint64_t scanStart = GetTickCount64();
        cache = scanAllWallpapers();
        scanned = true;
        int videos = 0, scenes = 0, webs = 0, presets = 0, other = 0;
        for (const WeWallpaperEntry& e : cache) {
            if (e.type == "video") ++videos;
            else if (e.type == "scene") ++scenes;
            else if (e.type == "web") ++webs;
            else if (e.type == "preset") ++presets;
            else ++other;
        }
        AppLog::info("WeWallpaper", "扫描本机 Wallpaper Engine 壁纸：" + std::to_string(cache.size()) +
                                         " 个（视频 " + std::to_string(videos) + "，场景 " +
                                         std::to_string(scenes) + "，网页 " + std::to_string(webs) +
                                         "，预设 " + std::to_string(presets) + "，其他 " +
                                         std::to_string(other) + "，耗时 " +
                                         std::to_string(GetTickCount64() - scanStart) + " ms）");
    }
    return cache;
}

const WeWallpaperEntry* FindWeWallpaper(const std::string& projectDir) {
    if (projectDir.empty()) return nullptr;
    for (const WeWallpaperEntry& e : WeWallpapers()) {
        if (e.projectDir == projectDir) return &e;
    }
    return nullptr;
}

ImTextureID WeWallpaperTexture(const std::string& wantedProjectDir, int* outWidth, int* outHeight) {
    if (outWidth != nullptr) *outWidth = 0;
    if (outHeight != nullptr) *outHeight = 0;
    VideoState& st = videoState();
    const WeWallpaperEntry* entry = wantedProjectDir.empty() ? nullptr : FindWeWallpaper(wantedProjectDir);
    const bool usable = entry != nullptr && entry->playable && entry->type == "video";
    if (!usable) {
        if (!st.path.empty() || st.player != nullptr) {
            AppLog::info("WeWallpaper", "停止视频壁纸");
            stopVideo(st);
        }
        return 0;
    }
    const std::string cacheKey = "video|" + wantedProjectDir + "|" + entry->entryFile;
    auto returnHeld = [&]() -> ImTextureID {
        if (st.texture == 0) return 0;
        if (outWidth != nullptr) *outWidth = st.texW;
        if (outHeight != nullptr) *outHeight = st.texH;
        return (ImTextureID)(intptr_t)st.texture;
    };
    if (st.texture == 0 && wglGetCurrentContext() != nullptr) {
        std::vector<unsigned char> cached;
        int cw = 0, ch = 0;
        if (WallpaperLastFrameLoad(cacheKey, &cached, &cw, &ch)) {
            GLuint tex = 0;
            glGenTextures(1, &tex);
            glBindTexture(GL_TEXTURE_2D, tex);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, cw, ch, 0, GL_RGB, GL_UNSIGNED_BYTE, cached.data());
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            st.texture = tex;
            st.texW = cw;
            st.texH = ch;
            st.needNewTexture = true;
            AppLog::info("WeWallpaper", "已载入上次视频画面 " + std::to_string(cw) + "x" + std::to_string(ch) + " 作为启动占位");
        }
    }
    if (st.path == wantedProjectDir && st.failed) return returnHeld();
    {
        const int tw = st.targetW.load();
        const int th = st.targetH.load();
        if (st.player != nullptr && (st.capW != tw || st.capH != th)) {
            // 进入沉浸式/全屏或改变窗口大小：按新的分辨率上限重开视频，避免低分辨率放大发糊。
            // 窗口拖动会逐帧改变目标尺寸，做 250ms 防抖，避免连续重启解码。
            if (st.pendingW != tw || st.pendingH != th) {
                st.pendingW = tw;
                st.pendingH = th;
                st.pendingSince = GetTickCount64();
            } else if (GetTickCount64() - st.pendingSince >= 250) {
                AppLog::info("WeWallpaper", "显示尺寸变化，按 " + std::to_string(tw) + "x" +
                                                 std::to_string(th) + " 上限重开视频壁纸");
                stopVideo(st);
            }
        } else if (st.pendingW != 0 || st.pendingH != 0) {
            st.pendingW = 0;
            st.pendingH = 0;
            st.pendingSince = 0;
        }
    }
    if (st.path != wantedProjectDir || (st.player == nullptr && !st.failed)) {
        if (!startVideo(st, *entry)) return returnHeld();
    }
    if (st.player == nullptr || st.failed) return returnHeld();
    int w = 0;
    int h = 0;
    bool hasNewFrame = false;
    uint64_t seq = 0;
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        seq = st.frameSeq;
        const uint64_t nowTick = GetTickCount64();
        const bool uploadDue = st.lastUploadTick == 0 ||
                               nowTick - st.lastUploadTick >= (uint64_t)st.uploadIntervalMs;
        if (seq != 0 && seq != st.uploadedSeq && uploadDue) {
            w = st.frontW;
            h = st.frontH;
            if (w > 0 && h > 0 && st.front.data != nullptr) {
                const size_t bytes = (size_t)w * (size_t)h * 4;
                st.scratch.resize(bytes);
                std::memcpy(st.scratch.data(), st.front.data, bytes);
                st.uploadedSeq = seq;
                st.lastUploadTick = nowTick;
                hasNewFrame = true;
            }
        }
    }
    if (hasNewFrame) {
        // RV32 在小端内存里是 B,G,R,X；转成 RGBA 并把 alpha 置 255。
        unsigned char* pixels = st.scratch.data();
        const size_t count = (size_t)w * (size_t)h;
        for (size_t i = 0; i < count; ++i) {
            unsigned char* p = pixels + i * 4;
            const unsigned char b = p[0];
            p[0] = p[2];
            p[2] = b;
            p[3] = 255;
        }
        if (st.texture == 0 || st.needNewTexture) {
            GLuint texture = 0;
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            if (st.prevTexture != 0) {
                GLuint prev = st.prevTexture;
                glDeleteTextures(1, &prev);
                st.prevTexture = 0;
            }
            if (st.texture != 0) {
                st.prevTexture = st.texture;
                st.prevTexW = st.texW;
                st.prevTexH = st.texH;
                st.fadeStartTick = GetTickCount64();
            }
            st.texture = texture;
            st.texW = w;
            st.texH = h;
            st.needNewTexture = false;
            AppLog::info("WeWallpaper", "视频壁纸出画：" + std::to_string(w) + "x" + std::to_string(h) +
                                            " " + entry->title + "，档位 " + st.performance);
        } else {
            glBindTexture(GL_TEXTURE_2D, st.texture);
            if (w != st.texW || h != st.texH) {
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
                st.texW = w;
                st.texH = h;
                AppLog::info("WeWallpaper", "视频壁纸出画：" + std::to_string(w) + "x" + std::to_string(h) +
                                                " " + entry->title + "，档位 " + st.performance);
            } else {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            }
        }
        const uint64_t saveNow = GetTickCount64();
        if (st.lastCacheSaveTick == 0 || saveNow - st.lastCacheSaveTick >= 8000) {
            st.lastCacheSaveTick = saveNow;
            std::vector<unsigned char> rgb((size_t)w * (size_t)h * 3);
            for (size_t i = 0; i < (size_t)w * (size_t)h; ++i) {
                rgb[i * 3 + 0] = pixels[i * 4 + 0];
                rgb[i * 3 + 1] = pixels[i * 4 + 1];
                rgb[i * 3 + 2] = pixels[i * 4 + 2];
            }
            WallpaperLastFrameSaveAsync(cacheKey, rgb.data(), w, h);
        }
    }
    if (seq == 0) {
        if (st.startTick != 0 && GetTickCount64() - st.startTick > 10000) {
            AppLog::warn("WeWallpaper", "视频壁纸 10 秒内没有画面，回退封面氛围：" + entry->title);
            stopVideo(st);
            st.path = wantedProjectDir;
            st.failed = true;
            return returnHeld();
        }
        return returnHeld();
    }
    if (outWidth != nullptr) *outWidth = st.texW;
    if (outHeight != nullptr) *outHeight = st.texH;
    return (ImTextureID)(intptr_t)st.texture;
}

void recomputeVideoTarget(VideoState& st) {
    int w = std::max(1, st.requestedW);
    int h = std::max(1, st.requestedH);
    // 高清档：窗口态也至少按屏幕原生像素解码（高配独显可选，增加 CPU/GPU 换取更细腻画面）。
    if (st.performance == "high") {
        w = std::max(w, std::max(1, GetSystemMetrics(SM_CXSCREEN)));
        h = std::max(h, std::max(1, GetSystemMetrics(SM_CYSCREEN)));
    }
    // 按当前渲染区域的 cover 需求给视频解码上限：一段 16:9 视频在任何宽高比区域铺满时，
    // 至少需要 max(w, h*16/9) × max(h, w*9/16) 像素才能做到 1 纹理像素 ≥ 1 显示像素。
    const double needW = std::max((double)w, (double)h * 16.0 / 9.0);
    const double needH = std::max((double)h, (double)w * 9.0 / 16.0);
    int tw = (int)std::ceil(needW / 128.0 - 1e-6) * 128;
    int th = (int)std::ceil(needH / 128.0 - 1e-6) * 128;
    if (st.performance == "saver") {
        tw = (int)std::ceil((double)tw * 0.7 / 128.0 - 1e-6) * 128;
        th = (int)std::ceil((double)th * 0.7 / 128.0 - 1e-6) * 128;
        tw = std::clamp(tw, 960, 3840);
        th = std::clamp(th, 540, 2160);
    } else {
        tw = std::clamp(tw, 1280, 3840);
        th = std::clamp(th, 720, 2160);
    }
    st.targetW.store(tw);
    st.targetH.store(th);
}

void WeWallpaperSetTargetSize(int width, int height) {
    VideoState& st = videoState();
    st.requestedW = std::max(1, width);
    st.requestedH = std::max(1, height);
    recomputeVideoTarget(st);
}

void WeWallpaperSetPerformance(const std::string& profile) {
    VideoState& st = videoState();
    const std::string p = (profile == "saver" || profile == "high") ? profile : "balanced";
    if (p == st.performance) return;
    st.performance = p;
    st.uploadIntervalMs = (p == "saver") ? 40 : 28;
    recomputeVideoTarget(st);
}

void WeWallpaperSetForeground(bool foreground) {
    (void)foreground;  // 视频解码由 libVLC 驱动；失焦降帧只作用于场景/网页抓帧
}

ImTextureID WeWallpaperPreviousTexture(int* outWidth, int* outHeight, float* alpha) {
    if (outWidth != nullptr) *outWidth = 0;
    if (outHeight != nullptr) *outHeight = 0;
    if (alpha != nullptr) *alpha = 1.0f;
    VideoState& st = videoState();
    if (st.prevTexture == 0) return 0;
    const double t = (double)(GetTickCount64() - st.fadeStartTick) / 280.0;
    if (t >= 1.0) {
        GLuint prev = st.prevTexture;
        glDeleteTextures(1, &prev);
        st.prevTexture = 0;
        st.prevTexW = 0;
        st.prevTexH = 0;
        st.fadeStartTick = 0;
        return 0;
    }
    if (alpha != nullptr) *alpha = (float)t;
    if (outWidth != nullptr) *outWidth = st.prevTexW;
    if (outHeight != nullptr) *outHeight = st.prevTexH;
    return (ImTextureID)(intptr_t)st.prevTexture;
}

ImTextureID WeWallpaperLastTexture(int* outWidth, int* outHeight) {
    VideoState& st = videoState();
    if (outWidth != nullptr) *outWidth = 0;
    if (outHeight != nullptr) *outHeight = 0;
    if (st.texture == 0) return 0;
    if (outWidth != nullptr) *outWidth = st.texW;
    if (outHeight != nullptr) *outHeight = st.texH;
    return (ImTextureID)(intptr_t)st.texture;
}

void WeWallpaperSetSuspended(bool suspended) {
    VideoState& st = videoState();
    if (st.suspended == suspended) return;
    st.suspended = suspended;
    if (st.player != nullptr && st.playerSetPause != nullptr) {
        if (suspended) {
            st.playerSetPause(st.player, 1);
            st.selfPaused = true;
        } else if (st.selfPaused) {
            st.playerSetPause(st.player, 0);
            st.selfPaused = false;
        }
    }
}

void WeWallpaperShutdown() {
    VideoState& st = videoState();
    stopVideo(st);
    if (st.prevTexture != 0) {
        GLuint prev = st.prevTexture;
        glDeleteTextures(1, &prev);
        st.prevTexture = 0;
    }
    if (st.texture != 0) {
        GLuint texture = st.texture;
        glDeleteTextures(1, &texture);
        st.texture = 0;
    }
    st.texW = 0;
    st.texH = 0;
    if (st.instance != nullptr && st.vlcRelease != nullptr) {
        st.vlcRelease(st.instance);
        st.instance = nullptr;
    }
}

}  // namespace Ui
