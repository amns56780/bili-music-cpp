#include "app/App.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <random>
#include <set>
#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <GLFW/glfw3.h>

#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>

#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include "media/AudioFileInfo.h"
#include "media/AudioSpectrum.h"
#include "net/HttpClient.h"
#include "ui/Components.h"
#include "ui/ImageCache.h"
#include "ui/PlayBar.h"
#include "ui/PlaylistPage.h"
#include "ui/Sidebar.h"
#include "ui/Theme.h"
#include "ui/TitleBar.h"
#include "ui/WeWallpaper.h"
#include "ui/WebSceneWallpaper.h"
#include "ui/WindowFrame.h"
#include "util/AppLog.h"
#include "util/ClipboardLink.h"
#include "util/ShareLink.h"

namespace {

constexpr const char* kReferer = "https://www.bilibili.com/";
constexpr const char* kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/126.0.0.0 Safari/537.36";

std::string wideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size, nullptr,
                        nullptr);
    return out;
}

std::wstring chooseFolderW() {
    BROWSEINFOW browse{};
    browse.lpszTitle = L"选择本地音乐文件夹";
    browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_EDITBOX;
    LPITEMIDLIST item = SHBrowseForFolderW(&browse);
    if (item == nullptr) return {};
    wchar_t path[MAX_PATH] = {};
    const bool ok = SHGetPathFromIDListW(item, path) != FALSE;
    CoTaskMemFree(item);
    if (!ok) return {};
    return path;
}

std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

std::filesystem::path pathFromUtf8(const std::string& text) {
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t*>(text.data()), text.size()));
}

bool isAudioFileName(const std::filesystem::path& path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    static const std::set<std::string> kAudioExtensions = {
        ".mp3", ".flac", ".wav", ".m4a", ".aac", ".ogg", ".opus", ".wma", ".ape"};
    return kAudioExtensions.count(extension) != 0;
}

std::vector<std::string> scanAudioFiles(const std::wstring& root) {
    std::vector<std::string> files;
    std::error_code error;
    std::filesystem::recursive_directory_iterator it(
        std::filesystem::path(root), std::filesystem::directory_options::skip_permission_denied,
        error);
    const std::filesystem::recursive_directory_iterator end;
    for (; it != end; it.increment(error)) {
        if (error) {
            error.clear();
            continue;
        }
        if (!it->is_regular_file(error)) continue;
        if (isAudioFileName(it->path())) files.push_back(pathToUtf8(it->path()));
    }
    return files;
}

std::string sanitizeFileName(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
            c == '>' || c == '|') {
            out.push_back('_');
        } else {
            out.push_back(c);
        }
    }
    if (out.size() > 80) out.resize(80);
    return out;
}

bool writeBinaryFile(const std::wstring& path, const std::string& bytes) {
    std::FILE* file = _wfopen(path.c_str(), L"wb");
    if (file == nullptr) return false;
    const size_t written = std::fwrite(bytes.data(), 1, bytes.size(), file);
    std::fclose(file);
    return written == bytes.size();
}

// ---------------- 整首播放缓存 ----------------
std::wstring utf8ToWide(const std::string& text);  // 定义在下方

std::wstring playbackCacheDir() { return LibraryStore::dataDir() + L"\\cache"; }

std::wstring playbackCacheFile(const std::string& bvid, int qualityKey) {
    return playbackCacheDir() + L"\\" + utf8ToWide(bvid) + L"_" + std::to_wstring(qualityKey) +
           L".m4s";
}

bool cacheFileUsable(const std::wstring& path) {
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    const bool ok = GetFileSizeEx(handle, &size) != FALSE;
    CloseHandle(handle);
    return ok && size.QuadPart > 100 * 1024;
}

void removePlaybackCacheFiles() {
    const std::wstring dir = playbackCacheDir();
    WIN32_FIND_DATAW data{};
    HANDLE handle = FindFirstFileW((dir + L"\\*").c_str(), &data);
    if (handle == INVALID_HANDLE_VALUE) return;
    do {
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        DeleteFileW((dir + L"\\" + data.cFileName).c_str());
    } while (FindNextFileW(handle, &data) != FALSE);
    FindClose(handle);
}

std::wstring chooseImageFileW(const wchar_t* title = L"选择歌单封面图片") {
    wchar_t fileBuffer[32768] = {};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.lpstrFilter = L"图片 (*.png;*.jpg;*.jpeg;*.bmp;*.webp)\0*.png;*.jpg;*.jpeg;*.bmp;*.webp\0所有文件\0*.*\0";
    dialog.lpstrFile = fileBuffer;
    dialog.nMaxFile = (DWORD)(sizeof(fileBuffer) / sizeof(wchar_t));
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    dialog.lpstrTitle = title;
    if (GetOpenFileNameW(&dialog) == FALSE) return {};
    return fileBuffer;
}

std::wstring utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), nullptr, 0);
    std::wstring out((size_t)size, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), (int)text.size(), out.data(), size);
    return out;
}

std::string qualityLabel(int qualityId) {
    switch (qualityId) {
        case 30216: return "64K";
        case 30232: return "132K";
        case 30280: return "192K";
        case 30250: return "杜比全景声";
        case 30251: return "Hi-Res 无损";
        default: return qualityId > 0 ? ("音质 " + std::to_string(qualityId)) : "在线";
    }
}

std::string qualityKeyForId(int qualityId) {
    switch (qualityId) {
        case 30280: return "Q192";
        case 30232: return "Q132";
        case 30216: return "Q64";
        case 30251: return "HIRES";
        case 30250: return "DOLBY";
        default: return "AUTO";
    }
}

int qualityIdForKey(const std::string& key) {
    if (key == "Q192") return 30280;
    if (key == "Q132") return 30232;
    if (key == "Q64") return 30216;
    if (key == "HIRES") return 30251;
    if (key == "DOLBY") return 30250;
    return 0;
}

std::string qualityNameForId(int qualityId) {
    switch (qualityId) {
        case 30280: return "192K";
        case 30232: return "132K";
        case 30216: return "64K";
        case 30251: return "Hi-Res";
        case 30250: return "杜比";
        default: return "自动";
    }
}

void drawQrCode(const util::QrMatrix& matrix, ImVec2 topLeft, float targetSize) {
    if (!matrix.valid()) return;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const int modules = matrix.size;
    float moduleSize = std::floor(targetSize / (float)modules);
    if (moduleSize < 1.0f) moduleSize = 1.0f;
    const float pixelSize = moduleSize * (float)modules;
    const float padding = 10.0f;
    draw->AddRectFilled(ImVec2(topLeft.x - padding, topLeft.y - padding),
                        ImVec2(topLeft.x + pixelSize + padding, topLeft.y + pixelSize + padding),
                        IM_COL32(255, 255, 255, 255), 8.0f);
    for (int y = 0; y < modules; ++y) {
        for (int x = 0; x < modules; ++x) {
            if (matrix.modules[(size_t)y * (size_t)modules + (size_t)x] == 0) continue;
            draw->AddRectFilled(
                ImVec2(topLeft.x + x * moduleSize, topLeft.y + y * moduleSize),
                ImVec2(topLeft.x + (x + 1) * moduleSize, topLeft.y + (y + 1) * moduleSize),
                IM_COL32(16, 16, 18, 255));
        }
    }
}

// 从「纯数字 / 空间主页链接 / 合集链接」里解析 id
long long parseIdAfter(const std::string& input, const char* marker) {
    const std::string key(marker);
    const size_t pos = input.find(key);
    if (pos == std::string::npos) return 0;
    size_t begin = pos + key.size();
    size_t end = begin;
    while (end < input.size() && input[end] >= '0' && input[end] <= '9') ++end;
    if (end == begin) return 0;
    try {
        return std::stoll(input.substr(begin, end - begin));
    } catch (const std::exception&) {
        return 0;
    }
}

bool isAllDigitsString(const std::string& text) {
    if (text.empty()) return false;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
    }
    return true;
}

long long parseSpaceMidInput(const std::string& rawInput) {
    const std::string input = rawInput;
    if (isAllDigitsString(input)) {
        try {
            return std::stoll(input);
        } catch (const std::exception&) {
            return 0;
        }
    }
    long long mid = parseIdAfter(input, "space.bilibili.com/");
    if (mid > 0) return mid;
    return parseIdAfter(input, "uid=");
}

long long parseSeasonIdInput(const std::string& rawInput) {
    const std::string input = rawInput;
    if (isAllDigitsString(input)) {
        try {
            return std::stoll(input);
        } catch (const std::exception&) {
            return 0;
        }
    }
    long long id = parseIdAfter(input, "season_id=");
    if (id > 0) return id;
    id = parseIdAfter(input, "/lists/");
    if (id > 0) return id;
    return parseIdAfter(input, "seasonId=");
}

std::string formatModeName(int mode) {
    switch (mode) {
        case 0: return "顺序播放";
        case 2: return "单曲循环";
        case 3: return "随机播放";
        default: return "列表循环";
    }
}

}  // namespace

namespace {

// 单曲（播放条/沉浸页）封面只跟随这首歌本身：优先歌曲封面；本地文件没有内嵌封面时
// 保持空串让 CoverTextureFor 显示默认占位；在线歌曲缺封面时用“所属歌单”封面兜底，
// 而不是拿左侧当前选中的歌单封面顶替（切歌单不该改变正在播放的单曲封面）。
void fillSingleCover(const StoredSong* song, const std::vector<StoredPlaylist>& playlists,
                     std::string* coverUrl, std::string* coverPath) {
    if (song == nullptr) return;
    if (!song->coverUrl.empty()) {
        *coverUrl = song->coverUrl;
        return;
    }
    if (!song->localPath.empty()) return;
    for (const StoredPlaylist& playlist : playlists) {
        if (playlist.id != song->playlistId) continue;
        *coverUrl = playlist.coverUrl;
        *coverPath = playlist.coverPath;
        return;
    }
}

}  // namespace

void App::init(GLFWwindow* window) {
    window_ = window;
    AppLog::info("App", std::string("bilimusic v") + BILIMUSIC_VERSION + " 启动");
    Ui::InitStyle();
    Ui::InitFonts();
    bili_.init();
    qualityId_ = qualityIdForKey(bili_.getSetting("audio_quality"));
    // 播放模式（0 顺序 / 1 列表循环 / 2 单曲循环 / 3 随机）：记住上次的选择
    {
        const std::string modeSetting = bili_.getSetting("desktop.playmode");
        if (!modeSetting.empty()) {
            try {
                mode_ = std::max(0, std::min(3, std::stoi(modeSetting)));
            } catch (const std::exception&) {
            }
        }
    }

    // 倍速（默认 1×）与保调（默认保持音调）：和 Java 版设置共用同一 settings.json。
    {
        const std::string savedRate = bili_.getSetting("audio.playback_rate");
        if (!savedRate.empty()) {
            try {
                const float candidate = std::stof(savedRate);
                for (float option : Ui::kPlaybackRateOptions) {
                    if (std::fabs(option - candidate) < 0.001f) {
                        playbackRate_ = option;
                        break;
                    }
                }
            } catch (const std::exception&) {
            }
        }
        preservePitch_ = bili_.getSetting("audio.preserve_pitch") != "0";
        engine_.setPlaybackRate(playbackRate_);
        engine_.setPreservePitch(preservePitch_);
    }

    // 音频内核加载（libVLC/插件/WASAPI 探测）在冷启动时可能耗时数秒：放到后台线程，
    // UI 线程立即进入事件循环并显示加载画面，避免窗口超过 5 秒不取消息被 Windows 标记“未响应”。
    selectedOutputDeviceId_ = bili_.getSetting("audio.outputDevice");
    media::AudioSpectrum::setDevice(utf8ToWide(selectedOutputDeviceId_));  // 频谱跟随输出设备
    {
        const std::string savedVolume = bili_.getSetting("desktop.volume");
        if (!savedVolume.empty()) {
            try { volume_ = std::max(0, std::min(100, std::stoi(savedVolume))); } catch (const std::exception&) {}
        }
    }
    {
        const std::string cacheSetting = bili_.getSetting("audio.network_cache");
        if (!cacheSetting.empty()) {
            try { networkCacheSeconds_ = std::max(1, std::min(60, std::stoi(cacheSetting))); } catch (const std::exception&) {}
        }
    }
    engine_.setNetworkCacheMs(networkCacheSeconds_ * 1000);
    engine_.setAudioOutputDevice(selectedOutputDeviceId_);
    engine_.setVolume(volume_);
    engineInitError_.clear();
    engineInitOk_.store(false);
    engineInitDone_.store(false);
    engineInitApplied_ = false;
    engineInitThread_ = std::thread([this]() {
        std::string error;
        const bool ok = engine_.init(&error);
        engineInitError_ = error;
        engineInitOk_.store(ok, std::memory_order_relaxed);
        engineInitDone_.store(true, std::memory_order_release);
    });

    // 旧版本 httpGet 有 8 MiB 上限，超过这个体积的整首缓存只存了前一半（播一半就切歌）。
    // 升级后一次性清掉这些可疑缓存，让它们按新上限重新缓存。
    {
        const std::wstring cacheDir = playbackCacheDir();
        const std::wstring marker = cacheDir + L"\\.cache-v2-complete";
        if (GetFileAttributesW(marker.c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(cacheDir.c_str()) != INVALID_FILE_ATTRIBUTES) {
            int removed = 0;
            WIN32_FIND_DATAW data{};
            HANDLE find = FindFirstFileW((cacheDir + L"\\*_*.m4s").c_str(), &data);
            if (find != INVALID_HANDLE_VALUE) {
                do {
                    if (DeleteFileW((cacheDir + L"\\" + data.cFileName).c_str())) ++removed;
                } while (FindNextFileW(find, &data));
                FindClose(find);
            }
            HANDLE out = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                     FILE_ATTRIBUTE_NORMAL, nullptr);
            if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
            if (removed > 0) {
                AppLog::warn("App", "清理旧版截断缓存 " + std::to_string(removed) + " 个");
            }
        }
    }

    sidebarCollapsed_ = bili_.getSetting("ui.sidebar_collapsed") == "1";
    sidebarAnimWidth_ = sidebarCollapsed_ ? 0.0f : (float)Ui::Dimens::SidebarWidth;
    sidebarActionsExpanded_ = bili_.getSetting("ui.sidebar_actions_expanded") != "0";
    fullCacheEnabled_ = bili_.getSetting("audio.full_cache") != "0";
    backgroundMode_ = bili_.getSetting("ui.background_mode");
    backgroundImagePath_ = bili_.getSetting("ui.background_image");
    weWallpaperPath_ = bili_.getSetting("ui.we_wallpaper");
    immersiveKeepRight_ = bili_.getSetting("ui.immersive_keep_right") == "1";
    immersiveNoCenter_ = bili_.getSetting("ui.immersive_no_center") == "1";
    if (backgroundMode_ != "silk" && backgroundMode_ != "mist" && backgroundMode_ != "aurora" &&
        backgroundMode_ != "wallpaper" && backgroundMode_ != "image" && backgroundMode_ != "we") {
        backgroundMode_ = "silk";
    }
    if (backgroundMode_ == "we" && weWallpaperPath_.empty()) backgroundMode_ = "silk";
    // WE 壁纸性能档：默认均衡（保持 v59 的清晰度/占用），可选省电/高清。
    wePerformance_ = bili_.getSetting("ui.we_performance");
    if (wePerformance_ != "saver" && wePerformance_ != "high") wePerformance_ = "balanced";
    titleMarqueeEnabled_ = bili_.getSetting("ui.title_marquee") != "0";
    Ui::WeWallpaperSetPerformance(wePerformance_);
    Ui::WebWallpaperSetPerformance(wePerformance_);
    if (backgroundMode_ == "we" && !weWallpaperPath_.empty()) {
        // 启动时后台预生成壁纸预览缩略图；缓存/预览作为首帧前占位，避免先闪默认背景。
        const Ui::WeWallpaperEntry* curPreview = Ui::FindWeWallpaper(weWallpaperPath_);
        if (curPreview != nullptr && !curPreview->previewPath.empty()) {
            Ui::ThumbnailTextureFor(curPreview->previewPath, 512, 288);
        }
    }

    // 游戏内放歌（虚拟麦克风 BILIMUSIC）设置；不自动开启，避免一启动就采集主麦
    gameVoiceMixMic_ = bili_.getSetting("gameVoice.mixMic") == "1";
    {
        const std::string musicVol = bili_.getSetting("gameVoice.musicVolume");
        if (!musicVol.empty()) {
            try { gameVoiceMusicVolume_ = std::max(0, std::min(100, std::stoi(musicVol))); } catch (const std::exception&) {}
        }
        const std::string micVol = bili_.getSetting("gameVoice.micVolume");
        if (!micVol.empty()) {
            try { gameVoiceMicVolume_ = std::max(0, std::min(100, std::stoi(micVol))); } catch (const std::exception&) {}
        }
    }
    gameVoiceMicDevice_ = bili_.getSetting("gameVoice.micDevice");
    refreshGameVoiceState(true);

    // 恢复窗口位置/大小（Java 版同款 key）
    if (window_ != nullptr) {
        const std::string geometry = bili_.getSetting("window.geometry");
        int x = 0, y = 0, w = 0, h = 0;
        if (std::sscanf(geometry.c_str(), "%d,%d,%d,%d", &x, &y, &w, &h) == 4 && w >= 900 &&
            h >= 600 && x > -30000 && y > -30000) {
            glfwSetWindowSize(window_, w, h);
            glfwSetWindowPos(window_, x, y);
        }
    }

    std::string loadError;
    if (!store_.load(&loadError)) {
        setStatus(loadError, true);
    } else if (!store_.playlists().empty()) {
        selectPlaylist(store_.playlists().front().id);
    }
    if (store_.loaded()) backfillLocalDurations();

    if (bili_.hasCookie()) {
        setStatus("正在验证 B 站登录态…");
        startLoginCheck();
    }
}

void App::saveWindowState() {
    if (window_ == nullptr || immersiveFullscreen_) return;
    // 用 Win32 的真实窗口矩形：GLFW 的缓存可能在外部 SetWindowPos/拖动后还没刷新
    int x = 0, y = 0, w = 0, h = 0;
    HWND hwnd = glfwGetWin32Window(window_);
    RECT rect{};
    if (hwnd != nullptr && GetWindowRect(hwnd, &rect) != FALSE) {
        x = rect.left;
        y = rect.top;
        w = rect.right - rect.left;
        h = rect.bottom - rect.top;
    } else {
        glfwGetWindowPos(window_, &x, &y);
        glfwGetWindowSize(window_, &w, &h);
    }
    if (x > -30000 && y > -30000 && w > 300 && h > 300) {
        bili_.setSetting("window.geometry", std::to_string(x) + "," + std::to_string(y) + "," +
                                               std::to_string(w) + "," + std::to_string(h));
    }
    bili_.setSetting("desktop.volume", std::to_string(volume_));
}

void App::shutdown() {
    media::AudioSpectrum::stop();
    saveWindowState();
    if (engineInitThread_.joinable()) engineInitThread_.join();
    engine_.shutdown();
    gameVoice_.stop();
    Ui::WeWallpaperShutdown();
    Ui::WebWallpaperShutdown();
}

void App::setStatus(const std::string& text, bool isError) {
    status_ = text;
    statusError_ = isError;
}

const StoredPlaylist* App::currentPlaylist() const {
    for (const StoredPlaylist& playlist : store_.playlists()) {
        if (playlist.id == selectedPlaylistId_) return &playlist;
    }
    return nullptr;
}

std::vector<const StoredSong*> App::currentSongs() const {
    // 搜索是显示层过滤：完整歌单永远是下一首/随机/预取/播放队列的来源。
    return store_.songsOf(selectedPlaylistId_);
}

std::vector<const StoredSong*> App::visibleSongs() const {
    std::vector<const StoredSong*> songs = currentSongs();
    if (playlistSearchText_.empty()) return songs;
    // 歌单内搜索：标题 / UP 主 子串匹配（ASCII 不区分大小写，中文按原样）
    std::string needle = playlistSearchText_;
    std::transform(needle.begin(), needle.end(), needle.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    std::vector<const StoredSong*> filtered;
    filtered.reserve(songs.size());
    for (const StoredSong* song : songs) {
        std::string hay = song->title + " " + song->artist;
        std::transform(hay.begin(), hay.end(), hay.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        if (hay.find(needle) != std::string::npos) filtered.push_back(song);
    }
    return filtered;
}

const StoredSong* App::findSong(long long songId) const {
    for (const StoredSong& song : store_.songs()) {
        if (song.id == songId) return &song;
    }
    return nullptr;
}

void App::selectPlaylist(long long playlistId) {
    selectedPlaylistId_ = playlistId;
    // 切歌单只换列表，不清正在播放的曲目 ID：单曲封面、曲终自动下一首、缓存切换都要它。
    // 歌单内搜索属于当前歌单：切歌单时清空，避免旧关键词把新歌单滤成空。
    playlistSearchText_.clear();
    playlistSearch_[0] = '\0';
    playlistSearchFocusPending_ = false;
}

void App::postAsync(AsyncEvent event) {
    std::lock_guard<std::mutex> lock(asyncMutex_);
    asyncEvents_.push_back(std::move(event));
}

void App::startLoginCheck() {
    std::thread([this]() {
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::Login;
        const bili::NavInfo nav = bili_.fetchNav();
        event.ok = nav.ok;
        event.loggedIn = nav.loggedIn;
        event.userName = nav.userName;
        event.userId = nav.userId;
        event.message = nav.message;
        postAsync(std::move(event));
    }).detach();
}

void App::startOnlinePlayFor(long long songId, const std::string& bvid, long long cid,
                            const std::string& title, const std::string& artist) {
    pendingRestartOnPlay_ = false;
    autoNextHandledSongId_ = -1;
    playingSongId_ = songId;
    playingTitle_ = title;
    playingArtist_ = artist;
    pendingSongId_ = songId;
    currentIsOnline_ = true;
    clearLocalAudioBadge();
    curBvid_ = bvid;
    curCid_ = cid;
    backupIndex_ = 0;
    stallRetries_ = 0;
    // 换曲重置看门狗（否则上一首的计数会带到新曲上，误判假死）
    stallSampleTick_ = 0;
    stallStuckTicks_ = 0;
    stallLastPositionMs_ = 0.0;
    stallRecoverCount_ = 0;
    const int qualityIdSnapshot = qualityId_;

    // 整首缓存命中 → 直接本地播放（seek 秒响应、不吃网络）
    const std::wstring fullCache = playbackCacheFile(bvid, qualityIdSnapshot);
    if (cacheFileUsable(fullCache)) {
        std::string error;
        if (engine_.playPath(fullCache, &error)) {
            // 老版本 httpGet 有 8 MiB 上限：超过这个体积的歌缓存的只是前一半，
            // 播到那里就 Ended → 自动切歌。这里按「引擎时长 vs 曲目记录时长」识别并丢弃。
            const StoredSong* cachedSong = findSong(songId);
            const long long expectedMs = cachedSong != nullptr ? cachedSong->durationMs : 0;
            const long long gotMs = engine_.lengthMs();
            if (expectedMs > 3000 && gotMs > 0 && gotMs * 10 < expectedMs * 9) {
                engine_.stop();
                DeleteFileW(fullCache.c_str());
                AppLog::warn("App", "缓存不完整（" + std::to_string(gotMs) + "/" +
                                        std::to_string(expectedMs) + "ms），已删除并改走流播放");
            } else {
                engine_.setVolume(volume_);
                currentIsOnline_ = false;
                setLocalAudioBadge(fullCache, true, expectedMs);
                pendingSongId_ = -1;
                curStreamUrl_.clear();
                curBackups_.clear();
                lastStreamQualityId_ = qualityIdSnapshot;
                stallWatchStartTick_ = 0;
                backupIndex_ = 0;
                if (pendingSeekMs_ >= 0.0) {
                    engine_.seekMs((int64_t)pendingSeekMs_);
                    pendingSeekMs_ = -1.0;
                }
                setStatus("正在播放（整首缓存）：" + title);
                AppLog::info("App", "整首缓存命中，本地播放 bvid=" + bvid);
                prefetchNextSongCache();
                return;
            }
        }
    }
    // 后台把当前歌曲整首缓存下来（流播放同时进行，下载完自动切本地）
    startCacheDownload(songId, bvid, cid, qualityIdSnapshot, title);

    // 命中已解析地址 → 立刻播放（暂停/切歌回来后无需再等 1s 取流）
    auto cached = streamCache_.find(songId);
    if (cached != streamCache_.end() && cached->second.requestedQualityId == qualityIdSnapshot) {
        const int64_t nowSeconds = (int64_t)std::time(nullptr);
        if (cached->second.deadlineEpochSeconds == 0 ||
            cached->second.deadlineEpochSeconds - nowSeconds > 120) {
            std::string error;
            if (engine_.playUrl(cached->second.url, kReferer, kUserAgent, &error)) {
                engine_.setVolume(volume_);
                curStreamUrl_ = cached->second.url;
                curBackups_ = cached->second.backupUrls;
                curDeadlineEpoch_ = cached->second.deadlineEpochSeconds;
                lastStreamQualityId_ = cached->second.qualityId;
                pendingSongId_ = -1;
                stallWatchStartTick_ = 0;
                setStatus("正在播放：" + title + "（" + qualityNameForId(cached->second.qualityId) +
                          "）");
                AppLog::info("App", "命中流缓存直接播放 bvid=" + bvid);
                prefetchNextSong();
                return;
            }
        }
    }

    stallWatchStartTick_ = GetTickCount64();
    setStatus("正在取流：" + title + "（" + bvid + "，音质 " + qualityNameForId(qualityId_) + "）");
    std::thread([this, songId, bvid, cid, title, artist, qualityIdSnapshot]() {
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::Play;
        event.songId = songId;
        event.bvid = bvid;
        event.cid = cid;
        event.title = title;
        event.artist = artist;
        const bili::AudioStreamInfo stream = bili_.resolveAudio(bvid, cid, qualityIdSnapshot);
        event.ok = stream.ok;
        event.url = stream.url;
        event.qualityId = stream.qualityId;
        event.requestedQualityId = qualityIdSnapshot;
        event.downgraded = stream.downgraded;
        event.backupUrls = stream.backupUrls;
        event.deadlineEpochSeconds = stream.deadlineEpochSeconds;
        event.message = stream.message;
        postAsync(std::move(event));
    }).detach();
}

void App::startOnlinePlay(const StoredSong& song) {
    stallRetries_ = 0;
    if (song.bvid.empty() || song.cid <= 0) {
        setStatus("「" + song.title + "」缺少 bvid/cid，无法在线取流", true);
        return;
    }
    startOnlinePlayFor(song.id, song.bvid, song.cid, song.title, song.artist);
}

void App::autoFillLinkFromClipboard() {
    ++linkResolveSeq_;
    linkAutoText_.clear();
    linkDialogHint_.clear();
    linkDialogHintError_ = false;
    const std::string clip = util::readClipboardText();
    if (clip.empty()) return;
    const util::ClipboardVideoLink link = util::extractClipboardVideoLink(clip);
    if (!link.bvid.empty()) {
        std::snprintf(linkInput_, sizeof(linkInput_), "%s", link.bvid.c_str());
        linkAutoText_ = link.bvid;
        linkDialogHint_ = "已从剪贴板识别 BV 号 " + link.bvid + "，可直接播放或添加到歌单";
        return;
    }
    if (!link.shortUrl.empty()) {
        std::snprintf(linkInput_, sizeof(linkInput_), "%s", link.shortUrl.c_str());
        linkAutoText_ = link.shortUrl;
        linkDialogHint_ = "已识别剪贴板里的 b23.tv 短链，正在解析 BV 号…";
        resolveShortLink(link.shortUrl, linkResolveSeq_);
    }
}

void App::resolveShortLink(const std::string& shortUrl, int token) {
    std::thread([this, shortUrl, token]() {
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::LinkResolve;
        event.token = token;
        std::string finalUrl;
        std::string body;
        std::string error;
        if (!net::resolveRedirects(shortUrl, &finalUrl, &body, &error, 6)) {
            event.ok = false;
            event.message = error.empty() ? "短链无法访问" : error;
            postAsync(std::move(event));
            return;
        }
        std::string bvid = util::extractBvid(finalUrl);
        if (bvid.empty()) bvid = util::extractBvid(body);
        if (bvid.empty()) {
            event.ok = false;
            event.message = "短链没有指向 B 站视频";
            postAsync(std::move(event));
            return;
        }
        event.ok = true;
        event.bvid = bvid;
        event.url = finalUrl;
        postAsync(std::move(event));
    }).detach();
}

void App::setLocalAudioBadge(const std::wstring& path, bool cached, long long knownDurationMs) {
    const media::LocalAudioInfo info = media::probeLocalAudioFile(path, knownDurationMs);
    localAudioActive_ = true;
    localAudioLabel_ = media::localAudioBadgeLabel(info);
    localAudioTooltip_ = media::localAudioTooltip(info, cached);
    AppLog::info("App", "本地音质识别：" + localAudioLabel_ + " | " + localAudioTooltip_);
}

void App::clearLocalAudioBadge() {
    localAudioActive_ = false;
    localAudioLabel_.clear();
    localAudioTooltip_.clear();
}

void App::startPastePlay(const std::string& text) {
    // 歌单分享链接（bm://pl/v1/…）→ 导入整个歌单，而不是当成单曲
    if (util::IsShareLink(text)) {
        startShareLinkImport(text);
        return;
    }
    const std::string bvid = bili::BiliService::parseBvid(text);
    if (bvid.empty()) {
        setStatus("没有识别到 BV 号，请粘贴完整链接或 BV 号", true);
        return;
    }
    setStatus("正在解析：" + bvid + " …");
    std::thread([this, bvid]() {
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::BvPlay;
        event.bvid = bvid;
        const bili::VideoInfo video = bili_.fetchVideo(bvid);
        if (!video.ok) {
            event.ok = false;
            event.message = video.message;
            postAsync(std::move(event));
            return;
        }
        event.title = video.title;
        event.artist = video.artist;
        event.cid = video.cid;
        const bili::AudioStreamInfo stream = bili_.resolveAudio(bvid, video.cid, 0);
        event.ok = stream.ok;
        event.url = stream.url;
        event.qualityId = stream.qualityId;
        event.downgraded = stream.downgraded;
        event.message = stream.message;
        postAsync(std::move(event));
    }).detach();
}

void App::startAddSongToPlaylist(const std::string& text) {
    const StoredPlaylist* playlist = currentPlaylist();
    if (playlist == nullptr) {
        setStatus("先选一个歌单，再往里加单曲", true);
        return;
    }
    if (util::IsShareLink(text)) {
        setStatus("这是歌单分享链接，请用「播放」或「导入歌单 → 分享链接」导入整个歌单", true);
        return;
    }
    const std::string bvid = bili::BiliService::parseBvid(text);
    if (bvid.empty()) {
        setStatus("没有识别到 BV 号，请粘贴完整链接或 BV 号", true);
        return;
    }
    const long long playlistId = playlist->id;
    const std::string playlistTitle = playlist->title;
    setStatus("正在添加 " + bvid + " 到「" + playlistTitle + "」…");
    std::thread([this, bvid, playlistId]() {
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::AddSong;
        event.songId = playlistId;
        event.bvid = bvid;
        const bili::VideoInfo video = bili_.fetchVideo(bvid);
        event.ok = video.ok;
        event.title = video.title;
        event.artist = video.artist;
        event.cid = video.cid;
        event.coverUrl = video.coverUrl;
        event.durationMs = video.durationMs;
        event.message = video.message;
        postAsync(std::move(event));
    }).detach();
}

void App::startShareLinkImport(const std::string& text) {
    util::SharedPlaylist shared;
    if (!util::DecodeShareLink(text, &shared)) {
        setStatus("这不是有效的歌单分享链接（应以 bm://pl/v1/ 开头）", true);
        return;
    }
    if (importRunning_) {
        setStatus("已有导入任务在进行，等它跑完再试", true);
        return;
    }
    const std::string title = shared.title.empty() ? "分享的歌单" : shared.title;
    const int total = (int)shared.bvids.size();
    importRunning_ = true;
    importProgressText_ = "正在导入分享歌单 0/" + std::to_string(total);
    setStatus("正在导入分享歌单：" + title + "（" + std::to_string(total) + " 首）");
    AppLog::info("App", "导入分享歌单：" + title + " 共 " + std::to_string(total) + " 首");

    std::thread([this, shared, title, total]() {
        bili::ImportedSongsResult result;
        result.ok = true;
        result.suggestedTitle = title;
        int index = 0;
        for (const std::string& raw : shared.bvids) {
            ++index;
            AsyncEvent progress;
            progress.kind = AsyncEvent::Kind::ImportProgress;
            progress.progressText =
                "正在取视频信息 " + std::to_string(index) + "/" + std::to_string(total);
            progress.progressCurrent = index;
            progress.progressTotal = total;
            postAsync(std::move(progress));

            const bili::VideoInfo video = bili_.fetchVideo(raw);
            if (!video.ok) continue;
            bili::ImportedSong song;
            song.bvid = video.bvid.empty() ? raw : video.bvid;
            song.title = video.title;
            song.artist = video.artist;
            song.coverUrl = video.coverUrl;
            song.cid = video.cid;
            song.durationMs = video.durationMs;
            result.songs.push_back(std::move(song));
        }
        result.total = (int)result.songs.size();
        if (result.songs.empty()) {
            result.ok = false;
            result.message = "链接里的曲目都取不到信息（可能已失效）";
        }

        AsyncEvent event;
        event.kind = AsyncEvent::Kind::ImportDone;
        event.ok = result.ok;
        event.sourceType = "SHARE";
        event.sourceTitle = title;
        event.desiredTitle = title;
        event.message = result.message;
        event.imported = std::move(result);
        event.forceNew = true;
        postAsync(std::move(event));
    }).detach();
}

void App::shareCurrentPlaylist() {
    const StoredPlaylist* playlist = currentPlaylist();
    if (playlist == nullptr) return;
    std::vector<std::string> bvids;
    for (const StoredSong& song : store_.songs()) {
        if (song.playlistId == playlist->id && !song.bvid.empty()) bvids.push_back(song.bvid);
    }
    if (bvids.empty()) {
        setStatus("这个歌单没有在线曲目，本地音乐无法分享", true);
        return;
    }
    const std::string link = util::EncodeShareLink(playlist->title, bvids);
    if (link.empty()) {
        setStatus("生成分享链接失败", true);
        return;
    }
    shareLinkText_ = link;
    shareLinkDialogRequested_ = true;
    ImGui::SetClipboardText(link.c_str());
    setStatus("分享链接已复制到剪贴板（" + std::to_string(bvids.size()) + " 首）");
    AppLog::info("App", "生成歌单分享链接：" + playlist->title + " " +
                            std::to_string(bvids.size()) + " 首");
}

void App::pushUndo(const std::string& label) {
    // 撤销栈只在内存里，最多 20 步；整份状态每个歌单几百首也就几十 KB
    UndoEntry entry;
    entry.snapshot = store_.snapshot();
    entry.label = label;
    undoStack_.push_back(std::move(entry));
    if (undoStack_.size() > 20) undoStack_.erase(undoStack_.begin());
}

void App::undoLastOperation() {
    if (undoStack_.empty()) {
        setStatus("没有可撤销的操作", true);
        return;
    }
    UndoEntry entry = std::move(undoStack_.back());
    undoStack_.pop_back();
    if (!store_.restore(entry.snapshot)) {
        setStatus("撤销失败：写盘出错", true);
        return;
    }
    // 当前选中的歌单可能已经被撤销掉了
    if (currentPlaylist() == nullptr && !store_.playlists().empty()) {
        selectPlaylist(store_.playlists().front().id);
    }
    playlistSearchText_.clear();
    playlistSearch_[0] = '\0';
    setStatus("已撤销：" + entry.label);
    AppLog::info("App", "撤销上一步：" + entry.label);
}

void App::backfillMissingCovers() {
    const StoredPlaylist* playlist = currentPlaylist();
    if (playlist == nullptr) return;
    std::vector<std::pair<long long, std::string>> targets;  // songId, bvid
    for (const StoredSong* song : currentSongs()) {
        if (song == nullptr || !song->coverUrl.empty() || song->bvid.empty()) continue;
        targets.emplace_back(song->id, song->bvid);
    }
    if (targets.empty()) {
        setStatus("这个歌单的曲目都已经有封面了");
        return;
    }
    setStatus("正在补全封面（" + std::to_string(targets.size()) + " 首）…");
    AppLog::info("App", "开始补全封面 " + std::to_string(targets.size()) + " 首");
    std::thread([this, targets]() {
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::Covers;
        event.ok = true;
        for (const auto& item : targets) {
            const bili::VideoInfo video = bili_.fetchVideo(item.second);
            if (!video.ok || video.coverUrl.empty()) continue;
            event.covers.emplace_back(item.first, video.coverUrl);
        }
        postAsync(std::move(event));
    }).detach();
}

void App::playSongById(long long songId) {
    const StoredSong* song = findSong(songId);
    if (song == nullptr) return;
    autoNextHandledSongId_ = -1;
    stallSampleTick_ = 0;
    stallStuckTicks_ = 0;
    stallLastPositionMs_ = 0.0;
    stallRecoverCount_ = 0;
    playingSongId_ = song->id;
    playingTitle_ = song->title;
    playingArtist_ = song->artist;
    if (!song->localPath.empty()) {
        currentIsOnline_ = false;
        stallWatchStartTick_ = 0;
        std::string error;
        if (engine_.playPath(utf8ToWide(song->localPath), &error)) {
            engine_.setVolume(volume_);
            setLocalAudioBadge(utf8ToWide(song->localPath), false, song->durationMs);
            setStatus("正在播放（本地）：" + song->title);
        } else {
            clearLocalAudioBadge();
            setStatus("播放失败：" + error, true);
        }
        return;
    }
    startOnlinePlay(*song);
}

void App::playFirstPlayable() {
    const std::vector<const StoredSong*> songs = currentSongs();
    for (const StoredSong* song : songs) {
        if (!song->localPath.empty()) {
            playSongById(song->id);
            return;
        }
    }
    for (const StoredSong* song : songs) {
        if (!song->bvid.empty()) {
            playSongById(song->id);
            return;
        }
    }
    setStatus("这个歌单没有可播放的曲目（没有本地文件，也没有 bvid）", true);
}

void App::setPlayMode(int mode) {
    const int clamped = mode < 0 ? 0 : (mode > 3 ? 3 : mode);
    mode_ = clamped;
    if (mode_ == 3 && shuffleOrder_.empty()) rebuildShuffleOrder(playingSongId_);
    bili_.setSetting("desktop.playmode", std::to_string(mode_));
}

void App::shufflePlayPlaylist() {
    const std::vector<const StoredSong*> songs = currentSongs();
    std::vector<long long> playable;
    playable.reserve(songs.size());
    for (const StoredSong* song : songs) {
        if (!song->localPath.empty() || !song->bvid.empty()) playable.push_back(song->id);
    }
    if (playable.empty()) {
        setStatus("这个歌单没有可播放的曲目（没有本地文件，也没有 bvid）", true);
        return;
    }
    // 首曲从整个歌单里随机挑 —— 不是固定从第一首开始（对齐手机端修好的行为）
    static std::mt19937 rng((unsigned)std::random_device{}());
    std::uniform_int_distribution<size_t> pick(0, playable.size() - 1);
    const long long firstId = playable[pick(rng)];
    setPlayMode(3);
    rebuildShuffleOrder(firstId);  // 随机出的这首排第一，其余再洗牌
    const StoredSong* first = findSong(firstId);
    AppLog::info("App", "随机播放：首曲随机 -> " + (first != nullptr ? first->title : std::string("?")));
    setStatus("随机播放（共 " + std::to_string(playable.size()) + " 首）");
    playSongById(firstId);
}

void App::stepSong(int direction) {
    const std::vector<const StoredSong*> songs = currentSongs();
    if (songs.empty()) {
        playFirstPlayable();
        return;
    }
    int currentIndex = -1;
    for (size_t i = 0; i < songs.size(); ++i) {
        if (songs[i]->id == playingSongId_) {
            currentIndex = (int)i;
            break;
        }
    }
    const int count = (int)songs.size();

    // 随机：走洗牌袋，一轮内不重复；播到一轮末尾自动重洗（对齐 Java 版 shuffleOrder）
    if (mode_ == 3 && playShuffleStep(direction)) return;

    // 单曲循环：下一首 = 自己（手动上一首仍然按列表走）
    const bool repeatOne = (mode_ == 2 && direction == 1);

    // 顺序播放：到末尾就停，不回绕（Java 版 SEQUENTIAL 语义）
    if (!repeatOne && mode_ == 0 && direction > 0 && currentIndex == count - 1) {
        engine_.stop();
        autoNextHandledSongId_ = playingSongId_;
        hasMedia_ = false;
        playing_ = false;
        positionMs_ = 0.0;
        durationMs_ = 0.0;
        setStatus("歌单播放完了");
        AppLog::info("App", "顺序播放到末尾，停止");
        return;
    }

    for (int step = 1; step <= count; ++step) {
        int index = 0;
        if (repeatOne) {
            index = currentIndex >= 0 ? currentIndex : 0;
        } else if (currentIndex >= 0) {
            index = (currentIndex + direction * step) % count;
            if (index < 0) index += count;
        } else {
            index = direction > 0 ? step - 1 : count - step;
        }
        if (index < 0 || index >= count) continue;
        const StoredSong* candidate = songs[(size_t)index];
        if (!candidate->localPath.empty() || !candidate->bvid.empty()) {
            playSongById(candidate->id);
            return;
        }
        if (repeatOne) break;
    }
    setStatus("附近没有可播放的曲目", true);
}

void App::rebuildShuffleOrder(long long firstSongId) {
    const std::vector<const StoredSong*> songs = currentSongs();
    std::vector<long long> rest;
    rest.reserve(songs.size());
    bool hasFirst = false;
    for (const StoredSong* song : songs) {
        if (firstSongId >= 0 && song->id == firstSongId) {
            hasFirst = true;
            continue;
        }
        rest.push_back(song->id);
    }
    static std::mt19937 rng((unsigned)std::random_device{}());
    std::shuffle(rest.begin(), rest.end(), rng);
    shuffleOrder_.clear();
    if (hasFirst) shuffleOrder_.push_back(firstSongId);
    shuffleOrder_.insert(shuffleOrder_.end(), rest.begin(), rest.end());
    AppLog::info("App", "随机顺序重建：" + std::to_string(shuffleOrder_.size()) + " 首" +
                            (hasFirst ? "（指定首曲）" : ""));
}

bool App::playShuffleStep(int direction) {
    const std::vector<const StoredSong*> songs = currentSongs();
    if (songs.size() < 2) return false;
    bool orderValid = shuffleOrder_.size() == songs.size();
    if (orderValid) {
        for (const StoredSong* song : songs) {
            if (std::find(shuffleOrder_.begin(), shuffleOrder_.end(), song->id) ==
                shuffleOrder_.end()) {
                orderValid = false;
                break;
            }
        }
    }
    if (!orderValid) rebuildShuffleOrder(playingSongId_);

    int pos = -1;
    for (size_t i = 0; i < shuffleOrder_.size(); ++i) {
        if (shuffleOrder_[i] == playingSongId_) {
            pos = (int)i;
            break;
        }
    }
    const int size = (int)shuffleOrder_.size();
    if (size == 0) return false;

    for (int attempt = 0; attempt < size; ++attempt) {
        int next = pos + direction;
        if (next >= size && direction > 0) {
            // 一轮播完：把刚播完的这首排到最后再重洗，保证新一轮不会立刻重复上一首
            const long long finished = playingSongId_;
            rebuildShuffleOrder(-1);
            shuffleOrder_.erase(
                std::remove(shuffleOrder_.begin(), shuffleOrder_.end(), finished),
                shuffleOrder_.end());
            if (finished >= 0) shuffleOrder_.push_back(finished);
            AppLog::info("App", "随机一轮播完，重新洗牌");
            next = 0;
        }
        if (next < 0) next = size - 1;
        if (next >= size) continue;
        pos = next;
        const long long id = shuffleOrder_[(size_t)pos];
        const StoredSong* song = findSong(id);
        if (song != nullptr && (!song->localPath.empty() || !song->bvid.empty())) {
            playSongById(id);
            return true;
        }
    }
    return false;
}

void App::playSongFromUser(long long songId) {
    if (mode_ == 3) rebuildShuffleOrder(songId);
    playSongById(songId);
}

void App::toggleSidebar() {
    sidebarCollapsed_ = !sidebarCollapsed_;
    bili_.setSetting("ui.sidebar_collapsed", sidebarCollapsed_ ? "1" : "0");
    AppLog::info("App", sidebarCollapsed_ ? "折叠左侧栏" : "展开左侧栏");
}

void App::seekRelative(double seconds) {
    if (!hasMedia_ || durationMs_ <= 0.0) return;
    const double base = seekPreviewMs_ >= 0.0 ? seekPreviewMs_ : positionMs_;
    double target = base + seconds * 1000.0;
    if (target < 0.0) target = 0.0;
    if (target > durationMs_) target = durationMs_ > 1000.0 ? durationMs_ - 1000.0 : 0.0;
    const int seekResult = engine_.seekMs((int64_t)target);
    if (seekResult >= 0) requestSeekPreview(target);
    AppLog::info("App", std::string(seconds < 0 ? "快退 " : "快进 ") +
                            std::to_string((int)std::abs(seconds)) + " 秒 rc=" +
                            std::to_string(seekResult));
    setStatus(std::string(seconds < 0 ? "快退 " : "快进 ") +
              std::to_string((int)std::abs(seconds)) + " 秒");
}

void App::requestSeekPreview(double positionMs) {
    seekPreviewMs_ = positionMs;
    // 大跨度 seek（尤其网络流）VLC 要重新取数据/重新缓冲，之前固定 1.5s 会超时回弹；
    // 这里保持到引擎真正跳到目标附近，最多等 12s（失败时再看引擎位置决定是否回退）。
    seekPreviewUntil_ = GetTickCount64() + 15000;
    seekPreviewStartTick_ = GetTickCount64();
    seekPreviewSlowShown_ = false;
    seekPreviewOriginMs_ = positionMs_;
    seekRetryCount_ = 0;
    seekHardReloadTried_ = false;
    positionMs_ = positionMs;
}

void App::tick() {
    pollAsync();
    if (!engineInitDone_.load(std::memory_order_acquire)) return;
    if (!engineInitApplied_) {
        engineInitApplied_ = true;
        if (engineInitOk_.load(std::memory_order_relaxed)) {
            engine_.setVolumeDevice(utf8ToWide(selectedOutputDeviceId_));
            engine_.setVolume(volume_);
            if (!bili_.hasCookie()) {
                setStatus("VLC " + engine_.version() + " · 未登录（登录后可解锁更高音质）");
            }
        } else {
            setStatus("VLC 内核加载失败：" + engineInitError_, true);
        }
    }
    syncPlaybackState();
    checkSleepTimer();
    checkTrackEnd();
}

void App::checkTrackEnd() {
    if (!hasMedia_ || playingSongId_ < 0) return;
    if (autoNextHandledSongId_ == playingSongId_) return;
    const bool ended = engine_.ended();
    // 兜底：有些格式 ended 状态不触发，位置停在（接近）总时长且不是用户暂停
    const bool nearEnd = !engine_.pcmMode() && !engine_.userPaused() && !playing_ &&
                         durationMs_ > 1000.0 && positionMs_ >= durationMs_ - 1000.0;
    if (!ended && !nearEnd) return;
    // 定时关闭到点：本曲播完再停（Java 版默认语义），优先级高于切下一首
    if (stopAfterCurrentTrack_) {
        stopAfterCurrentTrack_ = false;
        autoNextHandledSongId_ = playingSongId_;
        engine_.pause();
        playing_ = false;
        setStatus("定时到点，本曲播完已停止播放");
        AppLog::info("App", "定时关闭：本曲播完，已停止播放");
        return;
    }
    // 提前结束：ended 了但位置离总时长还差一大截 → 多半是缓存文件被截断/损坏。
    // 删掉这份缓存，改走在线流并从当前位置续播（同一首只重试一次，避免死循环）。
    // 游戏模式走 PCM 回调，VLC 的 get_time 在曲终时可能比音频总时长少一段预读量，
    // 不能用“提前结束”去删缓存/重取流；曲终由 ended() 等混音器播完缓冲后再判定。
    const bool premature = ended && !engine_.pcmMode() && durationMs_ > 5000.0 && positionMs_ > 0.0 &&
                           positionMs_ < durationMs_ - 3000.0;
    if (premature && earlyEndRetrySongId_ != playingSongId_) {
        const StoredSong* song = findSong(playingSongId_);
        if (song != nullptr && !song->bvid.empty()) {
            earlyEndRetrySongId_ = playingSongId_;
            const std::wstring cachePath = playbackCacheFile(song->bvid, qualityId_);
            DeleteFileW(cachePath.c_str());
            AppLog::warn("App", "播放提前结束（pos=" + std::to_string((long long)positionMs_) +
                                    "/" + std::to_string((long long)durationMs_) +
                                    "ms），删除不完整缓存并改走在线流");
            pendingSeekMs_ = positionMs_;
            autoNextHandledSongId_ = -1;
            setStatus("缓存文件不完整，已删除并改走在线流");
            startOnlinePlayFor(playingSongId_, song->bvid, song->cid, song->title, song->artist);
            return;
        }
    }
    autoNextHandledSongId_ = playingSongId_;
    AppLog::info("App", "播放结束，自动下一首：" + playingTitle_ + "（pos=" +
                            std::to_string((long long)positionMs_) + "/" +
                            std::to_string((long long)durationMs_) + "ms ended=" +
                            (ended ? "1" : "0") + "）");
    setStatus("播放结束，自动播放下一首");
    stepSong(1);
}

void App::syncPlaybackState() {
    if (pendingRestartOnPlay_) {
        // 暂停时切了输出设备：引擎已经重建、暂时没有播放器，但曲目还在，
        // 进度/时长不能清掉，否则界面会跳回 0:00，继续播放也没法回到原位。
        hasMedia_ = true;
        positionMs_ = pausedSwitchPositionMs_;
        durationMs_ = pausedSwitchDurationMs_;
    } else {
        hasMedia_ = engine_.ready() && engine_.lengthMs() > 0;
        positionMs_ = engine_.ready() ? (double)engine_.positionMs() : 0.0;
        durationMs_ = engine_.ready() ? (double)engine_.lengthMs() : 0.0;
    }
    const bool enginePlaying = engine_.ready() && engine_.isPlaying();
    if (GetTickCount64() >= playbackOverrideUntil_) {
        playing_ = enginePlaying;
    }
    engine_.pumpVolume();
    volume_ = engine_.volume();
    // seek 预览：松手后用目标位置显示，等引擎真正跳到目标附近再切回真实位置。
    // 大跨度 seek（尤其是网络流）VLC 需要重新取流/缓冲，之前固定 1.5s 会超时回弹。
    if (seekPreviewMs_ >= 0.0) {
        const double distance = std::abs(positionMs_ - seekPreviewMs_);
        const bool caughtUp = distance < 1200.0;
        const bool timedOut = GetTickCount64() > seekPreviewUntil_;
        const uint64_t seekElapsed = GetTickCount64() - seekPreviewStartTick_;
        // VLC 偶尔 set_time 返回成功但实际没跳（尤其在刚起播/状态切换时）：
        // 1.2s 后引擎位置还停在原处就重试一次；重试两次仍没动就明确失败，避免假装跳转。
        if (!caughtUp && !engine_.userPaused() && seekElapsed > 1200 &&
            std::abs(positionMs_ - seekPreviewOriginMs_) < 600.0 && seekRetryCount_ < 2) {
            ++seekRetryCount_;
            AppLog::warn("App", "seek 未生效，重试第 " + std::to_string(seekRetryCount_) + " 次");
            engine_.seekMs((int64_t)seekPreviewMs_);
            positionMs_ = seekPreviewMs_;
            return;
        }
        if (!caughtUp && !engine_.userPaused() && seekElapsed > 3000 &&
            !seekHardReloadTried_ && std::abs(positionMs_ - seekPreviewOriginMs_) < 900.0) {
            // 重试也不行：重载当前媒体（本地文件 / 已缓存 / 在线重新取流）再跳到目标
            seekHardReloadTried_ = true;
            AppLog::warn("App", "seek 多次未生效，重载媒体后跳转");
            const std::string targetTitle = playingTitle_;
            bool reloaded = false;
            std::string error;
            const StoredSong* song = findSong(playingSongId_);
            if (song != nullptr && !song->localPath.empty()) {
                reloaded = engine_.playPath(utf8ToWide(song->localPath), &error);
            }
            if (!reloaded) {
                const std::wstring cachePath = playbackCacheFile(curBvid_, qualityId_);
                if (cacheFileUsable(cachePath)) {
                    reloaded = engine_.playPath(cachePath, &error);
                }
            }
            if (reloaded) {
                engine_.setVolume(volume_);
                engine_.seekMs((int64_t)seekPreviewMs_);
            } else if (!curBvid_.empty() && curCid_ > 0) {
                pendingSeekMs_ = seekPreviewMs_;
                startOnlinePlayFor(playingSongId_, curBvid_, curCid_, targetTitle, playingArtist_);
                reloaded = true;
            }
            if (reloaded) {
                positionMs_ = seekPreviewMs_;
                return;
            }
        }
        if (caughtUp) {
            seekPreviewMs_ = -1.0;
        } else if (timedOut && !engine_.userPaused()) {
            AppLog::warn("App", "seek 超时（差值 " + std::to_string((int)distance) +
                                    "ms），回退到实际位置");
            seekPreviewMs_ = -1.0;
            setStatus("跳转较慢，已保持原位置");
        } else if (!seekPreviewSlowShown_ &&
                   GetTickCount64() - seekPreviewStartTick_ > 1500) {
            // 预计要明显等待了：先提示，避免以为没反应
            seekPreviewSlowShown_ = true;
            setStatus("正在跳转…");
            positionMs_ = seekPreviewMs_;
        } else {
            positionMs_ = seekPreviewMs_;
        }
    }
    checkPlaybackStall();
}

void App::startSleepTimer(int minutes) {
    if (minutes <= 0) {
        cancelSleepTimer();
        return;
    }
    sleepTimerActive_ = true;
    sleepTimerMinutes_ = minutes;
    sleepTimerEndTick_ = GetTickCount64() + (uint64_t)minutes * 60000ULL;
    setStatus("定时关闭：将在 " + std::to_string(minutes) + " 分钟后暂停播放");
}

void App::cancelSleepTimer() {
    if (!sleepTimerActive_) return;
    sleepTimerActive_ = false;
    sleepTimerEndTick_ = 0;
    sleepTimerMinutes_ = 0;
    stopAfterCurrentTrack_ = false;
    setStatus("已取消定时关闭");
}

void App::checkSleepTimer() {
    if (!sleepTimerActive_) return;
    if (GetTickCount64() < sleepTimerEndTick_) return;
    sleepTimerActive_ = false;
    sleepTimerEndTick_ = 0;
    sleepTimerMinutes_ = 0;
    if (engine_.isPlaying() && hasMedia_) {
        // 对齐 Java 版：到点先标记「本曲播完再停」，不打断正在听的这首
        stopAfterCurrentTrack_ = true;
        setStatus("定时到点：本曲播完将停止播放");
        AppLog::info("App", "定时关闭到点，等待本曲播完");
        return;
    }
    if (engine_.isPlaying()) engine_.pause();
    stallWatchStartTick_ = 0;
    setStatus("定时关闭：已暂停播放");
    AppLog::info("App", "定时关闭触发，已暂停播放");
}

void App::refreshOutputDevices() {
    std::vector<std::pair<std::string, std::string>> devices;
    for (const VlcEngine::AudioDevice& device : engine_.audioOutputDevices()) {
        devices.emplace_back(device.id, device.name);
    }
    if (devices.empty() && !outputDevices_.empty()) return;  // 还没起播时保留上次枚举结果
    outputDevices_ = std::move(devices);
    AppLog::info("App", "音频输出设备：" + std::to_string(outputDevices_.size()) + " 个");
}

void App::applyOutputDevice(const std::string& id) {
    selectedOutputDeviceId_ = id;
    bili_.setSetting("audio.outputDevice", id);
    // 游戏内放歌时，混音器的监听输出也要切到新设备（在 setVolumeDevice 之前启动新会话，
    // 这样 AppVolume 重新绑定时能立即找到监听会话）。
    if (gameVoiceEnabled_) {
        std::string gameVoiceError;
        if (!gameVoice_.setMonitorDevice(id, &gameVoiceError)) {
            AppLog::warn("App", "游戏内放歌：切换监听输出失败：" + gameVoiceError);
            setStatus("游戏内放歌监听输出切换失败：" + gameVoiceError, true);
        }
    }
    // 频谱（音律条）要抓 App 自己的输出设备；系统默认设备在 App 切到别的设备后是静音的。
    media::AudioSpectrum::setDevice(utf8ToWide(id));
    // 音量会话也要改绑到新设备，否则继续写旧设备的会话，新设备音量调不动。
    engine_.setVolumeDevice(utf8ToWide(id));
    // VLC 3 对「播放中换设备」不可靠：aout 只在创建时读设备，运行中设置基本被忽略。
    // 这里直接按新设备重建整个 libvlc 实例（--mmdevice-audio-device），再回到原进度重新起播，
    // 保证声音真的换到新设备，而不是只在界面上显示换了。
    // 实测结论：同一进程里一旦建过 aout，后续换设备（无论 device_set 还是 media 选项）都会被 VLC 忽略，
    // 只有「按新设备重建 libvlc 实例 + 重新起播」能真正换过去。
    const bool wasPlayingTrack = playingSongId_ >= 0;
    const bool wasPaused = wasPlayingTrack && !playing_;
    const double resumeAt = wasPlayingTrack && hasMedia_ ? positionMs_ : -1.0;
    deviceInUseId_.clear();
    deviceInUseTick_ = 0;
    if (!engine_.switchAudioDevice(id)) {
        setStatus("切换输出设备失败（VLC 实例重建失败）", true);
        return;
    }
    if (wasPlayingTrack) {
        if (wasPaused) {
            // 暂停中切设备：只重建实例，不自动起播（之前无条件重新起播，暂停的歌会自己放起来）。
            // 继续播放时再按新设备起播，并回到原来的进度。
            pendingRestartOnPlay_ = true;
            pausedSwitchPositionMs_ = resumeAt >= 0.0 ? resumeAt : positionMs_;
            pausedSwitchDurationMs_ = durationMs_;
            AppLog::info("App", "切换输出设备：当前处于暂停，保持暂停（继续播放时按新设备起播，回到 " +
                                    std::to_string((int)pausedSwitchPositionMs_) + "ms）");
        } else {
            // 走正常的起播路径，保证新的 aout 一定被创建出来
            pendingSeekMs_ = resumeAt >= 0.0 ? resumeAt : -1.0;
            startOnlinePlayFor(playingSongId_, curBvid_, curCid_, playingTitle_, playingArtist_);
            AppLog::info("App", "切换输出设备后重建实例并重新起播，回到 " +
                                    std::to_string((int)(resumeAt >= 0.0 ? resumeAt : 0.0)) + "ms");
        }
    }
    std::string name = "默认设备";
    for (const auto& device : outputDevices_) {
        if (device.first == id) name = device.second;
    }
    setStatus("输出设备：" + name);
    AppLog::info("App", "切换输出设备：" + name + " (" + id + ")");
}

void App::refreshGameVoiceState(bool forceProbe) {
    const uint64_t now = GetTickCount64();
    if (forceProbe || now - gameVoiceProbeTick_ >= 2000) {
        gameVoiceProbeTick_ = now;
        gameVoiceCable_ = media::GameVoiceEngine::probeVirtualCable();
        gameVoiceMics_ = media::GameVoiceEngine::captureDevices();
    }
}

void App::openGameVoiceDialog() {
    refreshGameVoiceState(true);
    gameVoiceError_.clear();
    gameVoiceDialogRequested_ = true;
}

void App::setGameVoiceEnabled(bool enable) {
    if (enable == gameVoiceEnabled_) return;
    refreshGameVoiceState(true);
    gameVoiceError_.clear();
    if (enable && (!gameVoiceCable_.renderPresent || !gameVoiceCable_.capturePresent)) {
        gameVoiceError_ = "未检测到 VB-CABLE 的 CABLE Input / 虚拟麦克风。请先点「安装 VB-CABLE 虚拟声卡…」并按提示重启电脑。";
        setStatus("游戏内放歌：缺少 VB-CABLE 虚拟声卡", true);
        return;
    }
    const bool hadTrack = playingSongId_ >= 0;
    const bool wasPaused = hadTrack && !playing_;
    const double resumeAt = hasMedia_ ? positionMs_ : -1.0;
    std::string error;
    if (enable) {
        if (!gameVoice_.start(selectedOutputDeviceId_, gameVoiceMicDevice_, gameVoiceMixMic_,
                              gameVoiceMusicVolume_, gameVoiceMicVolume_, &error)) {
            gameVoiceError_ = "启动游戏内放歌失败：" + error;
            setStatus(gameVoiceError_, true);
            AppLog::warn("App", gameVoiceError_);
            return;
        }
        if (!engine_.setPcmSink(&gameVoice_)) {
            gameVoice_.stop();
            gameVoiceError_ = "启动游戏内放歌失败：当前 VLC 内核无法切换到内置混音输出。";
            setStatus(gameVoiceError_, true);
            return;
        }
        gameVoiceEnabled_ = true;
    } else {
        engine_.setPcmSink(nullptr);
        gameVoice_.stop();
        gameVoiceEnabled_ = false;
    }
    pendingRestartOnPlay_ = false;
    if (hadTrack) {
        const bool ok = reloadCurrentMediaAt(resumeAt, wasPaused);
        if (ok) {
            if (resumeAt >= 0.0) positionMs_ = resumeAt;
            playing_ = !wasPaused;
            playbackOverrideUntil_ = GetTickCount64() + 450;
        } else {
            gameVoiceError_ = std::string(enable ? "游戏内放歌已开启" : "游戏内放歌已关闭") +
                              "，但恢复当前曲目失败，请手动继续播放。";
            setStatus(gameVoiceError_, true);
        }
    }
    gameVoiceNotice_.clear();
    if (gameVoiceError_.empty()) {
        setStatus(enable ? "游戏内放歌已开启（虚拟麦克风 BILIMUSIC）"
                         : "游戏内放歌已关闭，已恢复正常音频输出");
    }
    AppLog::info("App", enable ? "游戏内放歌已开启（虚拟麦克风 BILIMUSIC）"
                               : "游戏内放歌已关闭，恢复正常音频输出");
}

void App::reconfigureGameVoice() {
    if (!gameVoiceEnabled_) return;
    const bool hadTrack = playingSongId_ >= 0;
    const bool wasPaused = hadTrack && !playing_;
    const double resumeAt = hasMedia_ ? positionMs_ : -1.0;
    engine_.setPcmSink(nullptr);
    gameVoice_.stop();
    std::string error;
    const bool started = gameVoice_.start(selectedOutputDeviceId_, gameVoiceMicDevice_, gameVoiceMixMic_,
                                          gameVoiceMusicVolume_, gameVoiceMicVolume_, &error);
    if (!started || !engine_.setPcmSink(&gameVoice_)) {
        if (gameVoice_.running()) gameVoice_.stop();
        gameVoiceEnabled_ = false;
        gameVoiceError_ = "重新启动游戏内放歌失败：" + (error.empty() ? std::string("无法切换到内置混音输出") : error);
        setStatus(gameVoiceError_, true);
        return;
    }
    gameVoiceError_.clear();
    if (hadTrack) {
        if (!reloadCurrentMediaAt(resumeAt, wasPaused)) {
            setStatus("重新配置游戏内放歌后恢复当前曲目失败，请手动继续播放", true);
            return;
        }
        if (resumeAt >= 0.0) positionMs_ = resumeAt;
        playing_ = !wasPaused;
        playbackOverrideUntil_ = GetTickCount64() + 450;
    }
    setStatus(gameVoiceMixMic_ ? "游戏内放歌：队友将同时听到音乐和你的声音"
                               : "游戏内放歌：队友只听到音乐");
}

void App::launchVirtualCableInstaller() {
    wchar_t exePath[MAX_PATH * 4] = {};
    const DWORD len = GetModuleFileNameW(nullptr, exePath, (DWORD)(sizeof(exePath) / sizeof(exePath[0])));
    std::wstring dir;
    if (len > 0) {
        dir.assign(exePath, len);
        const size_t slash = dir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) dir.resize(slash);
    }
    const std::wstring vendorDir = dir + L"\\gamevoice\\vbcable";
    const std::wstring setup = vendorDir + L"\\VBCABLE_Setup_x64.exe";
    if (GetFileAttributesW(setup.c_str()) == INVALID_FILE_ATTRIBUTES) {
        gameVoiceError_ = "没有找到随包的 VB-CABLE 安装程序（gamevoice\\vbcable\\VBCABLE_Setup_x64.exe）。请使用完整安装包或便携包。";
        return;
    }
    const INT_PTR launched =
        (INT_PTR)ShellExecuteW(nullptr, L"runas", setup.c_str(), nullptr, vendorDir.c_str(), SW_SHOWNORMAL);
    if (launched <= 32) {
        gameVoiceError_ = "启动 VB-CABLE 安装程序失败（可能取消了管理员授权）。";
        return;
    }
    gameVoiceError_.clear();
    gameVoiceNotice_ = "已启动 VB-Audio 官方 VB-CABLE 安装程序。请按提示完成安装，然后重启电脑；重启后回到这里点「刷新状态」。";
    setStatus("已启动 VB-CABLE 安装程序（VB-Audio 官方，捐赠制）");
    AppLog::info("App", "启动随包 VB-CABLE 官方安装程序");
}

void App::openVbCableWebsite() {
    ShellExecuteW(nullptr, L"open", L"https://vb-audio.com/Cable/", nullptr, nullptr, SW_SHOWNORMAL);
}

void App::renameVirtualMicToBilimusic() {
    std::string error;
    bool ok = media::GameVoiceEngine::renameVirtualCableCapture(L"BILIMUSIC", &error);
    if (!ok) {
        wchar_t exePath[MAX_PATH * 4] = {};
        const DWORD len = GetModuleFileNameW(nullptr, exePath, (DWORD)(sizeof(exePath) / sizeof(exePath[0])));
        std::wstring exe(exePath, len > 0 ? len : 0);
        SHELLEXECUTEINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        info.lpVerb = L"runas";
        info.lpFile = exe.c_str();
        info.lpParameters = L"--rename-virtual-mic";
        info.nShow = SW_HIDE;
        if (exe.empty() || !ShellExecuteExW(&info)) {
            gameVoiceError_ = "设置虚拟麦克风名称需要管理员授权（可能已取消）。";
            return;
        }
        if (info.hProcess != nullptr) {
            WaitForSingleObject(info.hProcess, 15000);
            DWORD exitCode = 1;
            GetExitCodeProcess(info.hProcess, &exitCode);
            CloseHandle(info.hProcess);
            ok = exitCode == 0;
        }
        if (!ok) {
            gameVoiceError_ = "虚拟麦克风改名失败（需要管理员权限，或 VB-CABLE 录音端点尚未就绪）。";
            return;
        }
    }
    refreshGameVoiceState(true);
    gameVoiceError_.clear();
    if (gameVoiceCable_.capturePresent &&
        gameVoiceCable_.captureName.find("BILIMUSIC") == std::string::npos) {
        gameVoiceNotice_ = "已写入新名称，但 Windows 还没有刷新显示；请重启 BiliMusic（必要时重启电脑）后再查看。";
        setStatus("已尝试把虚拟麦克风改名为 BILIMUSIC，可能需要重启后生效");
    } else if (gameVoiceCable_.capturePresent) {
        gameVoiceNotice_ = "虚拟麦克风已命名为 BILIMUSIC（Windows 完整显示为 BILIMUSIC (VB-Audio Virtual Cable)）。请重启游戏/QQ/微信后重新选择麦克风。";
        setStatus("虚拟麦克风已命名为 BILIMUSIC");
    }
}

void App::openDataFolder() {
    const std::wstring dir = LibraryStore::dataDir();
    ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void App::performUninstall(bool keepData) {
    wchar_t exePath[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring dir(exePath);
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir = dir.substr(0, slash);
    const std::wstring uninstaller = dir + L"\\uninstall.exe";
    if (GetFileAttributesW(uninstaller.c_str()) == INVALID_FILE_ATTRIBUTES) {
        uninstallDialogRequested_ = false;
        setStatus("这是免安装版（没有 uninstall.exe）：直接删掉程序目录即可，数据在 .bilimusic", true);
        return;
    }
    // 延迟批处理：等本进程退出（音频/文件解锁）→ 按选择删数据 → 静默卸载 → 自删
    wchar_t tempDir[MAX_PATH] = {};
    GetTempPathW(MAX_PATH, tempDir);
    const std::wstring batPath = std::wstring(tempDir) + L"bilimusic-uninstall-app.bat";
    std::string script = "@echo off\r\nping -n 3 127.0.0.1 >nul\r\n";
    if (!keepData) {
        script += "rd /s /q \"" + wideToUtf8(LibraryStore::dataDir()) + "\"\r\n";
    }
    script += "start \"\" \"" + wideToUtf8(uninstaller) + "\" /S\r\n";
    script += "del \"%~f0\"\r\n";
    FILE* file = _wfopen(batPath.c_str(), L"wb");
    if (file == nullptr) {
        uninstallDialogRequested_ = false;
        setStatus("写卸载脚本失败（%TEMP% 不可写）", true);
        return;
    }
    fwrite(script.data(), 1, script.size(), file);
    fclose(file);

    std::wstring command = L"cmd.exe /c \"" + batPath + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    const BOOL launched = CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE,
                                        CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
    if (launched) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    AppLog::info("App", keepData ? "应用内卸载：保留歌单与登录" : "应用内卸载：同时删除数据");
    setStatus(keepData ? "正在卸载（保留歌单与登录）…" : "正在卸载（含歌单与登录）…");
    uninstallDialogRequested_ = false;
    settingsDialogRequested_ = false;
    quitRequested_ = true;  // 主循环看到后真退出，交给批处理继续
}

bool App::reloadCurrentMediaAt(double positionMs, bool resumeIfPlaying) {
    if (playingSongId_ < 0) return false;
    const bool wasPlaying = engine_.isPlaying();
    const StoredSong* song = findSong(playingSongId_);
    std::string error;
    bool reloaded = false;
    bool reloadedLocal = false;
    bool reloadedCache = false;
    std::wstring cachePath;
    if (song != nullptr && !song->localPath.empty()) {
        reloaded = engine_.playPath(utf8ToWide(song->localPath), &error);
        reloadedLocal = reloaded;
    }
    if (!reloaded) {
        cachePath = playbackCacheFile(curBvid_, qualityId_);
        if (cacheFileUsable(cachePath)) {
            reloaded = engine_.playPath(cachePath, &error);
            reloadedCache = reloaded;
        }
    }
    if (!reloaded && !curStreamUrl_.empty()) {
        reloaded = engine_.playUrl(curStreamUrl_, kReferer, kUserAgent, &error);
    }
    if (!reloaded && currentIsOnline_ && !curBvid_.empty()) {
        pendingSeekMs_ = positionMs;
        engine_.setVolume(volume_);
        startOnlinePlayFor(playingSongId_, curBvid_, curCid_, playingTitle_, playingArtist_);
        return true;
    }
    if (!reloaded) {
        AppLog::warn("App", "重载媒体失败：" + error);
        return false;
    }
    engine_.setVolume(volume_);
    if (reloadedLocal && song != nullptr) {
        setLocalAudioBadge(utf8ToWide(song->localPath), false, song->durationMs);
    } else if (reloadedCache) {
        setLocalAudioBadge(cachePath, true, song != nullptr ? song->durationMs : 0);
    } else {
        clearLocalAudioBadge();
    }
    if (positionMs > 1500.0) engine_.seekMs((int64_t)positionMs);
    if (resumeIfPlaying && !wasPlaying) engine_.pause();
    seekPreviewMs_ = -1.0;
    stallWatchStartTick_ = 0;
    stallSampleTick_ = 0;
    stallStuckTicks_ = 0;
    stallLastPositionMs_ = positionMs;
    return true;
}

void App::applyPlaybackRate(float rate) {
    float chosen = 0.0f;
    for (float option : Ui::kPlaybackRateOptions) {
        if (std::fabs(option - rate) < 0.001f) {
            chosen = option;
            break;
        }
    }
    if (chosen <= 0.0f) {
        AppLog::warn("App", "忽略不支持的倍速：" + std::to_string(rate));
        return;
    }
    playbackRate_ = chosen;
    bili_.setSetting("audio.playback_rate", std::to_string(chosen));
    const bool ok = engine_.setPlaybackRate(chosen);
    char label[24] = {};
    std::snprintf(label, sizeof(label), "%g×", (double)chosen);
    if (!ok) {
        AppLog::warn("App", std::string("VLC 设置倍速失败：") + label);
        setStatus(std::string("倍速 ") + label + " 未能应用", true);
        return;
    }
    AppLog::info("App", std::string("倍速 -> ") + label +
                                  (preservePitch_ ? "（保持音调）" : "（随速度变调）"));
    setStatus(std::string("倍速：") + label);
}

void App::applyPreservePitch(bool preserve) {
    if (preserve == preservePitch_) return;
    preservePitch_ = preserve;
    bili_.setSetting("audio.preserve_pitch", preserve ? "1" : "0");
    AppLog::info("App", std::string("保持音调 -> ") +
                                  (preserve ? "开（只变速不变调）" : "关（随速度变调）"));
    const bool hadTrack = hasMedia_ && playingSongId_ >= 0;
    const bool wasPlaying = playing_;
    const double resumeAt = positionMs_;
    if (!engine_.setPreservePitch(preserve)) {
        AppLog::warn("App", "切换保调：重建 VLC 实例失败");
        setStatus("切换保调失败（VLC 实例重建失败）", true);
        return;
    }
    if (!hadTrack || pendingRestartOnPlay_) return;
    // setPreservePitch 重建实例后没有 player；reloadCurrentMediaAt 会重新起播。
    // 它内部按重载前的 isPlaying() 决定是否暂停，而此刻必为 false —— 旧状态是播放时传 false，
    // 旧状态是暂停时传 true（重载后补一次 pause，保持暂停）。
    if (!reloadCurrentMediaAt(resumeAt, !wasPlaying)) {
        setStatus("切换保调后恢复播放失败", true);
        return;
    }
    positionMs_ = resumeAt;
    playing_ = wasPlaying;
    playbackOverrideUntil_ = GetTickCount64() + 450;
    setStatus(preserve ? "已开启保持音调（只变速不变调）" : "已关闭保持音调（随速度变调）");
}

namespace {

std::string backgroundModeDisplayName(const std::string& mode) {
    if (mode == "mist") return "烟雾";
    if (mode == "aurora") return "极光";
    if (mode == "wallpaper") return "桌面壁纸";
    if (mode == "image") return "本地图片";
    if (mode == "we") return "WE 壁纸";
    return "丝绸";
}
bool isBackgroundModeValid(const std::string& mode) {
    return mode == "silk" || mode == "mist" || mode == "aurora" || mode == "wallpaper" ||
           mode == "image" || mode == "we";
}
std::string asciiLowerCopy(std::string text) {
    for (char& c : text) c = (char)std::tolower((unsigned char)c);
    return text;
}

ImU32 fadeImColor(ImU32 color, float alpha) {
    const ImU32 a = (ImU32)(((color >> IM_COL32_A_SHIFT) & 0xFF) * alpha);
    return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

}  // namespace

void App::setBackgroundMode(const std::string& mode) {
    if (!isBackgroundModeValid(mode)) return;
    if (backgroundMode_ == mode) return;
    backgroundMode_ = mode;
    bili_.setSetting("ui.background_mode", mode);
    AppLog::info("App", "背景模式：" + backgroundModeDisplayName(mode));
}

void App::pickBackgroundImage() {
    const std::wstring path = chooseImageFileW(L"选择背景图片");
    if (path.empty()) return;
    backgroundImagePath_ = wideToUtf8(path);
    bili_.setSetting("ui.background_image", backgroundImagePath_);
    setBackgroundMode("image");
    AppLog::info("App", "背景图片：" + backgroundImagePath_);
}

void App::openBackgroundPanel() {
    backgroundPanelRequested_ = true;
}

void App::drawBackgroundPanel() {
    if (backgroundPanelRequested_) {
        ImGui::OpenPopup("背景设置");
        backgroundPanelRequested_ = false;
    }
    const ImVec2 center(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);
    // 独立玻璃样式：可在主界面与正在播放页打开
    ImGui::PushStyleColor(ImGuiCol_Text, Ui::Vec4(Ui::Colors::Text));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, Ui::Vec4(Ui::Colors::Text2));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, Ui::Vec4(Ui::Colors::Dialog));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, Ui::Vec4(Ui::Colors::Dialog));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.20f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Ui::Vec4(Ui::Colors::TagBg));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, Ui::Vec4(Ui::Colors::Hover));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::Hover));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 18.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 7.0f));
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(560.0f, 0.0f), ImVec2(560.0f, 4000.0f));
    bool closeRequested = false;
    bool openWeAfterClose = false;
    if (ImGui::BeginPopupModal("背景设置", nullptr,
                               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_AlwaysAutoResize)) {
        backgroundPanelOpen_ = true;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImGui::TextUnformatted("背景");
        ImGui::PushFont(Ui::GetFonts().small);
        ImGui::TextDisabled("主界面与正在播放页共用 · 选择后立即生效");
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        struct BackgroundOption {
            const char* id;
            const char* title;
            const char* desc;
            uint32_t icon;
        };
        const BackgroundOption options[6] = {
            {"silk", "丝绸", "跟随封面取色的柔和流动丝绸", Icons::MusicNote},
            {"mist", "烟雾", "朦胧烟雾质感，安静不抢画面", Icons::BlurOn},
            {"aurora", "极光", "冷色极光氛围，随封面色彩变化", Icons::Bedtime},
            {"wallpaper", "桌面壁纸", "使用当前 Windows 桌面壁纸", Icons::Image},
            {"image", "本地图片", "从电脑里选一张图片作为背景", Icons::FolderOpen},
            {"we", "Wallpaper Engine 壁纸", "本机工坊 / 自建壁纸库（视频、场景与网页壁纸）", Icons::GraphicEq},
        };
        const float rowW = 520.0f;
        const float rowH = 54.0f;
        for (const BackgroundOption& opt : options) {
            ImGui::PushID(opt.id);
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            const bool pressed = ImGui::InvisibleButton("##bg_option", ImVec2(rowW, rowH));
            const bool hovered = ImGui::IsItemHovered();
            const bool current = backgroundMode_ == opt.id;
            if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (hovered || current) {
                dl->AddRectFilled(pos, ImVec2(pos.x + rowW, pos.y + rowH),
                                  current ? Ui::Colors::BrandSoft : Ui::Colors::Hover, 10.0f);
                dl->AddRect(pos, ImVec2(pos.x + rowW, pos.y + rowH),
                            current ? IM_COL32(0xEC, 0x41, 0x41, 130) : IM_COL32(255, 255, 255, 46),
                            10.0f, 0, 1.0f);
            }
            const float iconSize = 20.0f;
            dl->AddText(Ui::GetFonts().body, iconSize,
                        ImVec2(pos.x + 16.0f, pos.y + (rowH - iconSize) * 0.5f),
                        current ? Ui::Colors::BrandHover : (hovered ? Ui::Colors::Text : Ui::Colors::Text2),
                        Icons::Utf8(opt.icon).c_str());
            dl->AddText(Ui::GetFonts().body, 15.0f, ImVec2(pos.x + 52.0f, pos.y + 8.0f),
                        Ui::Colors::Text, opt.title);
            dl->AddText(Ui::GetFonts().small, 12.0f, ImVec2(pos.x + 52.0f, pos.y + 30.0f),
                        Ui::Colors::Text2, opt.desc);
            if (current) {
                const std::string cur = "当前";
                const float cw = Ui::MeasureText(Ui::GetFonts().small, 12.0f, cur);
                dl->AddText(Ui::GetFonts().small, 12.0f,
                            ImVec2(pos.x + rowW - 16.0f - cw, pos.y + (rowH - 12.0f) * 0.5f - 1.0f),
                            Ui::Colors::BrandHover, cur.c_str());
            }
            if (pressed) {
                const std::string id = opt.id;
                if (id == "image") {
                    if (backgroundImagePath_.empty()) pickBackgroundImage();
                    else setBackgroundMode("image");
                    if (!backgroundImagePath_.empty()) closeRequested = true;
                } else if (id == "we") {
                    closeRequested = true;
                    openWeAfterClose = true;
                } else {
                    setBackgroundMode(id);
                    closeRequested = true;
                }
            }
            ImGui::PopID();
        }
        ImGui::Spacing();
        {
            const bool waveOn = immersiveShowWave_;
            if (waveOn) {
                ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::BrandSoft));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::BrandSoftHover));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::BrandSoftHover));
            }
            if (ImGui::Button(waveOn ? "正在播放页显示频谱：开" : "正在播放页显示频谱：关",
                              ImVec2(0.0f, 32.0f))) {
                immersiveShowWave_ = !immersiveShowWave_;
            }
            if (waveOn) ImGui::PopStyleColor(3);
        }
        ImGui::Spacing();
        drawWePerformanceSelector();
        ImGui::Dummy(ImVec2(0.0f, 2.0f));
        ImGui::PushFont(Ui::GetFonts().small);
        ImGui::TextDisabled("更多背景与性能选项可在「设置」中调整");
        ImGui::PopFont();
        ImGui::Spacing();
        if (ImGui::Button("关闭", ImVec2(110.0f, 32.0f))) closeRequested = true;
        if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            closeRequested = true;
        }
        if (closeRequested) {
            backgroundPanelOpen_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else {
        backgroundPanelOpen_ = false;
    }
    if (openWeAfterClose) {
        backgroundPanelOpen_ = false;
        openWePicker();
    }
    ImGui::PopStyleVar(5);
    ImGui::PopStyleColor(12);
}

void App::openWePicker() {
    wePickerRequested_ = true;
    weScanRequested_ = true;
    wePickerHint_.clear();
}

void App::drawWePicker() {
    if (wePickerRequested_) {
        ImGui::OpenPopup("Wallpaper Engine 壁纸");
        wePickerRequested_ = false;
    }
    const ImVec2 center(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);
    // 独立设置样式：主界面（drawDialogs 之后）与正在播放页都直接调用。
    ImGui::PushStyleColor(ImGuiCol_Text, Ui::Vec4(Ui::Colors::Text));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, Ui::Vec4(Ui::Colors::Text2));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, Ui::Vec4(Ui::Colors::Dialog));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, Ui::Vec4(Ui::Colors::Dialog));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.20f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Ui::Vec4(Ui::Colors::TagBg));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, Ui::Vec4(Ui::Colors::Hover));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::Hover));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 18.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 7.0f));
    const float modalH = std::min(700.0f, std::max(520.0f, ImGui::GetIO().DisplaySize.y - 36.0f));
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(830.0f, modalH), ImGuiCond_Always);
    if (ImGui::BeginPopupModal("Wallpaper Engine 壁纸", nullptr,
                               ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                   ImGuiWindowFlags_NoSavedSettings)) {
        wePickerOpen_ = true;
        const std::vector<Ui::WeWallpaperEntry>& all = Ui::WeWallpapers(weScanRequested_);
        weScanRequested_ = false;
        int playableVideo = 0;
        int playableScene = 0;
        int playableWeb = 0;
        int presetCount = 0;
        int otherCount = 0;
        for (const Ui::WeWallpaperEntry& e : all) {
            if (e.type == "video") {
                if (e.playable) ++playableVideo;
            } else if (e.type == "scene") {
                if (e.playable) ++playableScene;
            } else if (e.type == "web") {
                if (e.playable) ++playableWeb;
            } else if (e.type == "preset") {
                ++presetCount;
            } else if (e.type == "picture" || e.type == "image") {
                ++otherCount;
            } else {
                ++otherCount;
            }
        }
        ImGui::TextUnformatted("Wallpaper Engine 壁纸库（本机）");
        ImGui::SameLine();
        ImGui::TextDisabled("只读扫描 · 不需要 Wallpaper Engine 正在运行");
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 790.0f);
        ImGui::TextDisabled("共 %d 个：视频 %d、场景 %d、网页 %d 可立即用作背景（场景/网页由 WebView2 + WebWallGL 实时渲染）；预设 %d、其他 %d 暂不可独立使用",
                            (int)all.size(), playableVideo, playableScene, playableWeb, presetCount, otherCount);
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        ImGui::SetNextItemWidth(300.0f);
        ImGui::InputTextWithHint("##we_search", "搜索标题 / 工坊 ID / 文件名", weSearch_,
                                 sizeof(weSearch_));
        ImGui::SameLine();
        if (ImGui::Button("重新扫描", ImVec2(92.0f, 0.0f))) {
            weScanRequested_ = true;
            wePickerHint_.clear();
        }
        ImGui::SameLine();
        ImGui::TextDisabled("来自工坊 431960 / myprojects / defaultprojects");
        struct WeFilterOption {
            const char* label;
            int id;
        };
        static const WeFilterOption kFilters[] = {{"全部", 0}, {"可立即使用", 1}, {"视频", 2},
                                                  {"场景", 3}, {"网页", 4}, {"预设", 5}};
        for (const WeFilterOption& f : kFilters) {
            const bool active = weFilter_ == f.id;
            if (active) {
                ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::Brand));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::BrandHover));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::BrandHover));
                ImGui::PushStyleColor(ImGuiCol_Text, Ui::Vec4(Ui::Colors::White));
            }
            if (ImGui::Button(f.label, ImVec2(0.0f, 26.0f))) weFilter_ = f.id;
            if (active) ImGui::PopStyleColor(4);
            ImGui::SameLine();
        }
        ImGui::NewLine();
        // 过滤（标题 / 工坊 ID / 入口文件名 / 类型 / 来源）
        const std::string needle = asciiLowerCopy(weSearch_);
        std::vector<const Ui::WeWallpaperEntry*> items;
        items.reserve(all.size());
        for (const Ui::WeWallpaperEntry& e : all) {
            if (weFilter_ == 1 && !e.playable) continue;
            if (weFilter_ == 2 && e.type != "video") continue;
            if (weFilter_ == 3 && e.type != "scene") continue;
            if (weFilter_ == 4 && e.type != "web") continue;
            if (weFilter_ == 5 && e.type != "preset") continue;
            if (!needle.empty()) {
                const std::string hay = asciiLowerCopy(e.title + " " + e.workshopId + " " +
                                                    e.entryFile + " " + e.type + " " + e.source + " " +
                                                    e.projectDir);
                if (hay.find(needle) == std::string::npos) continue;
            }
            items.push_back(&e);
        }
        ImGui::TextDisabled("显示 %d / %d 个 · 选中的壁纸会保存为背景，不修改 Wallpaper Engine 设置",
                            (int)items.size(), (int)all.size());
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
        const float listH = std::max(160.0f, modalH - 300.0f);
        ImGui::BeginChild("##we_list", ImVec2(0.0f, listH), ImGuiChildFlags_None);
        ImDrawList* ld = ImGui::GetWindowDrawList();
        const float rowH = 56.0f;
        const float rowW = ImGui::GetContentRegionAvail().x;
        if (items.empty()) {
            ImGui::Dummy(ImVec2(1.0f, 28.0f));
            ImGui::TextDisabled(all.empty() ? "没有扫描到本机 Wallpaper Engine 壁纸。请确认已通过 Steam 订阅创意工坊壁纸（431960），或 Wallpaper Engine 安装在常见 Steam 库目录。"
                                            : "没有匹配当前搜索 / 筛选的壁纸。");
        }
        for (size_t idx = 0; idx < items.size(); ++idx) {
            const Ui::WeWallpaperEntry& e = *items[idx];
            ImGui::PushID((int)idx);
            const ImVec2 rp = ImGui::GetCursorScreenPos();
            const bool clicked = ImGui::InvisibleButton("##we_row", ImVec2(rowW, rowH));
            const bool hovered = ImGui::IsItemHovered();
            ImGui::PopID();
            if (hovered && e.playable) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            const bool current =
                backgroundMode_ == "we" && !weWallpaperPath_.empty() && e.projectDir == weWallpaperPath_;
            if (hovered || current) {
                ld->AddRectFilled(rp, ImVec2(rp.x + rowW, rp.y + rowH - 2.0f),
                                  current ? IM_COL32(0xEC, 0x41, 0x41, 56) : Ui::Colors::Hover, 10.0f);
            }
            // 缩略图：后台线程读图并居中缩成 152×84 小图，主线程只上传小纹理；未就绪时用类型色占位。
            const ImVec2 thumbMin(rp.x + 10.0f, rp.y + 6.0f);
            const ImVec2 thumbMax(thumbMin.x + 76.0f, thumbMin.y + 42.0f);
            ImTextureID preview = 0;
            if (!e.previewPath.empty()) preview = Ui::ThumbnailTextureFor(e.previewPath, 152, 84);
            if (preview != 0) {
                ld->AddImageRounded(preview, thumbMin, thumbMax, ImVec2(0.0f, 0.0f), ImVec2(1.0f, 1.0f),
                                    IM_COL32(255, 255, 255, e.playable ? 235 : 140), 7.0f);
            } else {
                ImU32 fill = IM_COL32(0x3A, 0x3A, 0x44, 200);
                if (e.type == "video") fill = IM_COL32(0xEC, 0x41, 0x41, 96);
                else if (e.type == "scene") fill = IM_COL32(0x7C, 0x5C, 0xE0, 110);
                else if (e.type == "web") fill = IM_COL32(0x27, 0x9A, 0x8E, 110);
                else if (e.type == "preset") fill = IM_COL32(0x80, 0x70, 0x60, 100);
                ld->AddRectFilled(thumbMin, thumbMax, fill, 7.0f);
                const std::string glyph =
                    e.type == "video" ? Icons::Utf8(Icons::PlayArrow) : Icons::Utf8(Icons::Image);
                const float gs = 22.0f;
                const float gw = Ui::MeasureText(Ui::GetFonts().body, gs, glyph);
                ld->AddText(Ui::GetFonts().body, gs,
                            ImVec2(thumbMin.x + (76.0f - gw) * 0.5f,
                                   thumbMin.y + (42.0f - gs) * 0.5f - 2.0f),
                            IM_COL32(245, 245, 250, e.playable ? 225 : 140), glyph.c_str());
            }
            // 右侧状态
            std::string status;
            if (current) status = "当前使用";
            else if (e.playable) status = Ui::WeWallpaperTypeLabel(e.type) + " · 可立即使用";
            else if (e.type == "scene" || e.type == "web")
                status = Ui::WeWallpaperTypeLabel(e.type) + " · 不可用";
            else if (e.type == "preset") status = "预设 · 不可独立使用";
            else if (e.type == "picture" || e.type == "image") status = "图片 · 暂未启用";
            else status = "其他 · 暂不支持";
            const float statusFont = 15.0f;
            const float statusW = Ui::MeasureText(Ui::GetFonts().small, statusFont, status);
            const ImU32 statusColor = current
                                          ? IM_COL32(0xFF, 0x9A, 0x9A, 255)
                                          : (e.playable ? IM_COL32(0x9A, 0xE3, 0xAE, 255)
                                                        : IM_COL32(0x9A, 0x9A, 0xA6, 210));
            ld->AddText(Ui::GetFonts().small, statusFont,
                        ImVec2(rp.x + rowW - 14.0f - statusW, rp.y + 10.0f), statusColor,
                        status.c_str());
            const float titleX = rp.x + 100.0f;
            const float titleW = std::max(120.0f, rowW - 100.0f - 160.0f);
            Ui::TextEllipsis(e.title, titleW, Ui::GetFonts().body,
                             e.playable ? IM_COL32(0xF2, 0xF2, 0xF4, 255) : IM_COL32(0xF2, 0xF2, 0xF4, 170),
                             ImVec2(titleX, rp.y + 6.0f));
            std::string sub = e.source;
            if (!e.workshopId.empty()) sub += " · " + e.workshopId;
            if (!e.entryFile.empty()) sub += " · " + e.entryFile;
            Ui::TextEllipsis(sub, rowW - 100.0f - 20.0f, Ui::GetFonts().small,
                             IM_COL32(0xA6, 0xA6, 0xAE, e.playable ? 255 : 170),
                             ImVec2(titleX, rp.y + 29.0f));
            if (hovered && !e.playable && !e.hint.empty()) {
                ImGui::SetTooltip("%s", e.hint.c_str());
            }
            if (clicked) {
                if (e.playable) {
                    weWallpaperPath_ = e.projectDir;
                    bili_.setSetting("ui.we_wallpaper", weWallpaperPath_);
                    setBackgroundMode("we");
                    AppLog::info("WeWallpaper", "选择本机壁纸：" + e.title + "（" + e.projectDir + "）");
                    wePickerHint_.clear();
                    wePickerOpen_ = false;
                    ImGui::CloseCurrentPopup();
                } else {
                    wePickerHint_ = e.hint;
                }
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();  // ItemSpacing（列表）
        ImGui::Spacing();
        std::string footer = wePickerHint_;
        if (footer.empty()) {
            if (backgroundMode_ == "we" && !weWallpaperPath_.empty()) {
                const Ui::WeWallpaperEntry* cur = Ui::FindWeWallpaper(weWallpaperPath_);
                if (cur != nullptr) {
                    footer = "当前使用：" + cur->title + "（" + Ui::WeWallpaperTypeLabel(cur->type) + "）";
                    if (cur->type == "scene" || cur->type == "web") {
                        const std::string st = Ui::WebWallpaperStatusText();
                        if (!st.empty()) footer += " · " + st;
                    }
                } else {
                    footer = "当前 WE 壁纸已不在本机库中，将回退封面氛围";
                }
            } else {
                footer = "点选一张“可立即使用”的壁纸即可设为背景（视频由内置 libVLC 播放，场景/网页由 WebView2 + WebWallGL 实时渲染）；依赖型预设不能独立使用。";
            }
        }
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 790.0f);
        ImGui::TextDisabled("%s", footer.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (ImGui::Button("关闭", ImVec2(110.0f, 32.0f))) {
            wePickerOpen_ = false;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::GetIO().WantTextInput) {
            wePickerOpen_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    } else {
        wePickerOpen_ = false;
    }
    ImGui::PopStyleVar(5);
    ImGui::PopStyleColor(12);
}

void App::setWePerformance(const std::string& profile) {
    const std::string p = (profile == "saver" || profile == "high") ? profile : "balanced";
    if (p == wePerformance_) return;
    wePerformance_ = p;
    bili_.setSetting("ui.we_performance", p);
    Ui::WeWallpaperSetPerformance(p);
    Ui::WebWallpaperSetPerformance(p);
    const char* label = p == "saver" ? "省电" : (p == "high" ? "高清" : "均衡");
    AppLog::info("App", std::string("WE 壁纸性能档位：") + label + "（" + p +
                            "）· 视频/场景/网页壁纸按新档位重载");
}

void App::drawWePerformanceSelector() {
    struct PerfOption {
        const char* key;
        const char* name;
        const char* desc;
    };
    static const PerfOption kOptions[3] = {
        {"saver", "省电（低配 / 核显 / 笔记本）",
         "壁纸抓帧与解码分辨率降到约 70%，场景 24fps，简化后处理；更省 CPU / GPU / 电量。"},
        {"balanced", "均衡（推荐）",
         "窗口按实际像素、全屏按屏幕原生分辨率，场景 30fps、中等后处理；清晰与占用平衡。"},
        {"high", "高清（独显高配）",
         "窗口与全屏都按屏幕原生分辨率抓帧/解码，30fps、完整后处理；画面更细腻但更吃 CPU / GPU。"},
    };
    int idx = 1;
    for (int i = 0; i < 3; ++i) {
        if (wePerformance_ == kOptions[i].key) { idx = i; break; }
    }
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("WE 壁纸性能");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(260.0f);
    if (ImGui::BeginCombo("##we_perf_profile", kOptions[idx].name)) {
        for (int i = 0; i < 3; ++i) {
            const bool selected = i == idx;
            ImGui::PushID(i);
            if (ImGui::Selectable(kOptions[i].name, selected)) setWePerformance(kOptions[i].key);
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::PushFont(Ui::GetFonts().small);
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 460.0f);
    ImGui::TextDisabled("%s", kOptions[idx].desc);
    ImGui::PopTextWrapPos();
    ImGui::PopFont();
}

void App::drawTitleMarqueeOption() {
    if (ImGui::Checkbox("长标题滚动显示", &titleMarqueeEnabled_)) {
        bili_.setSetting("ui.title_marquee", titleMarqueeEnabled_ ? "1" : "0");
        titleMarqueeStartTick_ = 0;
        titleMarqueeTitle_.clear();
        titleMarqueeWasScrolling_ = false;
        AppLog::info("App", std::string("长标题滚动显示：") + (titleMarqueeEnabled_ ? "开" : "关"));
    }
    ImGui::PushFont(Ui::GetFonts().small);
    ImGui::TextDisabled("标题过长时左右滚动展示完整标题；关闭则保持居中省略");
    ImGui::PopFont();
}

void App::drawBackgroundLayer(ImDrawList* draw, float x, float y, float width, float height,
                              float alpha, bool nowPlaying) {
    if (draw == nullptr || width <= 1.0f || height <= 1.0f) return;
    // 背景输出分辨率跟随当前显示尺寸（实际参数还要看 WE 性能档位）。
    const ImGuiIO& bgIo = ImGui::GetIO();
    Ui::WeWallpaperSetTargetSize((int)std::lround(width * bgIo.DisplayFramebufferScale.x),
                                 (int)std::lround(height * bgIo.DisplayFramebufferScale.y));
    Ui::WebWallpaperSetTargetSize((int)std::lround(width * bgIo.DisplayFramebufferScale.x),
                                  (int)std::lround(height * bgIo.DisplayFramebufferScale.y));
    const ImVec2 min(x, y);
    const ImVec2 max(x + width, y + height);
    std::string coverUrl;
    std::string coverPath;
    fillSingleCover(findSong(playingSongId_), store_.playlists(), &coverUrl, &coverPath);
    const std::string seed = (playingTitle_.empty() ? "BiliMusic" : playingTitle_) + "|" + playingArtist_;
    // 让在线封面开始缓存（已缓存/本地路径封面直接返回纹理）
    Ui::CoverTextureFor(coverUrl, coverPath);
    const Ui::ColorPalette palette = Ui::PaletteForCover(coverUrl, coverPath, seed);

    ImTextureID texture = 0;
    bool imageMode = false;
    bool ambience = false;
    ImTextureID weTexture = 0;
    int weWidth = 0;
    int weHeight = 0;
    ImTextureID prevTexture = 0;
    int prevWidth = 0;
    int prevHeight = 0;
    float prevAlpha = 1.0f;
    const Ui::WeWallpaperEntry* curEntry = nullptr;
    if (backgroundMode_ == "we" && !weWallpaperPath_.empty()) {
        curEntry = Ui::FindWeWallpaper(weWallpaperPath_);
        if (curEntry != nullptr && (curEntry->type == "scene" || curEntry->type == "web")) {
            // 场景/网页：WebView2 + WebWallGL；同时释放可能存在的视频解码器（旧帧保留作占位）。
            Ui::WeWallpaperTexture(std::string());
            weTexture = Ui::WebWallpaperTexture(curEntry->projectDir, curEntry->type, curEntry->entryFile,
                                                &weWidth, &weHeight);
            if (weTexture != 0) {
                prevTexture = Ui::WebWallpaperPreviousTexture(&prevWidth, &prevHeight, &prevAlpha);
            } else {
                weTexture = Ui::WeWallpaperLastTexture(&weWidth, &weHeight);
            }
        } else if (curEntry != nullptr && curEntry->type == "video") {
            // 视频：libVLC；同时释放场景/网页 WebView2（旧帧保留作占位）。
            Ui::WebWallpaperTexture(std::string(), std::string(), std::string());
            weTexture = Ui::WeWallpaperTexture(weWallpaperPath_, &weWidth, &weHeight);
            if (weTexture != 0) {
                prevTexture = Ui::WeWallpaperPreviousTexture(&prevWidth, &prevHeight, &prevAlpha);
            } else {
                weTexture = Ui::WebWallpaperLastTexture(&weWidth, &weHeight);
            }
        } else {
            // 壁纸缺失/不可用或工程目录无有效条目：释放运行中的实例，先保留旧画面占位。
            Ui::WeWallpaperTexture(std::string());
            Ui::WebWallpaperTexture(std::string(), std::string(), std::string());
            weTexture = Ui::WeWallpaperLastTexture(&weWidth, &weHeight);
            if (weTexture == 0) weTexture = Ui::WebWallpaperLastTexture(&weWidth, &weHeight);
        }
        if (weTexture == 0 && curEntry != nullptr && !curEntry->previewPath.empty()) {
            // 首次启动（无历史画面缓存）时用壁纸预览图先占位，避免先显示默认背景。
            const ImTextureID pv = Ui::ThumbnailTextureFor(curEntry->previewPath, 512, 288);
            if (pv != 0) {
                weTexture = pv;
                weWidth = 512;
                weHeight = 288;
            }
        }
    } else {
        Ui::WeWallpaperTexture(std::string());
        Ui::WebWallpaperTexture(std::string(), std::string(), std::string());
    }
    if (backgroundMode_ == "wallpaper") {
        texture = Ui::WallpaperBackgroundTexture();
        imageMode = texture != 0;
    } else if (backgroundMode_ == "image") {
        texture = Ui::ImageBackgroundTexture(backgroundImagePath_);
        imageMode = texture != 0;
    } else if (backgroundMode_ == "we") {
        texture = weTexture;
        imageMode = texture != 0;
    }
    if (texture == 0) {
        const std::string style = (backgroundMode_ == "mist" || backgroundMode_ == "aurora")
                                      ? backgroundMode_
                                      : "silk";
        texture = Ui::AmbienceTexture(palette, style);
        ambience = texture != 0;
    }
    if (texture != 0) {
        int texW = 0;
        int texH = 0;
        if (backgroundMode_ == "we" && weTexture != 0 && texture == weTexture) {
            texW = weWidth;
            texH = weHeight;
        } else {
            Ui::CoverTextureSize(texture, &texW, &texH);
        }
        auto drawCover = [&](ImTextureID tex, int tw, int th, float layerAlpha) {
            if (tex == 0 || layerAlpha <= 0.0f) return;
            ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
            if (tw > 0 && th > 0) {
                const float screenAspect = width / height;
                const float texAspect = (float)tw / (float)th;
                if (texAspect > screenAspect) {
                    const float visible = screenAspect / texAspect;
                    uv0.x = (1.0f - visible) * 0.5f;
                    uv1.x = uv0.x + visible;
                } else {
                    const float visible = texAspect / screenAspect;
                    uv0.y = (1.0f - visible) * 0.5f;
                    uv1.y = uv0.y + visible;
                }
            }
            draw->AddImage(tex, min, max, uv0, uv1,
                           fadeImColor(IM_COL32(255, 255, 255, 255), alpha * std::clamp(layerAlpha, 0.0f, 1.0f)));
        };
        if (ambience) {
            // 轻微呼吸/漂移：裁掉边缘一小圈再缓慢平移 UV，不会露边
            ImVec2 uv0(0.0f, 0.0f), uv1(1.0f, 1.0f);
            const float t = (float)ImGui::GetTime();
            const float dx = std::sin(t * 0.11f) * 0.010f + std::cos(t * 0.06f) * 0.004f;
            const float dy = std::cos(t * 0.09f) * 0.008f;
            const float cu = (uv0.x + uv1.x) * 0.5f;
            const float cv = (uv0.y + uv1.y) * 0.5f;
            const float hu = (uv1.x - uv0.x) * 0.5f * 0.93f;
            const float hv = (uv1.y - uv0.y) * 0.5f * 0.93f;
            uv0 = ImVec2(cu - hu + dx, cv - hv + dy);
            uv1 = ImVec2(cu + hu + dx, cv + hv + dy);
            draw->AddImage(texture, min, max, uv0, uv1, fadeImColor(IM_COL32(255, 255, 255, 255), alpha));
        } else if (prevTexture != 0 && prevTexture != texture) {
            // 新壁纸/新档位首帧已到：旧帧垫底，新帧从 alpha 0 淡入到 1（约 280ms）。
            drawCover(prevTexture, prevWidth, prevHeight, 1.0f);
            drawCover(texture, texW, texH, prevAlpha);
        } else {
            drawCover(texture, texW, texH, 1.0f);
        }
    } else {
        draw->AddRectFilledMultiColor(min, max, fadeImColor(IM_COL32(0x18, 0x18, 0x22, 255), alpha),
                                      fadeImColor(IM_COL32(0x18, 0x18, 0x22, 255), alpha),
                                      fadeImColor(IM_COL32(0x08, 0x09, 0x0E, 255), alpha),
                                      fadeImColor(IM_COL32(0x08, 0x09, 0x0E, 255), alpha));
    }
    if (imageMode) {
        // 壁纸/图片/视频模式：压暗 + 上下渐变，保证界面文字可读。
        // 视频画面亮部变化大（雪景/天空），压暗比其他图片略重一些。
        const bool videoBackground = backgroundMode_ == "we";
        const int whole = nowPlaying ? (videoBackground ? 0x70 : 0x48) : (videoBackground ? 0x96 : 0x86);
        draw->AddRectFilled(min, max, fadeImColor(IM_COL32(0, 0, 0, whole), alpha));
        const int topA = nowPlaying ? (videoBackground ? 0x40 : 0x24) : (videoBackground ? 0x4C : 0x3C);
        const int botA = nowPlaying ? (videoBackground ? 0xA8 : 0x88) : (videoBackground ? 0xB0 : 0x9A);
        draw->AddRectFilledMultiColor(min, max, fadeImColor(IM_COL32(0, 0, 0, topA), alpha),
                                      fadeImColor(IM_COL32(0, 0, 0, topA), alpha),
                                      fadeImColor(IM_COL32(0, 0, 0, botA), alpha),
                                      fadeImColor(IM_COL32(0, 0, 0, botA), alpha));
    } else {
        const int whole = nowPlaying ? 0x10 : 0x38;
        draw->AddRectFilled(min, max, fadeImColor(IM_COL32(0, 0, 0, whole), alpha));
        const int topA = nowPlaying ? 0x12 : 0x34;
        const int botA = nowPlaying ? 0x5C : 0x5E;
        draw->AddRectFilledMultiColor(min, max, fadeImColor(IM_COL32(0, 0, 0, topA), alpha),
                                      fadeImColor(IM_COL32(0, 0, 0, topA), alpha),
                                      fadeImColor(IM_COL32(0, 0, 0, botA), alpha),
                                      fadeImColor(IM_COL32(0, 0, 0, botA), alpha));
    }
}

void App::openImmersive() {
    if (immersiveOpen_ && !immersiveClosing_) return;
    immersiveOpen_ = true;
    immersiveClosing_ = false;
    immersiveAnim_ = 0.0f;
    immersiveTab_ = 0;
    immersiveUiAlpha_ = 1.0f;
    immersiveLastActivityTick_ = GetTickCount64();
    immersiveCenterAnim_ = 0.0f;
    immersiveCenterDocked_ = false;
    immersiveCenterDockTimer_ = 0.0f;
    immersiveSettingsRequested_ = false;
    immersiveModeTip_.clear();
    titleMarqueeStartTick_ = 0;
    titleMarqueeTitle_.clear();
    titleMarqueeWasScrolling_ = false;
    media::AudioSpectrum::start();  // 沉浸模式期间才采集频谱（对齐 Java 版）
    AppLog::info("App", "打开沉浸模式（自下而上滑入）");
}

void App::closeImmersive() {
    if (!immersiveOpen_) return;
    if (immersiveFullscreen_) {
        glfwSetWindowMonitor(window_, nullptr, savedWindowX_, savedWindowY_, savedWindowW_,
                             savedWindowH_, GLFW_DONT_CARE);
        immersiveFullscreen_ = false;
    }
    immersiveClosing_ = true;
    AppLog::info("App", "关闭沉浸模式");
}

void App::toggleImmersiveFullscreen() {
    if (window_ == nullptr) return;
    if (!immersiveFullscreen_) {
        glfwGetWindowPos(window_, &savedWindowX_, &savedWindowY_);
        glfwGetWindowSize(window_, &savedWindowW_, &savedWindowH_);
        GLFWmonitor* monitor = glfwGetPrimaryMonitor();
        if (monitor == nullptr) return;
        const GLFWvidmode* mode = glfwGetVideoMode(monitor);
        if (mode == nullptr) return;
        glfwSetWindowMonitor(window_, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
        immersiveFullscreen_ = true;
        AppLog::info("App", "沉浸模式：进入全屏");
    } else {
        glfwSetWindowMonitor(window_, nullptr, savedWindowX_, savedWindowY_, savedWindowW_,
                             savedWindowH_, GLFW_DONT_CARE);
        immersiveFullscreen_ = false;
        AppLog::info("App", "沉浸模式：退出全屏");
    }
}

void App::drawImmersive() {
    const ImGuiIO& io = ImGui::GetIO();
    const float delta = io.DeltaTime > 0.0f ? io.DeltaTime : 0.016f;
    if (immersiveClosing_) {
        immersiveAnim_ = std::max(0.0f, immersiveAnim_ - delta * 4.5f);
    } else if (immersiveOpen_) {
        immersiveAnim_ = std::min(1.0f, immersiveAnim_ + delta * 4.5f);
    } else {
        return;
    }
    const float anim = immersiveAnim_;
    if (anim <= 0.0f) {
        immersiveOpen_ = false;
        immersiveClosing_ = false;
        media::AudioSpectrum::stop();
        return;
    }
    const float width = io.DisplaySize.x;
    const float height = io.DisplaySize.y;
    const float slideOffset = (1.0f - anim) * height;
    const float scale = std::min(width / 1240.0f, height / 860.0f);
    auto px = [scale](float value) { return value * scale; };

    // 5 秒无操作后前景 UI 渐隐（背景保留）；鼠标移动/点击/滚轮/按键/控件交互时渐显并保持。
    const uint64_t activityNow = GetTickCount64();
    const bool pointerOrWheelActive = io.MouseDown[0] || io.MouseDown[1] || io.MouseDown[2] ||
                                      io.MouseWheel != 0.0f ||
                                      ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
                                      ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
                                      ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
                                      ImGui::IsMouseReleased(ImGuiMouseButton_Left) ||
                                      ImGui::IsMouseReleased(ImGuiMouseButton_Right) ||
                                      ImGui::IsMouseReleased(ImGuiMouseButton_Middle);
    static ImVec2 lastUiMouse(-1e9f, -1e9f);
    if (io.MousePos.x != lastUiMouse.x || io.MousePos.y != lastUiMouse.y || pointerOrWheelActive) {
        immersiveLastActivityTick_ = activityNow;
        lastUiMouse = io.MousePos;
    }
    if (immersiveLastActivityTick_ == 0) immersiveLastActivityTick_ = activityNow;
    bool anyKeyDown = io.InputQueueCharacters.Size > 0 || io.KeyCtrl || io.KeyShift || io.KeyAlt ||
                      io.KeySuper;
    if (!anyKeyDown) {
        for (int i = 0; i < ImGuiKey_NamedKey_COUNT; ++i) {
            if (io.KeysData[i].Down || io.KeysData[i].DownDuration == 0.0f) {
                anyKeyDown = true;
                break;
            }
        }
    }
    const bool interacting = ImGui::IsAnyItemActive() || pointerOrWheelActive || anyKeyDown ||
                             wePickerOpen_ || backgroundPanelOpen_ ||
                             ImGui::IsPopupOpen("正在播放 · 输出设备") ||
                             ImGui::IsPopupOpen("沉浸设置");
    if (interacting) immersiveLastActivityTick_ = activityNow;
    const bool wantUi = interacting || (activityNow - immersiveLastActivityTick_ < 5000);
    const float targetUiAlpha = wantUi ? 1.0f : 0.0f;
    immersiveUiAlpha_ += (targetUiAlpha - immersiveUiAlpha_) * std::min(1.0f, delta * 6.0f);
    if (targetUiAlpha > 0.5f && immersiveUiAlpha_ > 0.995f) immersiveUiAlpha_ = 1.0f;
    if (targetUiAlpha < 0.5f && immersiveUiAlpha_ < 0.005f) immersiveUiAlpha_ = 0.0f;
    const float uiAlpha = immersiveUiAlpha_;
    const bool uiInteractive = uiAlpha > 0.5f;

    // 布局：左侧原位与空闲居中位置。左侧播放器常驻，空闲时缓慢移到窗口中央，交互时回到左侧。
    const float leftXBase = px(64);
    const float coverSize = px(320);
    const float coverYBase = slideOffset + px(112);
    const float blockHeight = coverSize + px(24 + 112 + 72 + 74 + 16);
    const float idleLeftX = (width - coverSize) * 0.5f;
    const float idleCoverY = slideOffset + (height - blockHeight) * 0.5f;
    // 居中布局下播放器整体（含标题溢出与模式按钮）的悬停/交互区域，外扩一圈避免边缘抖动
    const bool pointerInCenterZone =
        io.MousePos.x >= idleLeftX - px(34) && io.MousePos.x <= idleLeftX + coverSize + px(96) &&
        io.MousePos.y >= idleCoverY - px(18) && io.MousePos.y <= idleCoverY + blockHeight + px(14);
    float centerTarget = 0.0f;
    if (immersiveKeepRight_ || immersiveNoCenter_) {
        // 保留右侧卡片或选择“空闲时不居中”时，播放器都留在左侧原位
        immersiveCenterDocked_ = false;
        immersiveCenterDockTimer_ = 0.0f;
    } else if (!wantUi) {
        // 先让顶部栏/右侧舞台渐隐，再开始缓慢居中
        immersiveCenterDocked_ = true;
        immersiveCenterDockTimer_ = 0.0f;
        centerTarget = uiAlpha < 0.25f ? 1.0f : 0.0f;
    } else {
        if (immersiveCenterDocked_) {
            if (pointerInCenterZone || ImGui::IsAnyItemActive()) {
                immersiveCenterDockTimer_ = 0.0f;
            } else {
                // 0.2 秒宽限：鼠标从旁边移向居中播放器时不会立刻把它拉回左侧
                immersiveCenterDockTimer_ += delta;
                if (immersiveCenterDockTimer_ > 0.20f) {
                    immersiveCenterDocked_ = false;
                    immersiveCenterDockTimer_ = 0.0f;
                }
            }
        }
        centerTarget = immersiveCenterDocked_ ? 1.0f : 0.0f;
    }
    {
        const float centerSpeed = centerTarget > immersiveCenterAnim_ ? (1.0f / 0.65f) : (1.0f / 0.45f);
        const float centerStep = delta * centerSpeed;
        if (immersiveCenterAnim_ < centerTarget) {
            immersiveCenterAnim_ = std::min(centerTarget, immersiveCenterAnim_ + centerStep);
        } else if (immersiveCenterAnim_ > centerTarget) {
            immersiveCenterAnim_ = std::max(centerTarget, immersiveCenterAnim_ - centerStep);
        }
    }
    const float centerK = immersiveCenterAnim_;
    const float centerBlend = centerK * centerK * (3.0f - 2.0f * centerK);
    const float leftX = leftXBase + (idleLeftX - leftXBase) * centerBlend;
    const float coverY = coverYBase + (idleCoverY - coverYBase) * centerBlend;
    const ImVec2 coverCenter(leftX + coverSize * 0.5f, coverY + coverSize * 0.5f);
    // 右侧舞台：默认随空闲渐隐；开启“保留右侧卡片”后常驻；播放器居中/回位时为播放器让位，避免重叠
    const float stageAlpha = (immersiveKeepRight_ ? 1.0f : uiAlpha) * (1.0f - centerBlend);
    const bool stageInteractive = uiAlpha > 0.5f && centerBlend < 0.35f;
    // 顶部栏/提示随空闲渐隐；左侧播放器常驻；右侧舞台按保留选项与居中状态淡入淡出
    auto fade = [anim, uiAlpha](ImU32 color) { return fadeImColor(color, anim * uiAlpha); };
    auto fadePlayer = [anim](ImU32 color) { return fadeImColor(color, anim); };
    auto fadeStage = [anim, stageAlpha](ImU32 color) { return fadeImColor(color, anim * stageAlpha); };

    ImDrawList* draw = ImGui::GetWindowDrawList();
    (void)fadeImColor;

    std::string coverUrl;
    std::string coverPath;
    const StoredSong* npSong = findSong(playingSongId_);
    fillSingleCover(npSong, store_.playlists(), &coverUrl, &coverPath);
    const std::string currentTitle = playingTitle_.empty() ? "还没有在播放" : playingTitle_;
    const std::string currentArtist = playingArtist_.empty() ? "未知UP主" : playingArtist_;
    const Ui::ColorPalette palette =
        Ui::PaletteForCover(coverUrl, coverPath, currentTitle + "|" + currentArtist);
    const ImU32 accentRaw = IM_COL32(palette.a[0], palette.a[1], palette.a[2], 255);
    const ImU32 accentPlayer = fadePlayer(accentRaw);
    const ImU32 accentStage = fadeStage(accentRaw);
    const bool hasCurrent = playingSongId_ >= 0 && npSong != nullptr;
    const bool localQuality = localAudioActive_ && !currentIsOnline_;
    const bool showQuality = currentIsOnline_ || localAudioActive_;
    const int shownQualityId = lastStreamQualityId_ > 0 ? lastStreamQualityId_ : qualityId_;
    // 本地音质的真实参数（来自 AudioFileInfo 解析结果，不显示演示数据）
    std::string localCodec;
    std::string localParams;
    std::string localExtra;
    if (localQuality && !localAudioTooltip_.empty()) {
        std::string tip = localAudioTooltip_;
        const size_t colon = tip.find("：");
        if (colon != std::string::npos) tip = tip.substr(colon + 3);
        std::vector<std::string> parts;
        size_t begin = 0;
        const std::string sep = " · ";
        while (begin <= tip.size()) {
            const size_t pos = tip.find(sep, begin);
            if (pos == std::string::npos) {
                parts.push_back(tip.substr(begin));
                break;
            }
            parts.push_back(tip.substr(begin, pos - begin));
            begin = pos + sep.size();
        }
        if (!parts.empty()) localCodec = parts[0];
        if (parts.size() > 1) localParams = parts[1];
        if (parts.size() > 2) localParams += " · " + parts[2];
        if (parts.size() > 3) {
            localExtra = parts[3];
            if (parts.size() > 4) localExtra += " · " + parts[4];
        }
    }
    const StoredPlaylist* npPlaylist = nullptr;
    if (npSong != nullptr) {
        for (const StoredPlaylist& pl : store_.playlists()) {
            if (pl.id == npSong->playlistId) {
                npPlaylist = &pl;
                break;
            }
        }
    }
    const std::string npPlaylistName = npPlaylist != nullptr ? npPlaylist->title : std::string("—");
    const std::vector<const StoredSong*> npQueue = currentSongs();
    auto formatMs = [](double ms) {
        if (ms <= 0.0) return std::string("--:--");
        const int64_t total = (int64_t)(ms / 1000.0);
        char buffer[32];
        std::snprintf(buffer, sizeof(buffer), "%lld:%02lld", (long long)(total / 60),
                      (long long)(total % 60));
        return std::string(buffer);
    };
    // 按比例缩放字号并做省略号截断（TextEllipsis 使用字体原生字号，不适合缩放的沉浸页）
    // centerX/centerBlend>0 时：文字以 centerX 为中心水平居中，centerBlend 用于从左对齐平移到居中。
    auto ellipsis = [&](const std::string& text, float maxWidth, ImFont* font, float fontSize,
                        ImU32 color, ImVec2 pos, float centerX = 0.0f, float centerBlend = 0.0f) {
        std::string out = text;
        float textWidth = Ui::MeasureRichText(font, fontSize, out);
        if (textWidth > maxWidth) {
            while (!out.empty() && Ui::MeasureRichText(font, fontSize, out + "…") > maxWidth) {
                size_t cut = out.size() - 1;
                while (cut > 0 && ((unsigned char)out[cut] & 0xC0) == 0x80) --cut;
                out.erase(cut);
            }
            out += "…";
            textWidth = Ui::MeasureRichText(font, fontSize, out);
        }
        if (!out.empty()) {
            const float drawX = pos.x + (centerX - textWidth * 0.5f - pos.x) * centerBlend;
            Ui::DrawRichText(font, fontSize, ImVec2(drawX, pos.y), color, out);
        }
    };

    // ---------------- 背景：封面取色 / 桌面壁纸 / 本地图片 ----------------
    drawBackgroundLayer(draw, 0.0f, slideOffset, width, height, anim, true);

    // ---------------- 本地控件（前景 drawlist 版本）----------------
    auto roundButton = [&](const char* id, uint32_t icon, float x, float y, float size,
                           float iconSize, bool active, ImU32 background,
                           float alphaScale = 1.0f, bool interactive = true) -> bool {
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::SetNextItemAllowOverlap();
        ImGui::PushID(id);
        const bool rawClicked = ImGui::InvisibleButton("##btn", ImVec2(size, size));
        const bool hovered = interactive && ImGui::IsItemHovered();
        ImGui::PopID();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const ImVec2 center(x + size * 0.5f, y + size * 0.5f);
        ImU32 bgColor = background;
        if (hovered) {
            bgColor = background == IM_COL32(0, 0, 0, 0) ? IM_COL32(255, 255, 255, 0x24)
                                                         : IM_COL32(255, 255, 255, 0x46);
        }
        if (bgColor != IM_COL32(0, 0, 0, 0))
            draw->AddCircleFilled(center, size * 0.5f, fadeImColor(bgColor, anim * alphaScale), 32);
        const std::string glyph = Icons::Utf8(icon);
        draw->AddText(Ui::GetFonts().body, iconSize,
                      ImVec2(center.x - iconSize * 0.5f, center.y - iconSize * 0.325f),
                      fadeImColor(hovered || active ? IM_COL32(255, 255, 255, 255)
                                                    : IM_COL32(255, 255, 255, 230),
                                  anim * alphaScale),
                      glyph.c_str());
        return interactive && rawClicked;
    };
    auto playButton = [&](const char* id, float centerX, float centerY, float size) -> bool {
        ImGui::SetCursorScreenPos(ImVec2(centerX - size * 0.5f, centerY - size * 0.5f));
        ImGui::SetNextItemAllowOverlap();
        ImGui::PushID(id);
        const bool rawClicked = ImGui::InvisibleButton("##play", ImVec2(size, size));
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        draw->AddCircleFilled(ImVec2(centerX, centerY), size * 0.5f,
                              fadePlayer(IM_COL32(255, 255, 255, hovered ? 255 : 240)), 48);
        const ImU32 ink = fadePlayer(IM_COL32(0x14, 0x14, 0x1C, 255));
        if (playing_) {
            const float barWidth = size * 0.095f;
            const float barHeight = size * 0.31f;
            const float gap = size * 0.052f;
            draw->AddRectFilled(ImVec2(centerX - gap - barWidth, centerY - barHeight * 0.5f),
                                ImVec2(centerX - gap, centerY + barHeight * 0.5f), ink, 1.0f);
            draw->AddRectFilled(ImVec2(centerX + gap, centerY - barHeight * 0.5f),
                                ImVec2(centerX + gap + barWidth, centerY + barHeight * 0.5f), ink,
                                1.0f);
        } else {
            const float half = size * 0.155f;
            const ImVec2 a(centerX - half * 0.6f + size * 0.025f, centerY - half);
            const ImVec2 b(centerX - half * 0.6f + size * 0.025f, centerY + half);
            const ImVec2 c(centerX + half * 0.85f, centerY);
            draw->AddTriangleFilled(a, b, c, ink);
        }
        return rawClicked;
    };
    auto coverImage = [&](const std::string& seed, float x, float y, float size, float radius) {
        (void)seed;
        const ImTextureID texture = Ui::CoverTextureFor(coverUrl, coverPath);
        if (texture == 0) {
            draw->AddRectFilled(ImVec2(x, y), ImVec2(x + size, y + size),
                                fadePlayer(IM_COL32(0x33, 0x33, 0x3D, 235)), radius);
            const std::string glyph = Icons::Utf8(Icons::MusicNote);
            const float textSize = size * 0.30f;
            const float textWidth = Ui::MeasureText(Ui::GetFonts().xl, textSize, glyph);
            draw->AddText(Ui::GetFonts().xl, textSize,
                          ImVec2(x + (size - textWidth) * 0.5f, y + size * 0.5f - textSize * 0.4f),
                          fadePlayer(IM_COL32(255, 255, 255, 235)), glyph.c_str());
            return;
        }
        int texW = 0;
        int texH = 0;
        Ui::CoverTextureSize(texture, &texW, &texH);
        ImVec2 uv0(0, 0);
        ImVec2 uv1(1, 1);
        if (texW > 0 && texH > 0) {
            if (texW > texH) {
                const float visible = (float)texH / (float)texW;
                uv0.x = (1.0f - visible) * 0.5f;
                uv1.x = uv0.x + visible;
            } else if (texH > texW) {
                const float visible = (float)texW / (float)texH;
                uv0.y = (1.0f - visible) * 0.5f;
                uv1.y = uv0.y + visible;
            }
        }
        draw->AddImageRounded(texture, ImVec2(x, y), ImVec2(x + size, y + size), uv0, uv1,
                              fadePlayer(IM_COL32(255, 255, 255, 255)), radius);
    };
    // 返回 true 表示松手（finished），changed 通过引用返回
    auto slider = [&](const char* id, float x, float y, float width, float* value,
                      float barHeight, bool* changed) -> bool {
        ImGui::SetCursorScreenPos(ImVec2(x, y));
        ImGui::SetNextItemAllowOverlap();
        ImGui::PushID(id);
        ImGui::InvisibleButton("##slider", ImVec2(width, px(14)));
        const bool active = ImGui::IsItemActive();
        const bool deactivated = ImGui::IsItemDeactivated();
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();
        if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (active) {
            const float mouseX = io.MousePos.x;
            float ratio = (mouseX - x) / width;
            ratio = ratio < 0.0f ? 0.0f : (ratio > 1.0f ? 1.0f : ratio);
            if (ratio != *value) {
                *value = ratio;
                *changed = true;
            }
        }
        const float centerY = y + px(14) * 0.5f;
        const float barH = hovered || active ? barHeight * 1.6f : barHeight;
        draw->AddRectFilled(ImVec2(x, centerY - barH * 0.5f), ImVec2(x + width, centerY + barH * 0.5f),
                            fadePlayer(IM_COL32(255, 255, 255, 0x3C)), barH * 0.5f);
        const float played = x + width * (*value);
        if (played > x) {
            draw->AddRectFilled(ImVec2(x, centerY - barH * 0.5f), ImVec2(played, centerY + barH * 0.5f),
                                accentPlayer, barH * 0.5f);
        }
        if (hovered || active) {
            draw->AddCircleFilled(ImVec2(played, centerY), px(5.5f),
                                  fadePlayer(IM_COL32(255, 255, 255, 255)), 20);
        }
        return deactivated;
    };

    // ---------------- 顶部栏 ----------------
    const float topBarY = slideOffset + px(22);
    const float pillH = px(36);
    static const char* kTabLabels[3] = {"正在播放", "待播清单", "歌曲信息"};
    float tabX = px(28);
    for (int i = 0; i < 3; ++i) {
        const float fs = px(15);
        const float tw = Ui::MeasureText(Ui::GetFonts().body, fs, kTabLabels[i]) + px(32);
        ImGui::SetCursorScreenPos(ImVec2(tabX, topBarY));
        ImGui::SetNextItemAllowOverlap();
        ImGui::PushID(i + 700);
        const bool rawClicked = ImGui::InvisibleButton("##np_tab", ImVec2(tw, pillH));
        const bool hovered = uiInteractive && ImGui::IsItemHovered();
        ImGui::PopID();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const bool active = immersiveTab_ == i;
        const ImU32 pillBg = active ? (hovered ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 255, 255, 236))
                                    : (hovered ? IM_COL32(255, 255, 255, 56) : IM_COL32(255, 255, 255, 28));
        draw->AddRectFilled(ImVec2(tabX, topBarY), ImVec2(tabX + tw, topBarY + pillH), fade(pillBg),
                            pillH * 0.5f);
        draw->AddText(Ui::GetFonts().body, fs,
                      ImVec2(tabX + px(16), topBarY + (pillH - fs) * 0.5f),
                      active ? fade(IM_COL32(0x16, 0x16, 0x1E, 255))
                             : fade(hovered ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 255, 255, 220)),
                      kTabLabels[i]);
        if (uiInteractive && rawClicked) immersiveTab_ = i;
        tabX += tw + px(8);
    }
    // 居中：收起
    const float collapseSize = px(42);
    if (roundButton("np_collapse", Icons::ExpandMore, width * 0.5f - collapseSize * 0.5f,
                    topBarY - px(3), collapseSize, px(24), false, IM_COL32(255, 255, 255, 28),
                    uiAlpha, uiInteractive)) {
        closeImmersive();
    }
    // 右侧：关闭 / 全屏 / 输出设备 / 沉浸设置 / 背景
    const uint64_t uiTick = GetTickCount64();
    const float btnSize = px(40);
    const float btnY = topBarY - px(2);
    const float rightEdge = width - px(28);
    float rightX = rightEdge - btnSize;
    if (roundButton("np_close", Icons::Close, rightX, btnY, btnSize, px(22), false,
                    IM_COL32(255, 255, 255, 28), uiAlpha, uiInteractive)) {
        closeImmersive();
    }
    rightX -= btnSize + px(8);
    if (roundButton("np_fullscreen", immersiveFullscreen_ ? Icons::FullscreenExit : Icons::Fullscreen,
                    rightX, btnY, btnSize, px(22), immersiveFullscreen_, IM_COL32(255, 255, 255, 28),
                    uiAlpha, uiInteractive)) {
        toggleImmersiveFullscreen();
    }
    rightX -= btnSize + px(8);
    if (roundButton("np_device", Icons::Headset, rightX, btnY, btnSize, px(22), false,
                    IM_COL32(255, 255, 255, 28), uiAlpha, uiInteractive)) {
        refreshOutputDevices();
        immersiveDeviceDialogRequested_ = true;
    }
    rightX -= btnSize + px(8);
    const float settingsBtnX = rightX;
    if (roundButton("np_settings", Icons::Settings, settingsBtnX, btnY, btnSize, px(20), false,
                    IM_COL32(255, 255, 255, 28), uiAlpha, uiInteractive)) {
        immersiveSettingsRequested_ = true;
        immersiveLastActivityTick_ = GetTickCount64();
        AppLog::info("App", "沉浸设置：点击齿轮");
    }
    rightX -= btnSize + px(10);
    const std::string bgLabel = "背景 · " + backgroundModeDisplayName(backgroundMode_);
    const float bgFont = px(14);
    const float bgW = Ui::MeasureText(Ui::GetFonts().small, bgFont, bgLabel) + px(32);
    const float bgX = rightX - bgW;
    const float bgToggleY = btnY;
    ImGui::SetCursorScreenPos(ImVec2(bgX, bgToggleY));
    ImGui::SetNextItemAllowOverlap();
    ImGui::PushID("np_bg_toggle");
    const bool bgClickedRaw = ImGui::InvisibleButton("##pill", ImVec2(bgW, btnSize));
    const bool bgHovered = uiInteractive && ImGui::IsItemHovered();
    ImGui::PopID();
    if (bgHovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    draw->AddRectFilled(ImVec2(bgX, bgToggleY), ImVec2(bgX + bgW, bgToggleY + btnSize),
                        fade(backgroundPanelOpen_ ? IM_COL32(255, 255, 255, 78)
                                                  : (bgHovered ? IM_COL32(255, 255, 255, 56)
                                                               : IM_COL32(255, 255, 255, 28))),
                        btnSize * 0.5f);
    draw->AddText(Ui::GetFonts().small, bgFont,
                  ImVec2(bgX + px(16), bgToggleY + (btnSize - bgFont) * 0.5f),
                  fade(IM_COL32(255, 255, 255, 236)), bgLabel.c_str());
    if (uiInteractive && bgClickedRaw) openBackgroundPanel();


    // ---------------- 左侧：封面 / 标题 / 音质胶囊 / 进度 / 控制 / 音量 ----------------
    coverImage(currentTitle, leftX, coverY, coverSize, px(24));
    draw->AddRect(ImVec2(leftX, coverY), ImVec2(leftX + coverSize, coverY + coverSize),
                  fadePlayer(IM_COL32(255, 255, 255, 36)), px(24), 0, px(1));
    const float textY = coverY + coverSize + px(24);
    // 无论封面在左侧还是居中布局，标题都以封面水平中心为轴居中显示；
    // 居中布局（封面在页面中央）可用更宽的上限，左侧布局沿用原有宽度避免挤压右侧舞台。
    const float titleMaxLeft = coverSize + px(96);
    const float titleMaxCenter = std::min(width - px(96), px(560));
    const float titleMaxW = titleMaxLeft + (titleMaxCenter - titleMaxLeft) * centerBlend;
    ImFont* const titleFont = Ui::GetFonts().xl;
    const float titleFontSize = px(28);
    const float titleFullW = Ui::MeasureRichText(titleFont, titleFontSize, currentTitle);
    const bool titleNeedsScroll = titleMarqueeEnabled_ && titleFullW > titleMaxW + 0.5f;
    if (titleNeedsScroll) {
        // 长标题：以封面中心为视口，开头停顿后始终向左循环滚动（不回滚）：
        // 标题整体向左移出后，间距 gap 之后从右侧无缝接上同一标题（周期 = 全宽 + gap）。
        const uint64_t nowTick = GetTickCount64();
        if (!titleMarqueeWasScrolling_ || titleMarqueeTitle_ != currentTitle || titleMarqueeStartTick_ == 0) {
            titleMarqueeTitle_ = currentTitle;
            titleMarqueeStartTick_ = nowTick;
            titleMarqueeWasScrolling_ = true;
        }
        const float gap = px(72.0f);
        const float speed = std::max(20.0f, px(52.0f));
        const double holdStartMs = 1200.0;
        const double cycleDist = (double)titleFullW + (double)gap;
        const double elapsedMs = (double)(nowTick - titleMarqueeStartTick_);
        const double scrollMs = elapsedMs > holdStartMs ? elapsedMs - holdStartMs : 0.0;
        const float offset = (float)std::fmod(scrollMs * (double)speed / 1000.0, cycleDist);
        const float viewportLeft = coverCenter.x - titleMaxW * 0.5f;
        const ImVec2 clipMin(viewportLeft, textY - px(4.0f));
        const ImVec2 clipMax(viewportLeft + titleMaxW, textY + titleFontSize + px(8.0f));
        draw->PushClipRect(clipMin, clipMax, true);
        const ImU32 titleColor = fadePlayer(IM_COL32(255, 255, 255, 255));
        Ui::DrawRichText(titleFont, titleFontSize, ImVec2(viewportLeft - offset, textY),
                         titleColor, currentTitle);
        Ui::DrawRichText(titleFont, titleFontSize,
                         ImVec2(viewportLeft - offset + titleFullW + gap, textY),
                         titleColor, currentTitle);
        draw->PopClipRect();
    } else {
        titleMarqueeWasScrolling_ = false;
        titleMarqueeTitle_.clear();
        titleMarqueeStartTick_ = 0;
        ellipsis(currentTitle, titleMaxW, titleFont, titleFontSize,
                 fadePlayer(IM_COL32(255, 255, 255, 255)), ImVec2(leftX, textY),
                 coverCenter.x, 1.0f);
    }
    const float artistY = textY + px(40);
    ellipsis(currentArtist, coverSize + px(96), Ui::GetFonts().body, px(16),
             fadePlayer(IM_COL32(255, 255, 255, 0xB8)), ImVec2(leftX, artistY));
    const float pillY = textY + px(70);
    if (showQuality) {
        const std::string qText = localQuality ? localAudioLabel_ : qualityNameForId(shownQualityId);
        if (!qText.empty()) {
            const float qFont = px(13);
            const float qW = Ui::MeasureText(Ui::GetFonts().small, qFont, qText) + px(26);
            const float qH = px(28);
            draw->AddRectFilled(ImVec2(leftX, pillY), ImVec2(leftX + qW, pillY + qH),
                                fadePlayer(IM_COL32(255, 255, 255, 32)), qH * 0.5f);
            draw->AddRect(ImVec2(leftX, pillY), ImVec2(leftX + qW, pillY + qH),
                          fadePlayer(IM_COL32(255, 255, 255, 52)), qH * 0.5f, 0, px(1));
            draw->AddText(Ui::GetFonts().small, qFont,
                          ImVec2(leftX + px(13), pillY + (qH - qFont) * 0.5f),
                          fadePlayer(IM_COL32(255, 255, 255, 240)), qText.c_str());
        }
    }
    // 进度
    const float progressY = textY + px(112);
    static bool npSeeking = false;
    static float npSeekDraft = 0.0f;
    const float ratio = durationMs_ > 0.0 ? (float)(positionMs_ / durationMs_) : 0.0f;
    float progressValue = npSeeking ? npSeekDraft : (ratio < 0.0f ? 0.0f : (ratio > 1.0f ? 1.0f : ratio));
    bool seekChanged = false;
    const bool seekFinished = slider("##np_seek", leftX, progressY, coverSize, &progressValue, px(4), &seekChanged);
    if (seekChanged) {
        npSeeking = true;
        npSeekDraft = progressValue;
    }
    if (seekFinished) {
        npSeeking = false;
        if (durationMs_ > 0.0) {
            const double target = (double)progressValue * durationMs_;
            const int seekResult = engine_.seekMs((int64_t)target);
            AppLog::info("App", "seek（正在播放页）-> " + std::to_string((int)target) +
                                    " ms rc=" + std::to_string(seekResult));
            if (seekResult >= 0) requestSeekPreview(target);
        }
    }
    const double shownPosition = npSeeking ? (double)npSeekDraft * durationMs_ : positionMs_;
    const float timeY = progressY + px(18);
    const std::string posText = formatMs(shownPosition);
    const std::string durText = formatMs(durationMs_);
    draw->AddText(Ui::GetFonts().small, px(13), ImVec2(leftX, timeY),
                  fadePlayer(IM_COL32(255, 255, 255, 0xC8)), posText.c_str());
    draw->AddText(Ui::GetFonts().small, px(13),
                  ImVec2(leftX + coverSize - Ui::MeasureText(Ui::GetFonts().small, px(13), durText), timeY),
                  fadePlayer(IM_COL32(255, 255, 255, 0x96)), durText.c_str());

    // 播放控制
    const float controlsCenterY = progressY + px(72);
    const float playSize = px(58);
    uint32_t modeIcon = Icons::PlaylistPlay;
    if (mode_ == 1) modeIcon = Icons::Repeat;
    else if (mode_ == 2) modeIcon = Icons::RepeatOne;
    else if (mode_ == 3) modeIcon = Icons::Shuffle;
    if (roundButton("np_mode", modeIcon, coverCenter.x - px(166) - px(20), controlsCenterY - px(20),
                    px(40), px(20), false, IM_COL32(0, 0, 0, 0))) {
        setPlayMode((mode_ + 1) % 4);
        immersiveModeTip_ = "播放模式：" + formatModeName(mode_);
        immersiveModeTipUntil_ = GetTickCount64() + 1600;
    }
    if (roundButton("np_prev", Icons::SkipPrevious, coverCenter.x - px(104) - px(24),
                    controlsCenterY - px(24), px(48), px(26), false, IM_COL32(0, 0, 0, 0))) {
        playPrevious();
    }
    if (playButton("np_play", coverCenter.x, controlsCenterY, playSize)) togglePlayback();
    if (roundButton("np_next", Icons::SkipNext, coverCenter.x + px(104) - px(24),
                    controlsCenterY - px(24), px(48), px(26), false, IM_COL32(0, 0, 0, 0))) {
        playNext();
    }
    if (!immersiveModeTip_.empty() && uiTick < immersiveModeTipUntil_) {
        const float tipFont = px(13);
        const float tipW = Ui::MeasureText(Ui::GetFonts().small, tipFont, immersiveModeTip_);
        draw->AddText(Ui::GetFonts().small, tipFont,
                      ImVec2(coverCenter.x - tipW * 0.5f, controlsCenterY + px(42)),
                      fadePlayer(IM_COL32(255, 255, 255, 0xB4)), immersiveModeTip_.c_str());
    }

    // 音量
    const float volumeY = controlsCenterY + px(74);
    const uint32_t volumeIcon = volume_ <= 0 ? Icons::VolumeOff
                                           : (volume_ < 50 ? Icons::VolumeDown : Icons::VolumeUp);
    const float volumeIconSize = px(20);
    // 喇叭字形视觉中心对准音量条中心线（与滑条同高）
    draw->AddText(Ui::GetFonts().body, volumeIconSize,
                  ImVec2(leftX + px(8), volumeY - volumeIconSize * 0.325f),
                  fadePlayer(IM_COL32(255, 255, 255, 0xCC)), Icons::Utf8(volumeIcon).c_str());
    // 滚轮音量：鼠标位于喇叭/音量条区域时生效（界面隐藏时滚轮先唤醒界面，也允许直接调音量）
    const bool volumeZone = io.MousePos.x >= leftX && io.MousePos.x <= leftX + coverSize &&
                            io.MousePos.y >= volumeY - px(18) && io.MousePos.y <= volumeY + px(18) &&
                            !backgroundPanelOpen_ && !wePickerOpen_ &&
                            !ImGui::IsPopupOpen("正在播放 · 输出设备") &&
                            !ImGui::IsPopupOpen("沉浸设置");
    if (volumeZone && io.MouseWheel != 0.0f) {
        const int direction = io.MouseWheel > 0.0f ? 1 : -1;
        const int steps = std::max(1, (int)std::lround(std::fabs(io.MouseWheel) * 2.0f));
        const int newVolume = std::clamp(volume_ + direction * steps, 0, 100);
        if (newVolume != volume_) {
            volume_ = newVolume;
            engine_.setVolume(volume_);
            bili_.setSetting("desktop.volume", std::to_string(volume_));
        }
        immersiveLastActivityTick_ = GetTickCount64();
    }
    float volumeValue = std::clamp(volume_ / 100.0f, 0.0f, 1.0f);
    bool volumeChanged = false;
    const bool volumeFinished =
        slider("##np_volume", leftX + px(36), volumeY - px(7), coverSize - px(84), &volumeValue,
               px(4), &volumeChanged);
    if (volumeChanged || volumeFinished) {
        const int newVolume =
            std::max(0, std::min(100, (int)std::lround(volumeValue * 100.0f)));
        if (newVolume != volume_) {
            volume_ = newVolume;
            engine_.setVolume(volume_);
        }
        if (volumeFinished) bili_.setSetting("desktop.volume", std::to_string(volume_));
    }
    const std::string volumeText = std::to_string(volume_) + "%";
    const float volFont = px(13);
    draw->AddText(Ui::GetFonts().small, volFont,
                  ImVec2(leftX + coverSize - Ui::MeasureText(Ui::GetFonts().small, volFont, volumeText),
                         volumeY - volFont * 0.5f),
                  fadePlayer(IM_COL32(255, 255, 255, 0xB4)), volumeText.c_str());

    draw->AddText(Ui::GetFonts().small, px(12), ImVec2(leftX, slideOffset + height - px(36)),
                  fade(IM_COL32(255, 255, 255, 0x8C)), "按 Esc 收起 · F11 全屏 · 空格 播放/暂停");

    // ---------------- 右侧舞台 ----------------
    // 舞台整体随 stageAlpha 淡出；播放器居中时跳过绘制，避免隐藏的列表子窗口抢占点击/滚轮
    if (stageAlpha > 0.001f) {
    const float stageX = width * 0.50f + px(40);
    const float stageRight = width - px(64);
    const float stageW = stageRight - stageX;
    const float stageTop = slideOffset + px(104);
    const float stageBottom = slideOffset + height - px(56);
    auto stageHeader = [&](const std::string& leftText, const std::string& rightText) {
        const float lf = px(15);
        draw->AddText(Ui::GetFonts().body, lf, ImVec2(stageX, stageTop),
                      fadeStage(IM_COL32(255, 255, 255, 0xE6)), leftText.c_str());
        const float rf = px(13);
        const float rw = Ui::MeasureText(Ui::GetFonts().small, rf, rightText);
        draw->AddText(Ui::GetFonts().small, rf, ImVec2(stageRight - rw, stageTop + px(1)),
                      fadeStage(IM_COL32(255, 255, 255, 0x9A)), rightText.c_str());
    };

    if (immersiveTab_ == 0) {
        // ----- 正在播放：真实频谱 + 真实音质/来源/歌单/播放模式 -----
        const std::string rightInfo = showQuality
            ? (localQuality ? "本地 · " + localAudioLabel_
                            : "在线 · " + qualityNameForId(shownQualityId))
            : std::string("未在播放");
        stageHeader("正在播放", rightInfo);
        const float panelY = stageTop + px(32);
        const float panelH = px(248);
        const ImVec2 pMin(stageX, panelY);
        const ImVec2 pMax(stageX + stageW, panelY + panelH);
        draw->AddRectFilled(pMin, pMax, fadeStage(IM_COL32(255, 255, 255, 14)), px(20));
        draw->AddRect(pMin, pMax, fadeStage(IM_COL32(255, 255, 255, 28)), px(20));
        draw->AddText(Ui::GetFonts().small, px(13), ImVec2(stageX + px(20), panelY + px(16)),
                      fadeStage(IM_COL32(255, 255, 255, 0xAA)), "实时频谱");
        const std::string specState = playing_ ? "WASAPI 回环 · 采集中" : "已暂停 · 等待音频";
        const float stateFont = px(12);
        draw->AddText(Ui::GetFonts().small, stateFont,
                      ImVec2(stageX + stageW - px(20) -
                                 Ui::MeasureText(Ui::GetFonts().small, stateFont, specState),
                             panelY + px(17)),
                      fadeStage(IM_COL32(255, 255, 255, 0x8C)), specState.c_str());
        if (immersiveShowWave_) {
            static float waveLevel = 0.0f;
            const float targetLevel = playing_ ? 1.0f : 0.0f;
            const float levelStep = std::min(1.0f, delta / 0.35f);
            waveLevel += (targetLevel - waveLevel) * levelStep;
            const std::array<float, media::AudioSpectrum::kBands> spectrum =
                media::AudioSpectrum::bands();
            const int bars = 48;
            const int bandCount = media::AudioSpectrum::kBands;
            const float innerPad = px(22);
            const float areaX = stageX + innerPad;
            const float areaW = stageW - innerPad * 2;
            const float gap = px(3);
            const float barW = (areaW - gap * (float)(bars - 1)) / (float)bars;
            const float baseY = panelY + panelH - px(26);
            const float maxH = panelH - px(68);
            const ImU32 barA = fadeStage(IM_COL32(palette.a[0], palette.a[1], palette.a[2], 255));
            const ImU32 barB = fadeStage(IM_COL32(palette.b[0], palette.b[1], palette.b[2], 255));
            draw->AddLine(ImVec2(stageX + px(20), baseY), ImVec2(stageX + stageW - px(20), baseY),
                          fadeStage(IM_COL32(255, 255, 255, 26)), px(1));
            for (int i = 0; i < bars; ++i) {
                const float srcPos = (float)i / (float)(bars - 1) * (float)(bandCount - 1);
                const int i0 = std::max(0, std::min(bandCount - 1, (int)srcPos));
                const int i1 = std::min(bandCount - 1, i0 + 1);
                const float frac = srcPos - (float)i0;
                float energy = std::clamp(spectrum[(size_t)i0] * (1.0f - frac) +
                                               spectrum[(size_t)i1] * frac,
                                           0.0f, 1.0f);
                energy = std::pow(energy, 0.75f);
                const float amplitude = 0.04f + 0.96f * energy * waveLevel;
                const float barH = std::max(px(3), maxH * amplitude);
                const float bx = areaX + i * (barW + gap);
                draw->AddRectFilled(ImVec2(bx, baseY - barH), ImVec2(bx + barW, baseY),
                                    fadeImColor(barB, 0.72f), barW * 0.5f);
                draw->AddRectFilled(ImVec2(bx, baseY - barH), ImVec2(bx + barW, baseY - barH * 0.42f),
                                    barA, barW * 0.5f);
            }
        } else {
            draw->AddText(Ui::GetFonts().body, px(16),
                          ImVec2(stageX + px(24), panelY + panelH * 0.5f - px(8)),
                          fadeStage(IM_COL32(255, 255, 255, 0x99)), "频谱已隐藏（可在「背景」菜单重新显示）");
        }
        // 信息卡片
        const float cardsTop = panelY + panelH + px(18);
        const float cardGap = px(14);
        const float cardW = (stageW - cardGap) * 0.5f;
        const float cardH = px(116);
        auto card = [&](int col, int row, const std::string& label, const std::string& value,
                        const std::string& sub) {
            const float cx = stageX + col * (cardW + cardGap);
            const float cy = cardsTop + row * (cardH + cardGap);
            draw->AddRectFilled(ImVec2(cx, cy), ImVec2(cx + cardW, cy + cardH),
                                fadeStage(IM_COL32(255, 255, 255, 16)), px(18));
            draw->AddRect(ImVec2(cx, cy), ImVec2(cx + cardW, cy + cardH),
                          fadeStage(IM_COL32(255, 255, 255, 28)), px(18));
            draw->AddText(Ui::GetFonts().small, px(12), ImVec2(cx + px(18), cy + px(14)),
                          fadeStage(IM_COL32(255, 255, 255, 0x96)), label.c_str());
            ellipsis(value, cardW - px(36), Ui::GetFonts().xl, px(22),
                     fadeStage(IM_COL32(255, 255, 255, 0xF4)), ImVec2(cx + px(18), cy + px(38)));
            if (!sub.empty()) {
                ellipsis(sub, cardW - px(36), Ui::GetFonts().small, px(12),
                         fadeStage(IM_COL32(255, 255, 255, 0x94)), ImVec2(cx + px(18), cy + px(76)));
            }
        };
        const std::string qualityValue =
            localQuality ? (localCodec.empty() ? std::string("本地文件") : localCodec)
                         : (showQuality ? qualityNameForId(shownQualityId) : std::string("—"));
        const std::string qualitySub =
            localQuality ? "本地文件" : (currentIsOnline_ ? "Bilibili 在线流" : std::string());
        card(0, 0, "音质", qualityValue, qualitySub);
        if (localQuality) {
            card(1, 0, "音频参数", localParams.empty() ? std::string("—") : localParams, localExtra);
        } else {
            card(1, 0, "来源", currentIsOnline_ ? std::string("Bilibili 在线") : std::string("—"),
                 curBvid_.empty() ? std::string() : "BV " + curBvid_);
        }
        std::string queueSub;
        if (!npQueue.empty()) {
            int qi = -1;
            for (int i = 0; i < (int)npQueue.size(); ++i) {
                if (npQueue[(size_t)i]->id == playingSongId_) { qi = i; break; }
            }
            queueSub = qi >= 0 ? ("第 " + std::to_string(qi + 1) + " / " + std::to_string(npQueue.size()) + " 首")
                               : ("共 " + std::to_string(npQueue.size()) + " 首");
        }
        card(0, 1, "当前歌单", npPlaylistName, queueSub);
        card(1, 1, "播放模式", formatModeName(mode_), "音量 " + std::to_string(volume_) + "%");
    } else if (immersiveTab_ == 1) {
        // ----- 待播清单 -----
        const std::string rightInfo = "《" + npPlaylistName + "》· 共 " + std::to_string(npQueue.size()) + " 首";
        stageHeader("待播清单", rightInfo);
        const float listY = stageTop + px(34);
        const float listW = stageW;
        const float listH = stageBottom - listY;
        ImGui::SetCursorScreenPos(ImVec2(stageX, listY));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_ScrollbarSize, px(6));
        if (ImGui::BeginChild("##np_queue", ImVec2(listW, listH), false, ImGuiWindowFlags_NoBackground)) {
            ImDrawList* ld = ImGui::GetWindowDrawList();
            const float rowH = px(52);
            const float rowW = listW - px(12);
            if (npQueue.empty()) {
                ld->AddText(Ui::GetFonts().body, px(15), ImVec2(stageX + px(4), listY + px(8)),
                            fadeStage(IM_COL32(255, 255, 255, 0x99)), "这个歌单还没有歌曲");
            }
            for (int i = 0; i < (int)npQueue.size(); ++i) {
                const StoredSong* song = npQueue[(size_t)i];
                ImGui::PushID(i);
                ImGui::SetNextItemAllowOverlap();
                const bool rawClicked = ImGui::InvisibleButton("##np_row", ImVec2(rowW, rowH));
                const bool hovered = stageInteractive && ImGui::IsItemHovered();
                ImGui::PopID();
                if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                const ImVec2 rp = ImGui::GetItemRectMin();
                const bool current = hasCurrent && song->id == playingSongId_;
                if (hovered || current) {
                    ld->AddRectFilled(rp, ImVec2(rp.x + rowW, rp.y + rowH - px(4)),
                                      current ? fadeStage(IM_COL32(palette.a[0], palette.a[1], palette.a[2], 58))
                                              : fadeStage(IM_COL32(255, 255, 255, 20)),
                                      px(12));
                }
                if (current) {
                    ld->AddText(Ui::GetFonts().body, px(17),
                                ImVec2(rp.x + px(11), rp.y + (rowH - px(4)) * 0.5f - px(17) * 0.5f - px(3)),
                                accentStage, Icons::Utf8(Icons::GraphicEq).c_str());
                } else {
                    const std::string num = std::to_string(i + 1);
                    const float nf = px(13);
                    ld->AddText(Ui::GetFonts().small, nf,
                                ImVec2(rp.x + px(16), rp.y + (rowH - nf) * 0.5f - px(2)),
                                fadeStage(IM_COL32(255, 255, 255, 0x80)), num.c_str());
                }
                const float textW = rowW - px(44) - px(80);
                ellipsis(song->title, textW, Ui::GetFonts().body, px(16),
                         fadeStage(current ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 255, 255, 236)),
                         ImVec2(rp.x + px(44), rp.y + px(5)));
                ellipsis(song->artist.empty() ? std::string("未知UP主") : song->artist, textW,
                         Ui::GetFonts().small, px(12), fadeStage(IM_COL32(255, 255, 255, 0x90)),
                         ImVec2(rp.x + px(44), rp.y + px(27)));
                const std::string durText = formatMs((double)song->durationMs);
                const float df = px(13);
                ld->AddText(Ui::GetFonts().small, df,
                            ImVec2(rp.x + rowW - px(10) - Ui::MeasureText(Ui::GetFonts().small, df, durText),
                                   rp.y + (rowH - df) * 0.5f - px(2)),
                            fadeStage(IM_COL32(255, 255, 255, 0x96)), durText.c_str());
                if (stageInteractive && rawClicked) playSongFromUser(song->id);
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar(3);
        ImGui::PopStyleColor();
    } else {
        // ----- 歌曲信息：全部来自真实元数据 -----
        const bool isLocalFile = npSong != nullptr && !npSong->localPath.empty();
        const std::string sourceText =
            !hasCurrent ? std::string("未在播放") : (isLocalFile ? "本地文件" : "Bilibili 在线");
        stageHeader("歌曲信息", sourceText);
        const float cardX = stageX;
        const float cardY = stageTop + px(32);
        const float cardW = stageW;
        const float maxCardH = stageBottom - cardY;
        struct InfoRow {
            std::string label;
            std::string value;
        };
        std::vector<InfoRow> rows;
        rows.push_back({"曲目", currentTitle});
        rows.push_back({"歌手 / UP 主", currentArtist});
        std::string durationText = formatMs(durationMs_);
        if (durationMs_ <= 0.0 && npSong != nullptr && npSong->durationMs > 0)
            durationText = formatMs((double)npSong->durationMs);
        rows.push_back({"时长", durationText});
        rows.push_back({"来源", !hasCurrent ? "—" : (isLocalFile ? "本地文件" : "Bilibili 在线")});
        std::string qualityText = "—";
        if (showQuality) qualityText = localQuality ? (localCodec.empty() ? localAudioLabel_ : localCodec)
                                                   : qualityNameForId(shownQualityId);
        rows.push_back({"当前音质", qualityText});
        std::string detailText = "—";
        if (localQuality) {
            detailText = localParams;
            if (!localExtra.empty()) detailText += (detailText.empty() ? "" : " · ") + localExtra;
        } else if (currentIsOnline_) {
            detailText = "在线音质档位 · " + qualityNameForId(shownQualityId);
        }
        rows.push_back({"音质详情", detailText});
        rows.push_back({"所属歌单", npPlaylistName});
        rows.push_back({"播放模式", formatModeName(mode_)});
        if (isLocalFile) rows.push_back({"本地文件", npSong->localPath});
        else if (!curBvid_.empty()) rows.push_back({"BV 号", curBvid_});
        const int rowCount = (int)rows.size();
        float rowH = px(54);
        if (px(24) + (float)rowCount * rowH > maxCardH)
            rowH = (maxCardH - px(24)) / (float)std::max(1, rowCount);
        const float cardH = px(24) + (float)rowCount * rowH;
        draw->AddRectFilled(ImVec2(cardX, cardY), ImVec2(cardX + cardW, cardY + cardH),
                            fadeStage(IM_COL32(255, 255, 255, 14)), px(20));
        draw->AddRect(ImVec2(cardX, cardY), ImVec2(cardX + cardW, cardY + cardH),
                      fadeStage(IM_COL32(255, 255, 255, 28)), px(20));
        const float labelX = cardX + px(22);
        const float valueX = cardX + px(150);
        const float valueW = cardW - px(150) - px(22);
        for (int i = 0; i < rowCount; ++i) {
            const float ry = cardY + px(12) + (float)i * rowH;
            if (i > 0) {
                draw->AddLine(ImVec2(cardX + px(20), ry), ImVec2(cardX + cardW - px(20), ry),
                              fadeStage(IM_COL32(255, 255, 255, 20)), px(1));
            }
            const float lf = px(13);
            draw->AddText(Ui::GetFonts().small, lf, ImVec2(labelX, ry + (rowH - lf) * 0.5f),
                          fadeStage(IM_COL32(255, 255, 255, 0x96)), rows[(size_t)i].label.c_str());
            const float vf = px(15);
            ellipsis(rows[(size_t)i].value, valueW, Ui::GetFonts().body, vf,
                     fadeStage(IM_COL32(255, 255, 255, 0xEC)), ImVec2(valueX, ry + (rowH - vf) * 0.5f));
        }
    }

    }

    // ---------------- 沉浸设置弹层（顶部齿轮） ----------------
    if (immersiveSettingsRequested_) {
        ImGui::OpenPopup("沉浸设置");
        immersiveSettingsRequested_ = false;
    }
    const float settingsPopupX = std::min(width - 146.0f, settingsBtnX + btnSize * 0.5f);
    ImGui::SetNextWindowPos(ImVec2(settingsPopupX, btnY + btnSize + px(8)), ImGuiCond_Always,
                            ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(280.0f, 0.0f), ImVec2(280.0f, 1000.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, Ui::Vec4(Ui::Colors::Text));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, Ui::Vec4(Ui::Colors::Text2));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, Ui::Vec4(Ui::Colors::Dialog));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.20f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Ui::Vec4(Ui::Colors::Hover));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleColor(ImGuiCol_CheckMark, Ui::Vec4(Ui::Colors::Brand));
    ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::Hover));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16.0f, 14.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 14.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f, 10.0f));
    const bool settingsPopupVisible = ImGui::BeginPopup("沉浸设置");
    if (settingsPopupVisible != immersiveSettingsPopupVisible_) {
        immersiveSettingsPopupVisible_ = settingsPopupVisible;
        if (settingsPopupVisible) {
            const ImVec2 ps = ImGui::GetWindowSize();
            AppLog::info("App", "沉浸设置：弹层已打开，尺寸 " + std::to_string((int)ps.x) + "x" +
                                     std::to_string((int)ps.y));
        } else {
            AppLog::info("App", "沉浸设置：弹层已关闭");
        }
    }
    if (settingsPopupVisible) {
        ImGui::PushFont(Ui::GetFonts().body);
        ImGui::TextUnformatted("沉浸设置");
        ImGui::PopFont();
        ImGui::PushFont(Ui::GetFonts().small);
        ImGui::TextDisabled("无操作 5 秒后");
        ImGui::PopFont();
        ImGui::Spacing();
        if (ImGui::Checkbox("保留右侧卡片", &immersiveKeepRight_)) {
            bili_.setSetting("ui.immersive_keep_right", immersiveKeepRight_ ? "1" : "0");
        }
        if (ImGui::Checkbox("空闲时不居中", &immersiveNoCenter_)) {
            bili_.setSetting("ui.immersive_no_center", immersiveNoCenter_ ? "1" : "0");
        }
        drawTitleMarqueeOption();
        ImGui::PushFont(Ui::GetFonts().small);
        if (immersiveKeepRight_) {
            ImGui::TextDisabled("右侧卡片常驻，仅顶部栏渐隐");
        } else if (immersiveNoCenter_) {
            ImGui::TextDisabled("播放器留左侧，其余渐隐");
        } else {
            ImGui::TextDisabled("仅保留左侧播放器并缓慢居中");
        }
        ImGui::PopFont();
        if (!ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(5);
    ImGui::PopStyleColor(11);

    // ---------------- 输出设备弹窗（正在播放页） ----------------
    if (immersiveDeviceDialogRequested_) {
        ImGui::OpenPopup("正在播放 · 输出设备");
        immersiveDeviceDialogRequested_ = false;
    }
    ImGui::SetNextWindowPos(ImVec2(width * 0.5f, slideOffset + height * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, px(16));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(22), px(18)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, px(8));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(px(10), px(9)));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, px(10));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, Ui::Vec4(Ui::Colors::Dialog));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(1.0f, 1.0f, 1.0f, 0.045f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.18f));
    ImGui::PushFont(Ui::GetFonts().body);
    if (ImGui::BeginPopupModal("正在播放 · 输出设备", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::TextUnformatted("音频输出设备");
        ImGui::PushFont(Ui::GetFonts().small);
        ImGui::TextDisabled("切换后立即生效，会从当前位置续播");
        ImGui::PopFont();
        ImGui::Spacing();
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(px(10), px(8)));
        ImGui::BeginChild("##np_output_list", ImVec2(px(430), px(230)), ImGuiChildFlags_Borders);
        const bool defaultSelected = selectedOutputDeviceId_.empty();
        if (defaultSelected) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(Ui::Colors::Brand));
        }
        if (ImGui::Selectable("默认设备（系统）", defaultSelected)) applyOutputDevice(std::string());
        if (defaultSelected) ImGui::PopStyleColor();
        for (const auto& device : outputDevices_) {
            const bool deviceSelected = device.first == selectedOutputDeviceId_;
            if (deviceSelected) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(Ui::Colors::Brand));
            }
            if (ImGui::Selectable(Ui::DisplayText(device.second).c_str(), deviceSelected)) {
                applyOutputDevice(device.first);
            }
            if (deviceSelected) ImGui::PopStyleColor();
        }
        if (outputDevices_.empty()) {
            ImGui::TextDisabled("还没有枚举到设备（先播放一首歌，或点「刷新」）");
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::Spacing();
        if (ImGui::Button("刷新", ImVec2(px(120), px(34)))) refreshOutputDevices();
        ImGui::SameLine();
        if (ImGui::Button("关闭", ImVec2(px(120), px(34)))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopFont();
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(6);

    // 背景快速选择（平铺工具条 / 设置入口共用）
    drawBackgroundPanel();

    // 壁纸库选择器（主界面与正在播放页共用同一个模态框）
    drawWePicker();

    // 鼠标空闲 3 秒隐藏光标
    static ImVec2 lastMousePos(-1.0f, -1.0f);
    static double lastMouseMoveTime = 0.0;
    if (io.MousePos.x != lastMousePos.x || io.MousePos.y != lastMousePos.y) {
        lastMousePos = io.MousePos;
        lastMouseMoveTime = ImGui::GetTime();
    }
    if (ImGui::GetTime() - lastMouseMoveTime > 3.0 && !ImGui::IsPopupOpen("正在播放 · 输出设备")) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_None);
    }
}

void App::togglePlayback() {
    if (!engineInitDone_.load(std::memory_order_acquire)) return;
    AppLog::info("App", "切换播放/暂停（托盘或全局媒体键）");
    if (!hasMedia_) {
        playFirstPlayable();
        return;
    }
    if (pendingRestartOnPlay_) {
        // 暂停时切了输出设备：实例已按新设备重建，第一次继续播放时重新起播到原进度
        pendingRestartOnPlay_ = false;
        pendingSeekMs_ = pausedSwitchPositionMs_ >= 0.0 ? pausedSwitchPositionMs_ : -1.0;
        playing_ = true;
        playbackOverrideUntil_ = GetTickCount64() + 450;
        startOnlinePlayFor(playingSongId_, curBvid_, curCid_, playingTitle_, playingArtist_);
        return;
    }
    const bool wasPlaying = engine_.isPlaying();
    engine_.togglePause();
    // 乐观 UI：立刻翻转按钮状态，避免等引擎状态同步造成的延迟感
    playing_ = !wasPlaying;
    playbackOverrideUntil_ = GetTickCount64() + 450;
    if (wasPlaying) {
        // 暂停：停掉卡顿看门狗，避免暂停期间误判重取流
        stallWatchStartTick_ = 0;
    } else if (currentIsOnline_ && playingSongId_ >= 0) {
        // 恢复：重新开始观察，万一恢复失败还能自动重取
        stallWatchStartTick_ = GetTickCount64();
        stallRetries_ = 0;
    }
}

void App::playNext() {
    if (!engineInitDone_.load(std::memory_order_acquire)) return;
    AppLog::info("App", "下一首（托盘或全局媒体键）");
    stepSong(1);
}

void App::playPrevious() {
    if (!engineInitDone_.load(std::memory_order_acquire)) return;
    AppLog::info("App", "上一首（托盘或全局媒体键）");
    stepSong(-1);
}

void App::checkPlaybackStall() {
    // ① 播放中假死看门狗（本地 / 缓存 / 在线都适用）：
    //    Java 版是 2s 采样、位置连续 12s 不前进就重建媒体并回到原位置；C++ 原来只有「起播 6s」那一段。
    const bool sampling = hasMedia_ && playing_ && !engine_.userPaused() && durationMs_ > 3000.0;
    if (sampling) {
        const uint64_t now = GetTickCount64();
        if (stallSampleTick_ == 0) {
            stallSampleTick_ = now;
            stallLastPositionMs_ = positionMs_;
        } else if (now - stallSampleTick_ >= 2000) {
            const double delta = std::abs(positionMs_ - stallLastPositionMs_);
            stallSampleTick_ = now;
            stallLastPositionMs_ = positionMs_;
            stallStuckTicks_ = delta < 50.0 ? stallStuckTicks_ + 1 : 0;
            if (stallStuckTicks_ >= 6) {
                stallStuckTicks_ = 0;
                const double resumeAt = positionMs_;
                if (stallRecoverCount_ >= 3) {
                    stallRecoverCount_ = 0;
                    setStatus("播放卡住了，试试下一首或重新播放", true);
                } else {
                    ++stallRecoverCount_;
                    AppLog::warn("App", "播放假死（位置 " + std::to_string((int)resumeAt) +
                                            "ms 连续 12 秒未前进），第 " +
                                            std::to_string(stallRecoverCount_) + " 次重建");
                    setStatus("播放卡住了，正在重新连接…");
                    streamCache_.erase(playingSongId_);
                    if (!reloadCurrentMediaAt(resumeAt, true)) {
                        setStatus("播放中断，试试下一首或重新播放", true);
                    }
                }
                return;
            }
        }
    } else {
        stallSampleTick_ = 0;
        stallLastPositionMs_ = positionMs_;
        stallStuckTicks_ = 0;
    }

    // ② 起播看门狗（只针对在线流：起播 6s 还没出声就换源）
    if (!currentIsOnline_) return;
    // 暂停/缓冲期间位置本来就不前进，不能当成「卡住」去重取流
    if (!playing_) return;
    if (stallWatchStartTick_ == 0) return;
    if (positionMs_ > 800.0) {  // 已经开始正常出声，停止观察
        stallWatchStartTick_ = 0;
        return;
    }
    if (GetTickCount64() - stallWatchStartTick_ < 6000) return;
    stallWatchStartTick_ = 0;
    if (stallRetries_ >= 2) {
        setStatus("在线播放失败：主地址和备用地址都没能出声", true);
        return;
    }
    ++stallRetries_;
    if (backupIndex_ + 1 < (int)curBackups_.size()) {
        ++backupIndex_;
        std::string error;
        if (engine_.playUrl(curBackups_[(size_t)backupIndex_], kReferer, kUserAgent, &error)) {
            setStatus("主地址不可用，已切换备用地址 " + std::to_string(backupIndex_) + "/" +
                      std::to_string(curBackups_.size()));
            AppLog::warn("App", "切到备用地址播放：" + error);
            stallWatchStartTick_ = GetTickCount64();
            return;
        }
    }
    setStatus("取流地址可能已过期，正在重新取流…");
    AppLog::warn("App", "播放未出声，重新取流 bvid=" + curBvid_);
    startOnlinePlayFor(playingSongId_, curBvid_, curCid_, playingTitle_, playingArtist_);
}

void App::cancelQrLogin() {
    if (qrCancel_) qrCancel_->store(true);
    qrCancel_.reset();
    qrState_ = QrState::Idle;
    qrMatrix_ = {};
    qrMessage_.clear();
}

void App::startQrLogin() {
    cancelQrLogin();
    qrState_ = QrState::Loading;
    qrMessage_ = "正在获取二维码…";
    auto token = std::make_shared<std::atomic<bool>>(false);
    qrCancel_ = token;
    std::thread([this, token]() {
        const bili::QrCodeInfo info = bili_.qrGenerate();
        if (token->load()) return;
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::QrGenerate;
        event.ok = info.ok;
        event.qrUrl = info.url;
        event.qrKey = info.key;
        event.message = info.message;
        postAsync(std::move(event));
    }).detach();
}

void App::startQrPolling(const std::string& qrKey) {
    auto token = qrCancel_;
    if (!token) {
        token = std::make_shared<std::atomic<bool>>(false);
        qrCancel_ = token;
    }
    std::thread([this, qrKey, token]() {
        for (int round = 0; round < 90; ++round) {  // 最长 3 分钟
            for (int slice = 0; slice < 20; ++slice) {
                if (token->load()) return;
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            if (token->load()) return;
            const bili::QrPollInfo info = bili_.qrPoll(qrKey);
            if (token->load()) return;
            AsyncEvent event;
            event.kind = AsyncEvent::Kind::QrPoll;
            event.ok = info.ok;
            event.qrStatus = info.success ? 3 : (info.expired ? 2 : (info.scanned ? 1 : 0));
            event.qrCookies = info.cookies;
            event.message = info.message;
            postAsync(std::move(event));
            if (info.success || info.expired) return;
        }
    }).detach();
}

void App::applyQualitySelection(int qualityId) {
    qualityId_ = qualityId;
    bili_.setSetting("audio_quality", qualityKeyForId(qualityId));
    setStatus("音质档位：" + qualityNameForId(qualityId));
    if (currentIsOnline_ && !curBvid_.empty() && curCid_ > 0) {
        pendingSeekMs_ = positionMs_;
        startOnlinePlayFor(playingSongId_, curBvid_, curCid_, playingTitle_, playingArtist_);
    }
}

void App::pollAsync() {
    std::vector<AsyncEvent> events;
    {
        std::lock_guard<std::mutex> lock(asyncMutex_);
        events.swap(asyncEvents_);
    }
    for (const AsyncEvent& event : events) {
        if (event.kind == AsyncEvent::Kind::LinkResolve) {
            if (event.token != linkResolveSeq_) continue;  // 弹窗已重新打开，丢弃过期结果
            if (!event.ok) {
                linkDialogHint_ = "短链解析失败：" + (event.message.empty() ? "无法获取跳转地址" : event.message) +
                                  "，可在浏览器打开短链后复制完整视频链接";
                linkDialogHintError_ = true;
                setStatus("短链解析失败：" + event.message, true);
                continue;
            }
            const bool untouched = !linkAutoText_.empty() && linkAutoText_ == linkInput_;
            if (untouched) {
                std::snprintf(linkInput_, sizeof(linkInput_), "%s", event.bvid.c_str());
                linkAutoText_ = event.bvid;
                linkDialogHint_ = "已从剪贴板短链解析出 " + event.bvid + "，可直接播放或添加到歌单";
            } else {
                linkDialogHint_ = "剪贴板短链对应 " + event.bvid + "（已保留你手动修改的输入）";
            }
            linkDialogHintError_ = false;
            setStatus("已识别剪贴板短链：" + event.bvid);
            continue;
        }
        if (event.kind == AsyncEvent::Kind::ImportProgress) {
            importProgressText_ = event.progressText;
            setStatus(event.progressText);
            continue;
        }
        if (event.kind == AsyncEvent::Kind::LocalDurations) {
            const int changed = store_.setSongDurations(event.durations);
            if (changed > 0) {
                AppLog::info("App", "本地音乐时长回填完成：" + std::to_string(changed) + " 首");
            }
            continue;
        }
        if (event.kind == AsyncEvent::Kind::CacheReady) {
            handleCacheReady(event);
            continue;
        }
        if (event.kind == AsyncEvent::Kind::AddSong) {
            if (!event.ok) {
                setStatus("添加失败：" + (event.message.empty() ? event.bvid : event.message), true);
                continue;
            }
            pushUndo("添加单曲「" + event.title + "」");
            StoredSong song;
            song.bvid = event.bvid;
            song.cid = event.cid;
            song.title = event.title;
            song.artist = event.artist;
            song.coverUrl = event.coverUrl;
            song.durationMs = event.durationMs;
            const int added = store_.addSongs(event.songId, {song});
            if (added > 0) {
                AppLog::info("App", "添加单曲到歌单：" + event.bvid + " " + event.title);
            } else {
                setStatus("「" + event.title + "」已经在这个歌单里了", true);
            }
            continue;
        }
        if (event.kind == AsyncEvent::Kind::Covers) {
            int filled = 0;
            for (const auto& pair : event.covers) {
                if (pair.second.empty()) continue;
                if (store_.setSongCover(pair.first, pair.second)) ++filled;
            }
            if (filled > 0) {
                setStatus("已补全 " + std::to_string(filled) + " 首曲目的视频封面");
                AppLog::info("App", "补全封面 " + std::to_string(filled) + " 首");
            } else {
                setStatus("没有补到新的封面（接口可能没返回 pic）", true);
            }
            continue;
        }
        if (event.kind == AsyncEvent::Kind::Prefetched) {
            if (event.ok && event.songId >= 0) {
                CachedStream entry;
                entry.url = event.url;
                entry.requestedQualityId = event.requestedQualityId;
                entry.qualityId = event.qualityId;
                entry.backupUrls = event.backupUrls;
                entry.deadlineEpochSeconds = event.deadlineEpochSeconds;
                streamCache_[event.songId] = std::move(entry);
                AppLog::info("App", "已预取下一首流地址 songId=" + std::to_string(event.songId));
            }
            continue;
        }
        if (event.kind == AsyncEvent::Kind::DownloadDone) {
            finishDownload(event);
            continue;
        }
        if (event.kind == AsyncEvent::Kind::LocalScanDone) {
            finishLocalScan(event);
            continue;
        }
        if (event.kind == AsyncEvent::Kind::ImportDone) {
            finishImport(event);
            continue;
        }
        if (event.kind == AsyncEvent::Kind::FavFolders) {
            favFoldersLoading_ = false;
            favFolders_ = event.favFolders;
            favFolderDialogRequested_ = true;
            if (!event.ok && !event.message.empty()) setStatus(event.message, true);
            continue;
        }
        if (event.kind == AsyncEvent::Kind::Login) {
            accountLoggedIn_ = event.loggedIn;
            accountName_ = event.userName;
            accountId_ = event.userId;
            if (event.loggedIn) {
                setStatus("");  // 账号区已经显示登录态，清掉旧的「正在验证」字样。
            } else {
                setStatus(event.ok ? "Cookie 无效或已过期，请重新登录" : "登录态校验失败：" + event.message,
                          true);
            }
            continue;
        }
        if (event.kind == AsyncEvent::Kind::QrGenerate) {
            if (!qrCancel_) continue;  // 已被取消
            if (!event.ok) {
                qrState_ = QrState::Idle;
                qrMessage_ = "获取二维码失败：" + event.message;
                setStatus(qrMessage_, true);
                continue;
            }
            qrKey_ = event.qrKey;
            if (!util::makeQrMatrix(event.qrUrl, &qrMatrix_)) {
                qrState_ = QrState::Idle;
                qrMessage_ = "二维码生成失败";
                continue;
            }
            qrState_ = QrState::Waiting;
            qrMessage_ = "等待扫码…";
            startQrPolling(event.qrKey);
            continue;
        }
        if (event.kind == AsyncEvent::Kind::QrPoll) {
            if (!qrCancel_) continue;
            switch (event.qrStatus) {
                case 1:
                    qrState_ = QrState::Scanned;
                    qrMessage_ = "已扫码，请在手机上确认";
                    break;
                case 2:
                    qrState_ = QrState::Expired;
                    qrMessage_ = "二维码已过期";
                    break;
                case 3:
                    bili_.importCookies(event.qrCookies);
                    accountLoggedIn_ = true;
                    qrState_ = QrState::Success;
                    qrMessage_ = "登录成功";
                    qrCloseRequested_ = true;
                    setStatus("扫码登录成功，正在同步账号信息…");
                    startLoginCheck();
                    break;
                default:
                    if (!event.ok && !event.message.empty()) qrMessage_ = event.message;
                    break;
            }
            continue;
        }
        if (event.kind == AsyncEvent::Kind::Play && event.songId != pendingSongId_) continue;
        if (!event.ok) {
            if (event.kind == AsyncEvent::Kind::Play) pendingSongId_ = -1;
            setStatus("取流失败：" + event.message, true);
            continue;
        }
        curStreamUrl_ = event.url;
        if (event.songId >= 0) {
            CachedStream entry;
            entry.url = event.url;
            entry.requestedQualityId = event.requestedQualityId;
            entry.qualityId = event.qualityId;
            entry.backupUrls = event.backupUrls;
            entry.deadlineEpochSeconds = event.deadlineEpochSeconds;
            streamCache_[event.songId] = std::move(entry);
        }
        std::string error;
        if (!engine_.playUrl(event.url, kReferer, kUserAgent, &error)) {
            setStatus("播放失败：" + error, true);
            continue;
        }
        engine_.setVolume(volume_);
        clearLocalAudioBadge();
        if (event.kind == AsyncEvent::Kind::BvPlay) playingSongId_ = -1;
        if (event.kind == AsyncEvent::Kind::Play) pendingSongId_ = -1;
        playingTitle_ = event.title;
        playingArtist_ = event.artist;
        curBvid_ = event.bvid;
        curBackups_ = event.backupUrls;
        curDeadlineEpoch_ = event.deadlineEpochSeconds;
        lastStreamQualityId_ = event.qualityId;
        backupIndex_ = 0;
        stallWatchStartTick_ = GetTickCount64();
        if (pendingSeekMs_ >= 0.0) {
            engine_.seekMs((int64_t)pendingSeekMs_);
            pendingSeekMs_ = -1.0;
        }
        std::string message = "在线播放：" + event.title + " · " + qualityLabel(event.qualityId);
        if (event.downgraded) message += "（请求的档位不可用，已自动降级）";
        setStatus(message);
        AppLog::info("App", message + " bvid=" + event.bvid);
        if (outputDevices_.empty()) refreshOutputDevices();  // 起播后才能枚举 mmdevice 设备
        if (event.kind == AsyncEvent::Kind::Play) prefetchNextSong();
    }
}


// ================= M3：歌单管理与导入 =================

void App::openCreatePlaylistDialog() {
    nameDialogIsRename_ = false;
    nameDialogPlaylistId_ = -1;
    nameInput_[0] = '\0';
    nameDialogError_.clear();
    nameDialogRequested_ = true;
}

void App::openRenamePlaylistDialog() {
    const StoredPlaylist* playlist = currentPlaylist();
    if (playlist == nullptr) return;
    nameDialogIsRename_ = true;
    nameDialogPlaylistId_ = playlist->id;
    std::snprintf(nameInput_, sizeof(nameInput_), "%s", playlist->title.c_str());
    nameDialogError_.clear();
    nameDialogRequested_ = true;
}

void App::openDeletePlaylistDialog() {
    if (currentPlaylist() == nullptr) return;
    deletePlaylistId_ = selectedPlaylistId_;
    deleteDialogRequested_ = true;
}

void App::handleNameDialogConfirm() {
    const std::string normalized = LibraryStore::normalizeTitle(nameInput_);
    if (normalized.empty()) {
        nameDialogError_ = "歌单名不能为空";
        return;
    }
    nameDialogError_.clear();
    if (nameDialogIsRename_) {
        const int64_t id = nameDialogPlaylistId_;
        const StoredPlaylist* playlist = nullptr;
        for (const StoredPlaylist& item : store_.playlists()) {
            if (item.id == id) playlist = &item;
        }
        if (playlist == nullptr) {
            nameDialogRequested_ = false;
            return;
        }
        if (LibraryStore::normalizeTitle(playlist->title) == normalized) {
            nameDialogRequested_ = false;
            return;
        }
        PlaylistNameConflict conflict;
        if (store_.findConflict(normalized, id, &conflict)) {
            conflict_ = conflict;
            conflictAction_ = ConflictAction::Rename;
            conflictPlaylistId_ = id;
            nameDialogRequested_ = false;
            conflictDialogRequested_ = true;
            return;
        }
        pushUndo("重命名歌单");
        if (!store_.renamePlaylist(id, normalized)) {
            setStatus("重命名失败", true);
        }
        nameDialogRequested_ = false;
        return;
    }

    PlaylistNameConflict conflict;
    if (store_.findConflict(normalized, -1, &conflict)) {
        conflict_ = conflict;
        conflictAction_ = ConflictAction::Create;
        nameDialogRequested_ = false;
        conflictDialogRequested_ = true;
        return;
    }
    pushUndo("新建歌单「" + normalized + "」");
    const int64_t id = store_.createPlaylist(normalized);
    selectPlaylist(id);
    nameDialogRequested_ = false;
}

void App::handleConflictChoice(int choice) {
    conflictDialogRequested_ = false;
    const ConflictAction action = conflictAction_;
    conflictAction_ = ConflictAction::None;
    if (choice == 2) {
        pendingImportValid_ = false;
        setStatus("已取消");
        return;
    }
    const std::string desired =
        choice == 0 ? conflict_.desiredTitle : conflict_.suggestedTitle;

    if (action == ConflictAction::Create) {
        pushUndo("新建歌单「" + desired + "」");
        const int64_t id = choice == 0 ? store_.createPlaylistOverwriting(desired)
                                       : store_.createPlaylist(desired);
        selectPlaylist(id);
        return;
    }
    if (action == ConflictAction::Rename) {
        const int64_t id = conflictPlaylistId_;
        if (choice == 0) store_.deletePlaylistByTitle(desired, id);
        if (!store_.renamePlaylist(id, desired)) {
            setStatus("重命名失败", true);
        }
        return;
    }

    if (action == ConflictAction::ImportPending) {
        if (!pendingImportedValid_) return;
        pushUndo("导入歌单「" + desired + "」");
        std::vector<StoredSong> songs;
        songs.reserve(pendingImportedResult_.songs.size());
        for (const bili::ImportedSong& imported : pendingImportedResult_.songs) {
            StoredSong song;
            song.bvid = imported.bvid;
            song.cid = imported.cid;
            song.title = imported.title;
            song.artist = imported.artist;
            song.coverUrl = imported.coverUrl;
            song.durationMs = imported.durationMs;
            songs.push_back(std::move(song));
        }
        const int64_t id =
            choice == 0
                ? store_.createPlaylistOverwriting(desired, pendingImportedSourceType_,
                                                   pendingImportedTitle_)
                : store_.createPlaylist(desired, pendingImportedSourceType_, pendingImportedTitle_);
        const int added = store_.addSongs(id, songs);
        selectPlaylist(id);
        setStatus("「" + desired + "」导入完成：新增 " + std::to_string(added) + " 首");
        pendingImportedValid_ = false;
        return;
    }

    // 导入场景
    if (!pendingImportValid_) return;
    pushUndo("导入歌单");
    ImportContext context = pendingImport_;
    context.overwrite = choice == 0;
    if (choice == 1) context.title = conflict_.suggestedTitle;
    startImportWorker(context);
}

void App::beginImport(const ImportContext& context) {
    // 先取数据、拿到真实标题后再判重（UP主/合集要等接口返回昵称/合集名）
    startImportWorker(context);
}

void App::startImportWorker(const ImportContext& context) {
    importRunning_ = true;
    pendingImportValid_ = false;
    importProgressText_ = "正在导入「" + context.title + "」…";
    setStatus(importProgressText_);
    AppLog::info("App", "开始导入：" + context.title + " source=" + context.sourceType);

    const bili::ImportProgressFn progress = [this](const std::string& text, int current, int total) {
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::ImportProgress;
        event.ok = true;
        event.progressText = text;
        event.progressCurrent = current;
        event.progressTotal = total;
        postAsync(std::move(event));
    };

    std::thread([this, context, progress]() {
        bili::ImportedSongsResult result;
        if (context.toView) {
            result = bili_.importToView(progress);
        } else if (context.seasonId > 0) {
            result = bili_.importSeason(context.seasonId, progress);
        } else if (context.spaceMid > 0) {
            result = bili_.importSpaceUploads(context.spaceMid, progress);
        } else {
            result = bili_.importFavFolder(context.folderId, progress);
        }
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::ImportDone;
        event.ok = result.ok;
        event.imported = std::move(result);
        event.message = event.imported.message;
        event.desiredTitle = context.title;
        event.overwrite = context.overwrite;
        event.sourceType = context.sourceType;
        event.sourceTitle = context.sourceTitle;
        postAsync(std::move(event));
    }).detach();
}

void App::loadFavFolders() {
    if (!accountLoggedIn_) {
        setStatus("请先登录再导入收藏夹", true);
        importSourceDialogRequested_ = false;
        return;
    }
    favFoldersLoading_ = true;
    favFolders_.clear();
    favFolderDialogRequested_ = true;
    const long long mid = accountId_;
    std::thread([this, mid]() {
        std::string error;
        std::vector<bili::FavFolder> folders = bili_.favFolders(mid, &error);
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::FavFolders;
        event.ok = error.empty();
        event.message = error;
        event.favFolders = std::move(folders);
        postAsync(std::move(event));
    }).detach();
}

void App::finishImport(const AsyncEvent& event) {
    importRunning_ = false;
    if (!event.ok) {
        setStatus("导入失败：" + event.message, true);
        importProgressText_.clear();
        return;
    }
    std::string title = event.desiredTitle;
    if (title.empty()) title = event.imported.suggestedTitle;
    if (title.empty()) title = "导入歌单";
    const std::string sourceTitle = event.sourceTitle.empty() ? title : event.sourceTitle;

    std::vector<StoredSong> songs;
    songs.reserve(event.imported.songs.size());
    for (const bili::ImportedSong& imported : event.imported.songs) {
        StoredSong song;
        song.bvid = imported.bvid;
        song.cid = imported.cid;
        song.title = imported.title;
        song.artist = imported.artist;
        song.coverUrl = imported.coverUrl;
        song.durationMs = imported.durationMs;
        songs.push_back(std::move(song));
    }

    // 同一来源已经导入过 → 直接复用那个歌单（分享链接例外：每次都要新建）
    if (!event.forceNew) {
    if (const StoredPlaylist* existing = store_.findBySource(event.sourceType, sourceTitle)) {
        const int added = store_.addSongs(existing->id, songs);
        selectPlaylist(existing->id);
        setStatus("「" + existing->title + "」导入完成：新增 " + std::to_string(added) + " 首");
        importProgressText_.clear();
        return;
    }
    }
    // 重名 → 暂存数据，弹「覆盖 / 自动重命名」
    PlaylistNameConflict conflict;
    if (!event.overwrite && store_.findConflict(title, -1, &conflict)) {
        pendingImportedResult_ = event.imported;
        pendingImportedSourceType_ = event.sourceType;
        pendingImportedTitle_ = title;
        pendingImportedValid_ = true;
        conflict_ = conflict;
        conflictAction_ = ConflictAction::ImportPending;
        conflictDialogRequested_ = true;
        importProgressText_.clear();
        return;
    }
    const int64_t playlistId =
        event.overwrite ? store_.createPlaylistOverwriting(title, event.sourceType, sourceTitle)
                        : store_.createPlaylist(title, event.sourceType, sourceTitle);
    const int added = store_.addSongs(playlistId, songs);
    selectPlaylist(playlistId);
    setStatus("「" + title + "」导入完成：新增 " + std::to_string(added) + " 首");
    importProgressText_.clear();
    AppLog::info("App", "导入完成 " + title + " 新增 " + std::to_string(added));
}

void App::applyMultiAction(long long targetPlaylistId) {
    if (selectedSongIds_.empty()) {
        setStatus("没有选中的曲目");
        return;
    }
    if (multiAction_ == 2 && targetPlaylistId == selectedPlaylistId_) {
        setStatus("移动目标不能是当前歌单", true);
        return;
    }
    const std::vector<int64_t> ids(selectedSongIds_.begin(), selectedSongIds_.end());
    std::string targetTitle;
    for (const StoredPlaylist& playlist : store_.playlists()) {
        if (playlist.id == targetPlaylistId) targetTitle = playlist.title;
    }
    pushUndo(multiAction_ == 1 ? "复制曲目到歌单" : "移动曲目到歌单");
    const int count = multiAction_ == 1 ? store_.copySongsTo(targetPlaylistId, ids)
                                        : store_.moveSongsTo(targetPlaylistId, ids);
    if (multiAction_ == 2) selectedSongIds_.clear();
    setStatus((multiAction_ == 1 ? "已复制 " : "已移动 ") + std::to_string(count) + " 首到「" +
              targetTitle + "」");
}

void App::chooseLocalCover() {
    const StoredPlaylist* playlist = currentPlaylist();
    if (playlist == nullptr) return;
    const std::wstring source = chooseImageFileW();
    if (source.empty()) return;
    std::wstring extension = L".png";
    const size_t dot = source.find_last_of(L'.');
    if (dot != std::wstring::npos && source.size() - dot <= 6) extension = source.substr(dot);
    std::wstring coversDir = LibraryStore::dataDir() + L"\\covers";
    CreateDirectoryW(coversDir.c_str(), nullptr);
    const std::wstring destination =
        coversDir + L"\\playlist_" + std::to_wstring(playlist->id) + extension;
    if (CopyFileW(source.c_str(), destination.c_str(), FALSE) == FALSE) {
        setStatus("复制封面图片失败", true);
        return;
    }
    pushUndo("更换歌单封面");
    if (!store_.setPlaylistCover(playlist->id, "", wideToUtf8(destination))) {
        setStatus("设置封面失败", true);
    }
}


void App::startCacheDownload(long long songId, const std::string& bvid, long long cid,
                            int qualitySnapshot, const std::string& title, bool manual) {
    if (!manual && !fullCacheEnabled_) return;
    if (songId < 0 || bvid.empty() || cid <= 0) return;
    if (cachingSongs_.count(songId) != 0) return;
    cachingSongs_.insert(songId);
    AppLog::info("App", "开始整首缓存：" + title + " bvid=" + bvid);
    std::thread([this, songId, bvid, cid, qualitySnapshot, title]() {
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::CacheReady;
        event.songId = songId;
        event.title = title;
        event.bvid = bvid;
        const bili::AudioStreamInfo stream = bili_.resolveAudio(bvid, cid, qualitySnapshot);
        if (!stream.ok) {
            event.ok = false;
            event.message = stream.message;
            postAsync(std::move(event));
            return;
        }
        net::HttpResponse response;
        std::string error;
        const std::vector<std::pair<std::string, std::string>> headers = {
            {"User-Agent", kUserAgent}, {"Referer", kReferer}};
        // 音频动辄 20–60 MB（Hi-Res），必须放宽 httpGet 的 8 MiB 默认上限，
        // 否则缓存会被截断成半首歌 → 播到一半就 Ended → 自动下一首
        if (!net::httpGet(stream.url, headers, &response, &error, 256u * 1024u * 1024u) ||
            response.body.size() < 100 * 1024) {
            event.ok = false;
            event.message = error.empty() ? "缓存内容过小" : error;
            postAsync(std::move(event));
            return;
        }
        std::wstring directory = playbackCacheDir();
        CreateDirectoryW(directory.c_str(), nullptr);
        const std::wstring path = playbackCacheFile(bvid, qualitySnapshot);
        if (!writeBinaryFile(path, response.body)) {
            event.ok = false;
            event.message = "写入缓存失败";
            postAsync(std::move(event));
            return;
        }
        event.ok = true;
        event.filePath = wideToUtf8(path);
        event.qualityId = stream.qualityId;
        event.message = "ok";
        postAsync(std::move(event));
    }).detach();
}

void App::prefetchNextSongCache() {
    if (!fullCacheEnabled_) return;
    const std::vector<const StoredSong*> songs = currentSongs();
    if (songs.size() <= 1) return;
    int index = -1;
    for (size_t i = 0; i < songs.size(); ++i) {
        if (songs[i]->id == playingSongId_) {
            index = (int)i;
            break;
        }
    }
    if (index < 0) return;
    const int quality = qualityId_;
    // 只预取“当前歌之后的第一首在线歌曲”，避免把整张歌单一次性下完
    for (int step = 1; step < (int)songs.size(); ++step) {
        const StoredSong* song = songs[(size_t)((index + step) % (int)songs.size())];
        if (!song->localPath.empty()) continue;
        if (song->bvid.empty() || song->cid <= 0) continue;
        if (cacheFileUsable(playbackCacheFile(song->bvid, quality))) return;
        if (cachingSongs_.count(song->id) != 0) return;
        startCacheDownload(song->id, song->bvid, song->cid, quality, song->title);
        return;
    }
}

void App::handleCacheReady(const AsyncEvent& event) {
    cachingSongs_.erase(event.songId);
    if (!event.ok) {
        AppLog::warn("App", "整首缓存失败：" + event.title + " " + event.message);
        return;
    }
    AppLog::info("App", "整首缓存完成：" + event.title);
    const std::wstring path = utf8ToWide(event.filePath);
    // 当前正在流播的歌下载完 → 无缝换成本地文件，之后拖动进度条即时生效
    if (event.songId == playingSongId_ && currentIsOnline_ && cacheFileUsable(path)) {
        const bool wasPlaying = engine_.isPlaying();
        const double position = positionMs_;
        std::string error;
        if (engine_.playPath(path, &error)) {
            // 先确认这份缓存是完整的：不完整就丢掉，继续流播放（否则播到截断处会 Ended → 自动切歌）
            const StoredSong* cachedSong = findSong(event.songId);
            const long long expectedMs = cachedSong != nullptr ? cachedSong->durationMs : 0;
            const long long gotMs = engine_.lengthMs();
            if (expectedMs > 3000 && gotMs > 0 && gotMs * 10 < expectedMs * 9) {
                engine_.stop();
                DeleteFileW(path.c_str());
                AppLog::warn("App", "整首缓存不完整（" + std::to_string(gotMs) + "/" +
                                        std::to_string(expectedMs) + "ms），丢弃并继续流播放");
                pendingSeekMs_ = position;
                startOnlinePlayFor(playingSongId_, curBvid_, curCid_, playingTitle_, playingArtist_);
                return;
            }
            engine_.setVolume(volume_);
            if (position > 0.5 && durationMs_ > 0.0) engine_.seekMs((int64_t)position);
            if (!wasPlaying) engine_.pause();
            currentIsOnline_ = false;
            setLocalAudioBadge(path, true, expectedMs);
            curStreamUrl_.clear();
            curBackups_.clear();
            stallWatchStartTick_ = 0;
            seekPreviewMs_ = -1.0;
            setStatus("已缓存整首《" + playingTitle_ + "》，切换本地播放（拖动进度条即时生效）");
            AppLog::info("App", "切换到整首缓存播放 bvid=" + event.bvid);
        }
    }
    // 只有「当前歌」或「当前歌的下一首」缓存完成时才继续预取一首，避免链式下载整张歌单
    long long immediateNextId = -1;
    const std::vector<const StoredSong*> songs = currentSongs();
    for (size_t i = 0; i < songs.size(); ++i) {
        if (songs[i]->id != playingSongId_) continue;
        for (size_t j = i + 1; j < songs.size(); ++j) {
            if (!songs[j]->localPath.empty() || songs[j]->bvid.empty() || songs[j]->cid <= 0) {
                continue;
            }
            immediateNextId = songs[j]->id;
            break;
        }
        break;
    }
    if (event.songId == playingSongId_ || event.songId == immediateNextId) prefetchNextSongCache();
}

void App::clearPlaybackCache() {
    removePlaybackCacheFiles();
    cachingSongs_.clear();
    AppLog::info("App", "已清除播放缓存");
}

void App::prefetchNextSong() {
    const std::vector<const StoredSong*> songs = currentSongs();
    if (songs.size() <= 1) return;
    int index = -1;
    for (size_t i = 0; i < songs.size(); ++i) {
        if (songs[i]->id == playingSongId_) {
            index = (int)i;
            break;
        }
    }
    if (index < 0) return;
    const int qualityIdSnapshot = qualityId_;
    for (int step = 1; step <= (int)songs.size(); ++step) {
        const int next = (index + step) % (int)songs.size();
        const StoredSong* song = songs[(size_t)next];
        if (!song->localPath.empty() || song->bvid.empty() || song->cid <= 0) continue;
        auto it = streamCache_.find(song->id);
        if (it != streamCache_.end() && it->second.requestedQualityId == qualityIdSnapshot) {
            const int64_t nowSeconds = (int64_t)std::time(nullptr);
            if (it->second.deadlineEpochSeconds == 0 ||
                it->second.deadlineEpochSeconds - nowSeconds > 120) {
                return;  // 已经预取过
            }
        }
        const long long songId = song->id;
        const std::string bvid = song->bvid;
        const long long cid = song->cid;
        const std::string title = song->title;
        const std::string artist = song->artist;
        std::thread([this, songId, bvid, cid, title, artist, qualityIdSnapshot]() {
            // 延迟 4s 再预取：起播瞬间并发取流会抢占带宽，导致当前歌曲播 1s 后断流
            std::this_thread::sleep_for(std::chrono::seconds(4));
            AsyncEvent event;
            event.kind = AsyncEvent::Kind::Prefetched;
            event.songId = songId;
            event.title = title;
            event.artist = artist;
            const bili::AudioStreamInfo stream = bili_.resolveAudio(bvid, cid, qualityIdSnapshot);
            event.ok = stream.ok;
            event.url = stream.url;
            event.qualityId = stream.qualityId;
            event.requestedQualityId = qualityIdSnapshot;
            event.backupUrls = stream.backupUrls;
            event.deadlineEpochSeconds = stream.deadlineEpochSeconds;
            event.message = stream.message;
            postAsync(std::move(event));
        }).detach();
        return;
    }
}

void App::startDownloadCurrent() {
    if (playingSongId_ < 0) {
        setStatus("当前没有播放曲目", true);
        return;
    }
    const StoredSong* song = findSong(playingSongId_);
    if (song == nullptr) {
        setStatus("找不到当前曲目", true);
        return;
    }
    if (curStreamUrl_.empty()) {
        setStatus(song->localPath.empty() ? "当前曲目没有可下载的在线地址" : "当前曲目已经是本地文件",
                  true);
        return;
    }
    // 先弹确认，确认后再真正下载（避免误点一路下到磁盘）
    downloadSongId_ = playingSongId_;
    downloadDialogRequested_ = true;
}

void App::beginDownload(long long downloadSongId) {
    const StoredSong* song = findSong(downloadSongId);
    if (song == nullptr || (curStreamUrl_.empty() && song->localPath.empty())) {
        setStatus("当前曲目没有可下载的在线地址", true);
        return;
    }
    const std::string title = song->title;
    const std::string bvid = song->bvid;
    const std::string url = curStreamUrl_;
    const int64_t songId = downloadSongId;
    setStatus("开始下载「" + title + "」…");
    std::thread([this, title, bvid, url, songId]() {
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::DownloadDone;
        event.songId = songId;
        net::HttpResponse response;
        std::string error;
        const std::vector<std::pair<std::string, std::string>> headers = {
            {"User-Agent", kUserAgent}, {"Referer", kReferer}};
        if (!net::httpGet(url, headers, &response, &error, 256u * 1024u * 1024u) ||
            response.body.empty()) {
            event.ok = false;
            event.message = error.empty() ? "下载内容为空" : error;
            postAsync(std::move(event));
            return;
        }
        std::wstring downloadsDir = LibraryStore::dataDir() + L"\\downloads";
        CreateDirectoryW(downloadsDir.c_str(), nullptr);
        std::string fileName = sanitizeFileName(title);
        if (!bvid.empty()) fileName += " [" + bvid + "]";
        fileName += ".m4s";
        const std::wstring destination = downloadsDir + L"\\" + utf8ToWide(fileName);
        if (!writeBinaryFile(destination, response.body)) {
            event.ok = false;
            event.message = "写入文件失败";
        } else {
            event.ok = true;
            event.filePath = wideToUtf8(destination);
            event.message = "下载完成";
        }
        postAsync(std::move(event));
    }).detach();
}

void App::scanLocalMusic() {
    // 支持用环境变量直接指定扫描目录（自动化/自检用，省得每次点文件夹选择框）
    std::wstring folder;
    wchar_t envFolder[32768] = {};
    if (GetEnvironmentVariableW(L"BILIMUSIC_SCAN_DIR", envFolder,
                                (DWORD)(sizeof(envFolder) / sizeof(wchar_t))) > 0) {
        folder = envFolder;
    } else {
        folder = chooseFolderW();
    }
    if (folder.empty()) {
        setStatus("已取消扫描");
        return;
    }
    // 扫到的歌进「当前选中的歌单」——菜单是每个歌单自己的，
    // 以前无脑写进「本地音乐」，在别的歌单里点扫描就会觉得"一首都没进来"。
    const StoredPlaylist* target = currentPlaylist();
    const long long targetId = target != nullptr ? target->id : -1;
    const std::string targetTitle = target != nullptr ? target->title : std::string("本地音乐");
    setStatus("正在扫描本地音乐（→ " + targetTitle + "）…");
    std::thread([this, folder, targetId]() {
        std::vector<std::string> files = scanAudioFiles(folder);
        std::vector<long long> durations;
        durations.reserve(files.size());
        for (const std::string& path : files) {
            durations.push_back(media::probeLocalAudioFile(utf8ToWide(path)).durationMs);
        }
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::LocalScanDone;
        event.ok = true;
        event.songId = targetId;  // 复用为「目标歌单 id」
        event.localPaths = std::move(files);
        event.localDurations = std::move(durations);
        postAsync(std::move(event));
    }).detach();
}

void App::finishLocalScan(const AsyncEvent& event) {
    if (!event.ok) {
        setStatus("扫描失败", true);
        return;
    }
    int64_t playlistId = event.songId;
    if (playlistId < 0) {
        if (const StoredPlaylist* existing = store_.findBySource("LOCAL", "本地音乐")) {
            playlistId = existing->id;
        } else {
            for (const StoredPlaylist& playlist : store_.playlists()) {
                if (playlist.title == "本地音乐") {
                    playlistId = playlist.id;
                    break;
                }
            }
        }
        if (playlistId < 0) {
            playlistId = store_.createPlaylist("本地音乐", "LOCAL", "本地音乐");
        }
    }
    std::vector<StoredSong> songs;
    songs.reserve(event.localPaths.size());
    for (size_t i = 0; i < event.localPaths.size(); ++i) {
        const std::string& path = event.localPaths[i];
        const std::filesystem::path filePath = pathFromUtf8(path);
        StoredSong song;
        song.title = pathToUtf8(filePath.stem());
        song.artist = pathToUtf8(filePath.parent_path().filename());
        song.localPath = path;
        if (i < event.localDurations.size()) song.durationMs = event.localDurations[i];
        songs.push_back(std::move(song));
    }
    pushUndo("扫描本地音乐");
    const int added = store_.addSongs(playlistId, songs);
    selectPlaylist(playlistId);
    std::string targetName = "本地音乐";
    for (const StoredPlaylist& playlist : store_.playlists()) {
        if (playlist.id == playlistId) {
            targetName = playlist.title;
            break;
        }
    }
    setStatus("扫描完成：发现 " + std::to_string(event.localPaths.size()) + " 个音频文件，新增 " +
              std::to_string(added) + " 首到「" + targetName + "」");
    AppLog::info("App", "本地音乐扫描：文件 " + std::to_string(event.localPaths.size()) +
                            "，新增 " + std::to_string(added));
}

void App::backfillLocalDurations() {
    std::vector<std::pair<long long, std::string>> targets;
    for (const StoredSong& song : store_.songs()) {
        if (song.localPath.empty() || song.durationMs > 0) continue;
        targets.emplace_back(song.id, song.localPath);
    }
    if (targets.empty()) return;
    AppLog::info("App", "本地音乐时长回填：待解析 " + std::to_string(targets.size()) + " 首");
    std::thread([this, targets]() {
        AsyncEvent event;
        event.kind = AsyncEvent::Kind::LocalDurations;
        event.ok = true;
        for (const auto& item : targets) {
            const long long ms = media::probeLocalAudioFile(utf8ToWide(item.second)).durationMs;
            if (ms > 0) event.durations.emplace_back(item.first, ms);
        }
        postAsync(std::move(event));
    }).detach();
}

void App::finishDownload(const AsyncEvent& event) {
    if (!event.ok) {
        setStatus("下载失败：" + event.message, true);
        return;
    }
    if (store_.setSongLocalPath(event.songId, event.filePath)) {
        setStatus("已下载到本地：" + event.filePath);
        AppLog::info("App", "下载完成：" + event.filePath);
    } else {
        setStatus("已下载，但更新曲目路径失败", true);
    }
}

void App::drawM3Dialogs() {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const ImVec2 center(display.x * 0.5f, display.y * 0.5f);
    // 玻璃弹窗：提高次要文字对比度，使用细高光边线（标题栏已随主题透明）
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, Ui::Vec4(Ui::Colors::Text2));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.20f));

    // ---- 新建 / 重命名歌单 ----
    if (nameDialogRequested_) ImGui::OpenPopup("歌单名称");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("歌单名称", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!nameDialogRequested_) ImGui::CloseCurrentPopup();
        ImGui::TextUnformatted(nameDialogIsRename_ ? "重命名歌单" : "新建歌单");
        ImGui::SetNextItemWidth(360.0f);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        if (ImGui::InputText("##name", nameInput_, sizeof(nameInput_),
                             ImGuiInputTextFlags_EnterReturnsTrue)) {
            handleNameDialogConfirm();
        }
        if (!nameDialogError_.empty()) {
            ImGui::TextColored(ImVec4(0.93f, 0.25f, 0.25f, 1.0f), "%s", nameDialogError_.c_str());
        }
        if (ImGui::Button("确定", ImVec2(110.0f, 32.0f))) handleNameDialogConfirm();
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(110.0f, 32.0f))) {
            nameDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // ---- 重名冲突 ----
    if (conflictDialogRequested_) ImGui::OpenPopup("歌单重名");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("歌单重名", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!conflictDialogRequested_) ImGui::CloseCurrentPopup();
        ImGui::TextWrapped("已存在同名歌单「%s」（%d 首）。", conflict_.existingTitle.c_str(),
                           conflict_.existingSongCount);
        ImGui::TextDisabled("覆盖会删除已有的同名歌单及其所有曲目。");
        ImGui::Spacing();
        if (ImGui::Button("覆盖", ImVec2(110.0f, 32.0f))) handleConflictChoice(0);
        ImGui::SameLine();
        const std::string renameLabel = "自动重命名「" + conflict_.suggestedTitle + "」";
        if (ImGui::Button(renameLabel.c_str(), ImVec2(0.0f, 32.0f))) handleConflictChoice(1);
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(100.0f, 32.0f))) {
            handleConflictChoice(2);
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // ---- 删除确认 ----
    if (deleteDialogRequested_) ImGui::OpenPopup("删除歌单");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("删除歌单", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!deleteDialogRequested_) ImGui::CloseCurrentPopup();
        std::string title;
        int count = 0;
        for (const StoredPlaylist& playlist : store_.playlists()) {
            if (playlist.id == deletePlaylistId_) {
                title = playlist.title;
                count = store_.songCount(playlist.id);
            }
        }
        ImGui::TextWrapped("删除歌单「%s」及其中 %d 首曲目？此操作不可恢复。", title.c_str(), count);
        ImGui::Spacing();
        if (ImGui::Button("删除", ImVec2(110.0f, 32.0f))) {
            pushUndo("删除歌单");
    if (store_.deletePlaylist(deletePlaylistId_)) {
                if (selectedPlaylistId_ == deletePlaylistId_) {
                    selectedPlaylistId_ =
                        store_.playlists().empty() ? -1 : store_.playlists().front().id;
                }
            }
            deleteDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(110.0f, 32.0f))) {
            deleteDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // ---- 导入来源 ----
    if (importSourceDialogRequested_) ImGui::OpenPopup("导入歌单");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("导入歌单", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!importSourceDialogRequested_) ImGui::CloseCurrentPopup();
        // 这个弹窗里的按钮不用品牌红：比对话框底色（#202024）略淡一档的灰，更接近菜单项
        ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::Hover));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::Active));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::Active));
        ImGui::TextUnformatted("选择要导入的来源：");
        ImGui::Spacing();
        if (ImGui::Button("收藏夹", ImVec2(150.0f, 36.0f))) {
            importSourceDialogRequested_ = false;
            loadFavFolders();
        }
        ImGui::SameLine();
        if (ImGui::Button("稍后再看", ImVec2(150.0f, 36.0f))) {
            importSourceDialogRequested_ = false;
            ImportContext context;
            context.title = "稍后再看";
            context.sourceType = "TOVIEW";
            context.sourceTitle = "稍后再看";
            context.toView = true;
            beginImport(context);
        }
        ImGui::Spacing();
        if (ImGui::Button("UP主投稿", ImVec2(150.0f, 36.0f))) {
            importSourceDialogRequested_ = false;
            importInputKind_ = 1;
            importInput_[0] = '\0';
            importInputError_.clear();
            importInputRequested_ = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("合集", ImVec2(150.0f, 36.0f))) {
            importSourceDialogRequested_ = false;
            importInputKind_ = 2;
            importInput_[0] = '\0';
            importInputError_.clear();
            importInputRequested_ = true;
        }
        ImGui::Spacing();
        if (ImGui::Button("分享链接", ImVec2(150.0f, 36.0f))) {
            importSourceDialogRequested_ = false;
            shareLinkInput_[0] = '\0';
            shareLinkImportDialogRequested_ = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(150.0f, 36.0f))) {
            importSourceDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(3);
        ImGui::EndPopup();
    }

    // ---- 从分享链接导入 ----
    if (shareLinkImportDialogRequested_) ImGui::OpenPopup("从分享链接导入");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("从分享链接导入", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!shareLinkImportDialogRequested_) ImGui::CloseCurrentPopup();
        ImGui::TextUnformatted("粘贴歌单分享链接（bm://pl/v1/…）：");
        ImGui::TextDisabled("另一台设备的「歌单 → 分享歌单」会生成这种链接，导入后逐首取信息。");
        ImGui::Spacing();
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        ImGui::SetNextItemWidth(520.0f);
        ImGui::InputText("##share_link_input", shareLinkInput_, sizeof(shareLinkInput_));
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::Hover));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::Active));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::Active));
        if (ImGui::Button("导入", ImVec2(150.0f, 34.0f))) {
            shareLinkImportDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
            startShareLinkImport(shareLinkInput_);
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(150.0f, 34.0f))) {
            shareLinkImportDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(3);
        ImGui::EndPopup();
    }

    // ---- UP主 UID / 合集 ID 输入 ----
    if (importInputRequested_) ImGui::OpenPopup("导入 UP主 / 合集");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("导入 UP主 / 合集", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!importInputRequested_) ImGui::CloseCurrentPopup();
        if (importInputKind_ == 1) {
            ImGui::TextUnformatted("输入 UP 主 UID 或空间主页链接：");
        } else {
            ImGui::TextUnformatted("输入合集 ID 或合集链接：");
        }
        ImGui::SetNextItemWidth(460.0f);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool submittedByEnter =
            ImGui::InputText("##import_input", importInput_, sizeof(importInput_),
                             ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::TextDisabled(importInputKind_ == 1
                                ? "例如：668485527 或 https://space.bilibili.com/668485527"
                                : "例如：123456 或 .../lists/123456?type=season");
        if (!importInputError_.empty()) {
            ImGui::TextColored(ImVec4(0.93f, 0.25f, 0.25f, 1.0f), "%s", importInputError_.c_str());
        }
        ImGui::Spacing();
        bool confirm = submittedByEnter;
        if (ImGui::Button("确定", ImVec2(110.0f, 32.0f))) confirm = true;
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(110.0f, 32.0f))) {
            importInputRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        if (confirm) {
            const std::string input = importInput_;
            ImportContext context;
            bool valid = false;
            if (importInputKind_ == 1) {
                const long long mid = parseSpaceMidInput(input);
                if (mid <= 0) {
                    importInputError_ = "没有识别到 UID，请检查输入";
                } else {
                    context.sourceType = "UPLOAD";
                    context.spaceMid = mid;
                    valid = true;
                }
            } else {
                const long long seasonId = parseSeasonIdInput(input);
                if (seasonId <= 0) {
                    importInputError_ = "没有识别到合集 ID，请检查输入";
                } else {
                    context.sourceType = "SEASON";
                    context.seasonId = seasonId;
                    valid = true;
                }
            }
            if (valid) {
                importInputRequested_ = false;
                ImGui::CloseCurrentPopup();
                startImportWorker(context);
            }
        }
        ImGui::EndPopup();
    }

    // ---- 多选：选择目标歌单 ----
    if (targetPlaylistDialogRequested_) ImGui::OpenPopup("选择目标歌单");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("选择目标歌单", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!targetPlaylistDialogRequested_) ImGui::CloseCurrentPopup();
        ImGui::TextUnformatted(multiAction_ == 1 ? "复制到哪个歌单：" : "移动到哪个歌单：");
        ImGui::TextDisabled("已选 %d 首", (int)selectedSongIds_.size());
        long long pendingTarget = -1;
        ImGui::BeginChild("##target_list", ImVec2(420.0f, 260.0f), ImGuiChildFlags_Borders);
        for (const StoredPlaylist& playlist : store_.playlists()) {
            const std::string label =
                Ui::DisplayText(playlist.title) + "  (" + std::to_string(store_.songCount(playlist.id)) +
                " 首)";
            if (ImGui::Selectable(label.c_str())) {
                pendingTarget = playlist.id;
            }
        }
        ImGui::EndChild();
        ImGui::Spacing();
        if (ImGui::Button("取消", ImVec2(110.0f, 32.0f))) {
            targetPlaylistDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        if (pendingTarget >= 0) {
            targetPlaylistDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
            applyMultiAction(pendingTarget);
        }
        ImGui::EndPopup();
    }

    // ---- 多选：删除曲目确认 ----
    if (deleteSongsDialogRequested_) ImGui::OpenPopup("删除曲目");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("删除曲目", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!deleteSongsDialogRequested_) ImGui::CloseCurrentPopup();
        ImGui::TextWrapped("从当前歌单删除选中的 %d 首曲目？此操作不可恢复。",
                           (int)selectedSongIds_.size());
        ImGui::Spacing();
        if (ImGui::Button("删除", ImVec2(110.0f, 32.0f))) {
            const std::vector<int64_t> ids(selectedSongIds_.begin(), selectedSongIds_.end());
            pushUndo("删除曲目");
    store_.removeSongs(ids);
            selectedSongIds_.clear();
            deleteSongsDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(110.0f, 32.0f))) {
            deleteSongsDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // ---- 单曲：删除确认（曲目右键菜单）----
    if (deleteSongDialogRequested_) ImGui::OpenPopup("删除单曲");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("删除单曲", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!deleteSongDialogRequested_) ImGui::CloseCurrentPopup();
        const StoredSong* removeTarget =
            pendingRemoveSongId_ >= 0 ? findSong(pendingRemoveSongId_) : nullptr;
        ImGui::TextWrapped("从当前歌单删除《%s》？此操作不可恢复。",
                           removeTarget != nullptr ? Ui::DisplayText(removeTarget->title).c_str()
                                                   : "未知曲目");
        ImGui::Spacing();
        if (ImGui::Button("删除", ImVec2(110.0f, 32.0f))) {
            if (pendingRemoveSongId_ >= 0) {
                pushUndo("删除单曲");
                const int removed = store_.removeSongs({pendingRemoveSongId_});
                if (removed <= 0) {
                    undoStack_.pop_back();  // 没删掉：不留下空撤销点
                }
            }
            pendingRemoveSongId_ = -1;
            deleteSongDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(110.0f, 32.0f))) {
            pendingRemoveSongId_ = -1;
            deleteSongDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // ---- 封面：从歌单视频选（带缩略图列表 + 大图预览）----
    if (coverSongDialogRequested_) ImGui::OpenPopup("从歌单视频选封面");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("从歌单视频选封面", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!coverSongDialogRequested_) ImGui::CloseCurrentPopup();
        const StoredPlaylist* playlist = currentPlaylist();
        if (playlist == nullptr) {
            ImGui::TextDisabled("没有选中的歌单");
        } else {
            const std::vector<const StoredSong*> coverSongs = currentSongs();
            if (coverSongSelectedId_ < 0) {
                for (const StoredSong* song : coverSongs) {
                    if (!song->coverUrl.empty()) {
                        coverSongSelectedId_ = song->id;
                        break;
                    }
                }
            }
            ImGui::TextUnformatted("选择一首歌，用它的视频封面作为歌单封面：");
            ImGui::Spacing();

            // 左侧：带缩略图的歌曲列表
            ImGui::BeginChild("##cover_song_list", ImVec2(420.0f, 320.0f), ImGuiChildFlags_Borders);
            const float rowHeight = 52.0f;
            ImGui::GetWindowDrawList();
            for (const StoredSong* song : coverSongs) {
                if (song->coverUrl.empty()) continue;
                ImGui::PushID((int)song->id);
                const ImVec2 rowPos = ImGui::GetCursorScreenPos();
                const bool selected = song->id == coverSongSelectedId_;
                if (ImGui::Selectable("##cover_row", selected, ImGuiSelectableFlags_None,
                                      ImVec2(0.0f, rowHeight))) {
                    coverSongSelectedId_ = song->id;
                }
                Ui::CoverImage(song->title, ImVec2(rowPos.x + 4.0f, rowPos.y + 8.0f), 36.0f, 6.0f,
                               song->coverUrl, "");
                Ui::TextEllipsis(song->title, 340.0f, Ui::GetFonts().body,
                             selected ? Ui::Colors::Text : Ui::Colors::Text2,
                             ImVec2(rowPos.x + 50.0f, rowPos.y + 16.0f));
                ImGui::PopID();
            }
            ImGui::EndChild();

            // 右侧：选中歌曲的封面大图预览
            ImGui::SameLine();
            ImGui::BeginGroup();
            ImGui::TextUnformatted("封面预览");
            const StoredSong* selectedSong = nullptr;
            for (const StoredSong* song : coverSongs) {
                if (song->id == coverSongSelectedId_) {
                    selectedSong = song;
                    break;
                }
            }
            const ImVec2 previewPos = ImGui::GetCursorScreenPos();
            const float previewSize = 220.0f;
            if (selectedSong != nullptr && !selectedSong->coverUrl.empty()) {
                Ui::CoverImage(selectedSong->title, previewPos, previewSize, 12.0f,
                               selectedSong->coverUrl, "");
            } else {
                ImGui::GetWindowDrawList()->AddRectFilled(
                    previewPos, ImVec2(previewPos.x + previewSize, previewPos.y + previewSize),
                    Ui::Colors::TagBg, 12.0f);
                ImGui::GetWindowDrawList()->AddText(
                    Ui::GetFonts().small, 15.0f,
                    ImVec2(previewPos.x + previewSize * 0.5f - 30.0f, previewPos.y + 100.0f),
                    Ui::Colors::Text3, "暂无封面");
            }
            ImGui::Dummy(ImVec2(previewSize, previewSize));
            ImGui::EndGroup();

            ImGui::Spacing();
            int missingCovers = 0;
            for (const StoredSong* song : coverSongs) {
                if (song->bvid.empty()) continue;
                if (song->coverUrl.empty()) ++missingCovers;
            }
            if (missingCovers > 0) {
                // 老版本分享导入没写 coverUrl，这里给一次补全入口
                if (ImGui::Button("补全缺失封面", ImVec2(140.0f, 32.0f))) {
                    backfillMissingCovers();
                }
                ImGui::SameLine();
                ImGui::TextDisabled("%d 首还没有封面（取一次视频信息后就有了）", missingCovers);
                ImGui::Spacing();
            }
            long long applySongId = -1;
            if (selectedSong != nullptr) {
                ImGui::TextDisabled("已选：%s", Ui::DisplayText(selectedSong->title).c_str());
            }
            if (ImGui::Button("应用封面", ImVec2(140.0f, 32.0f))) {
                applySongId = coverSongSelectedId_;
            }
            ImGui::SameLine();
            if (ImGui::Button("取消", ImVec2(110.0f, 32.0f))) {
                coverSongDialogRequested_ = false;
                ImGui::CloseCurrentPopup();
            }
            if (applySongId >= 0) {
                for (const StoredSong* song : coverSongs) {
                    if (song->id != applySongId) continue;
                    pushUndo("更换歌单封面");
                    store_.setPlaylistCover(playlist->id, song->coverUrl, "");
                    break;
                }
                coverSongDialogRequested_ = false;
                ImGui::CloseCurrentPopup();
            }
        }
        if (currentPlaylist() == nullptr) {
            ImGui::Spacing();
            if (ImGui::Button("关闭", ImVec2(110.0f, 32.0f))) {
                coverSongDialogRequested_ = false;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }

    // ---- 播放缓存设置 ----
    if (cacheSettingsDialogRequested_) ImGui::OpenPopup("播放缓存");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("播放缓存", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!cacheSettingsDialogRequested_) ImGui::CloseCurrentPopup();
        ImGui::TextUnformatted("拖动进度条后多久能听到声音，取决于网络缓存范围：");
        ImGui::TextDisabled("缓存越大越抗卡顿，但 seek 后重新出声越慢；下一首 / 重新播放后生效。");
        ImGui::Spacing();
        const int options[] = {2, 5, 10, 20};
        const int previous = networkCacheSeconds_;
        for (int seconds : options) {
            const bool selected = networkCacheSeconds_ == seconds;
            const std::string label = "缓存 " + std::to_string(seconds) + " 秒" +
                                      (seconds == 5 ? "（推荐）" : "");
            if (ImGui::Selectable(label.c_str(), selected)) {
                networkCacheSeconds_ = seconds;
                engine_.setNetworkCacheMs(seconds * 1000);
                bili_.setSetting("audio.network_cache", std::to_string(seconds));
                setStatus("播放缓存：" + std::to_string(seconds) + " 秒（下一首 / 重新播放生效）");
                cacheSettingsDialogRequested_ = false;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::Spacing();
        ImGui::TextUnformatted("整首缓存");
        bool fullCache = fullCacheEnabled_;
        if (ImGui::Checkbox("播放时自动缓存整首 + 预取下一首（推荐）", &fullCache)) {
            fullCacheEnabled_ = fullCache;
            bili_.setSetting("audio.full_cache", fullCache ? "1" : "0");
            if (fullCache) prefetchNextSongCache();
        }
        ImGui::TextDisabled("缓存完成后拖动进度条即时响应；文件在 %USERPROFILE%\\.bilimusic\\cache");
        const bool hasCurrentSong = !curBvid_.empty() && curCid_ > 0;
        const bool currentCached =
            hasCurrentSong && cacheFileUsable(playbackCacheFile(curBvid_, qualityId_));
        const bool currentCaching = cachingSongs_.count(playingSongId_) != 0;
        if (hasCurrentSong) {
            ImGui::TextDisabled(currentCached ? "当前曲目：已缓存整首"
                                              : (currentCaching ? "当前曲目：正在缓存…"
                                                                : "当前曲目：未缓存"));
        } else {
            ImGui::TextDisabled("当前没有正在播放的歌曲（本地文件无需缓存）");
        }
        ImGui::BeginDisabled(!hasCurrentSong || currentCached || currentCaching);
        if (ImGui::Button("立即缓存整首当前曲目", ImVec2(210.0f, 32.0f)) && hasCurrentSong) {
            startCacheDownload(playingSongId_, curBvid_, curCid_, qualityId_, playingTitle_, true);
        }
        ImGui::EndDisabled();
        if (currentCached) {
            ImGui::SameLine();
            ImGui::TextDisabled("（本地播放，拖动进度条即时响应）");
        }
        ImGui::Spacing();
        if (ImGui::Button("清除播放缓存", ImVec2(140.0f, 32.0f))) {
            clearPlaybackCache();
        }
        ImGui::SameLine();
        if (currentIsOnline_ && !curBvid_.empty() && curCid_ > 0) {
            if (ImGui::Button("重新加载当前曲目", ImVec2(160.0f, 32.0f))) {
                pendingSeekMs_ = positionMs_;
                cacheSettingsDialogRequested_ = false;
                ImGui::CloseCurrentPopup();
                startOnlinePlayFor(playingSongId_, curBvid_, curCid_, playingTitle_, playingArtist_);
            }
            ImGui::SameLine();
        }
        if (ImGui::Button("关闭", ImVec2(110.0f, 32.0f))) {
            cacheSettingsDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        (void)previous;
        ImGui::EndPopup();
    }

    // ---- 游戏内放歌（虚拟麦克风 BILIMUSIC）----
    if (gameVoiceDialogRequested_) ImGui::OpenPopup("游戏内放歌");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("游戏内放歌", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!gameVoiceDialogRequested_) ImGui::CloseCurrentPopup();
        refreshGameVoiceState(false);
        // 主体放进限高滚动区，底部操作按钮固定在滚动区外：窗口较矮或选了“主麦+音乐”时也不会被截掉。
        const float voiceBodyHeight =
            std::min(500.0f, std::max(240.0f, ImGui::GetIO().DisplaySize.y - 220.0f));
        ImGui::BeginChild("##gamevoice_scroll", ImVec2(620.0f, voiceBodyHeight), ImGuiChildFlags_None, 0);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 596.0f);
        ImGui::TextWrapped("把 BiliMusic 的音乐（以及可选的主麦声音）混成一个虚拟麦克风，队友在无畏契约 / QQ / 微信通话里就能听到。");
        ImGui::Spacing();
        const bool cableReady = gameVoiceCable_.renderPresent && gameVoiceCable_.capturePresent;
        if (!cableReady) {
            ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.35f, 1.0f), "未检测到 VB-CABLE 虚拟声卡");
            ImGui::TextWrapped("BiliMusic 需要 VB-CABLE 提供虚拟声卡：音乐与主麦由 BiliMusic 自己混音，再通过它交给游戏。首次安装驱动需要管理员授权，装完需要重启电脑。");
            ImGui::Spacing();
            if (ImGui::Button("安装 VB-CABLE 虚拟声卡…", ImVec2(240.0f, 34.0f))) launchVirtualCableInstaller();
            ImGui::SameLine();
            if (ImGui::Button("刷新状态", ImVec2(110.0f, 34.0f))) refreshGameVoiceState(true);
        } else {
            const bool named = gameVoiceCable_.captureName.find("BILIMUSIC") != std::string::npos;
            ImGui::TextColored(ImVec4(0.52f, 0.86f, 0.60f, 1.0f), "虚拟声卡就绪");
            ImGui::TextDisabled("播放端点：%s", Ui::DisplayText(gameVoiceCable_.renderName).c_str());
            if (named) {
                ImGui::TextDisabled("虚拟麦克风：%s", Ui::DisplayText(gameVoiceCable_.captureName).c_str());
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.72f, 0.35f, 1.0f), "虚拟麦克风当前名称：%s", Ui::DisplayText(gameVoiceCable_.captureName).c_str());
                ImGui::TextWrapped("建议改名为 BILIMUSIC，方便在游戏 / QQ / 微信的麦克风列表里一眼认出。改名只影响这个虚拟麦克风的显示名，不影响 VB-CABLE 本体。");
                if (ImGui::Button("把虚拟麦克风改名为 BILIMUSIC…", ImVec2(290.0f, 32.0f))) renameVirtualMicToBilimusic();
                ImGui::SameLine();
                ImGui::TextDisabled("需要管理员授权");
            }
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::BeginDisabled(!cableReady && !gameVoiceEnabled_);
        if (ImGui::Button(gameVoiceEnabled_ ? "关闭游戏内放歌" : "开启游戏内放歌", ImVec2(200.0f, 36.0f))) {
            setGameVoiceEnabled(!gameVoiceEnabled_);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (gameVoiceEnabled_) {
            ImGui::TextColored(ImVec4(0.52f, 0.86f, 0.60f, 1.0f), "正在输出（虚拟麦克风 BILIMUSIC）");
        } else {
            ImGui::TextDisabled(cableReady ? "当前未开启" : "需要先安装虚拟声卡");
        }
        ImGui::Spacing();
        int mode = gameVoiceMixMic_ ? 1 : 0;
        ImGui::RadioButton("只放歌：队友只听到音乐（不打开主麦）", &mode, 0);
        ImGui::RadioButton("主麦 + 音乐：队友同时听到你说话和音乐", &mode, 1);
        if ((mode == 1) != gameVoiceMixMic_) {
            gameVoiceMixMic_ = (mode == 1);
            bili_.setSetting("gameVoice.mixMic", gameVoiceMixMic_ ? "1" : "0");
            if (gameVoiceEnabled_) reconfigureGameVoice();
        }
        if (gameVoiceMixMic_) {
            std::string currentLabel = "系统默认麦克风（通信设备）";
            if (!gameVoiceMicDevice_.empty()) {
                bool found = false;
                for (const auto& dev : gameVoiceMics_) {
                    if (dev.id == gameVoiceMicDevice_) { currentLabel = dev.name; found = true; break; }
                }
                if (!found) currentLabel = "已保存的麦克风（当前不可用）";
            }
            ImGui::SetNextItemWidth(420.0f);
            if (ImGui::BeginCombo("主麦克风", Ui::DisplayText(currentLabel).c_str())) {
                bool changed = false;
                std::string chosen = gameVoiceMicDevice_;
                if (ImGui::Selectable("系统默认麦克风（通信设备）", gameVoiceMicDevice_.empty())) {
                    chosen.clear();
                    changed = true;
                }
                for (const auto& dev : gameVoiceMics_) {
                    const std::string label = Ui::DisplayText(dev.name) + "##" + dev.id;
                    if (ImGui::Selectable(label.c_str(), dev.id == gameVoiceMicDevice_)) {
                        chosen = dev.id;
                        changed = true;
                    }
                }
                ImGui::EndCombo();
                if (changed && chosen != gameVoiceMicDevice_) {
                    gameVoiceMicDevice_ = chosen;
                    bili_.setSetting("gameVoice.micDevice", chosen);
                    if (gameVoiceEnabled_) reconfigureGameVoice();
                }
            }
            ImGui::TextDisabled("主麦是共享采集，不会独占；切换主麦或模式会重新加载当前曲目。");
        }
        int musicValue = gameVoiceMusicVolume_;
        ImGui::SetNextItemWidth(380.0f);
        if (ImGui::SliderInt("游戏内音乐音量", &musicValue, 0, 100, "%d%%")) {
            gameVoiceMusicVolume_ = musicValue;
            gameVoice_.setMusicPercent(gameVoiceMusicVolume_);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            bili_.setSetting("gameVoice.musicVolume", std::to_string(gameVoiceMusicVolume_));
        }
        int micValue = gameVoiceMicVolume_;
        ImGui::SetNextItemWidth(380.0f);
        if (ImGui::SliderInt("主麦音量（发给队友）", &micValue, 0, 100, "%d%%")) {
            gameVoiceMicVolume_ = micValue;
            gameVoice_.setMicPercent(gameVoiceMicVolume_);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            bili_.setSetting("gameVoice.micVolume", std::to_string(gameVoiceMicVolume_));
        }
        ImGui::TextWrapped("「游戏内音乐音量」只决定队友听到的音乐多大；BiliMusic 主音量只影响你耳机里的声音。主麦音量只影响发给队友的说话声。");
        ImGui::Spacing();
        if (!gameVoiceError_.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.45f, 0.45f, 1.0f));
            ImGui::TextWrapped("%s", gameVoiceError_.c_str());
            ImGui::PopStyleColor();
        }
        if (!gameVoiceNotice_.empty()) {
            ImGui::TextWrapped("%s", gameVoiceNotice_.c_str());
        }
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::TextWrapped("使用：开启后，在无畏契约 / QQ / 微信通话的语音设置里把「麦克风」选为 BILIMUSIC（完整名称通常显示为 BILIMUSIC (VB-Audio Virtual Cable)）。打开本功能期间，实际使用的是 BiliMusic 在后台采集的实体主麦（如果选了主麦 + 音乐）；其他软件仍可正常使用实体主麦。");
        ImGui::TextWrapped("不需要时：关闭本功能即可停止采集与虚拟输出；虚拟声卡驱动可通过随包的 VB-CABLE 官方卸载程序卸载（管理员，卸载后重启）。");
        ImGui::TextWrapped("虚拟声卡由 VB-Audio 的 VB-CABLE 提供（www.vb-cable.com），是捐赠制软件，欢迎前往官网支持；BiliMusic 只负责内置混音与配置，不会录制游戏或系统其他声音。");
        ImGui::Spacing();
        ImGui::PopTextWrapPos();
        ImGui::EndChild();
        ImGui::Spacing();
        if (ImGui::Button("VB-CABLE 官网 / 捐赠", ImVec2(180.0f, 30.0f))) openVbCableWebsite();
        ImGui::SameLine();
        if (ImGui::Button("刷新状态", ImVec2(100.0f, 30.0f))) refreshGameVoiceState(true);
        ImGui::SameLine();
        if (ImGui::Button("关闭", ImVec2(90.0f, 30.0f))) {
            gameVoiceDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // ---- 下载确认 ----
    if (downloadDialogRequested_) ImGui::OpenPopup("下载歌曲");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("下载歌曲", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!downloadDialogRequested_) ImGui::CloseCurrentPopup();
        const StoredSong* song = findSong(downloadSongId_);
        const std::string title = song != nullptr ? song->title : std::string("当前曲目");
        ImGui::Text("确定下载《%s》？", title.c_str());
        ImGui::Spacing();
        ImGui::TextDisabled("保存到 %s\\downloads，下载完成后写回曲目，可离线播放。",
                            wideToUtf8(LibraryStore::dataDir()).c_str());
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.18f, 0.18f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.24f, 0.24f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.60f, 0.14f, 0.14f, 1.0f));
        if (ImGui::Button("下载", ImVec2(120.0f, 32.0f))) {
            downloadDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
            beginDownload(downloadSongId_);
        }
        ImGui::PopStyleColor(3);
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::Hover));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::Active));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::Active));
        if (ImGui::Button("取消", ImVec2(120.0f, 32.0f))) {
            downloadDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(3);
        ImGui::EndPopup();
    }

    // ---- 分享歌单（bm://pl/v1/…）----
    if (shareLinkDialogRequested_) ImGui::OpenPopup("分享歌单");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("分享歌单", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!shareLinkDialogRequested_) ImGui::CloseCurrentPopup();
        ImGui::TextUnformatted("把这串链接发到另一台设备，在「粘贴链接」里粘贴即可导入整个歌单。");
        ImGui::TextDisabled("链接里只有标题和 BV 号，导入端再逐首取信息；不经过任何服务器。");
        ImGui::Spacing();
        static char shareBuffer[8192];
        std::snprintf(shareBuffer, sizeof(shareBuffer), "%s", shareLinkText_.c_str());
        ImGui::SetNextItemWidth(560.0f);
        ImGui::InputText("##share_link_text", shareBuffer, sizeof(shareBuffer),
                         ImGuiInputTextFlags_ReadOnly);
        ImGui::Spacing();
        if (ImGui::Button("复制链接", ImVec2(140.0f, 32.0f))) {
            ImGui::SetClipboardText(shareLinkText_.c_str());
            setStatus("已复制分享链接");
        }
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::Hover));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::Active));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::Active));
        if (ImGui::Button("关闭", ImVec2(110.0f, 32.0f))) {
            shareLinkDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(3);
        ImGui::EndPopup();
    }

    // ---- 设置 ----
    if (settingsDialogRequested_) ImGui::OpenPopup("设置");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("设置", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!settingsDialogRequested_) ImGui::CloseCurrentPopup();
        const std::string dataDir = wideToUtf8(LibraryStore::dataDir());
        ImGui::Text("bilimusic v%s", BILIMUSIC_VERSION);
        ImGui::TextDisabled("数据目录：%s", dataDir.c_str());
        ImGui::Spacing();
        ImGui::TextUnformatted("背景（主界面与正在播放页）");
        static const char* kBgKeys[] = {"silk", "mist", "aurora", "wallpaper", "image", "we"};
        static const char* kBgNames[] = {"丝绸（封面取色）", "烟雾（封面取色）", "极光（封面取色）",
                                        "桌面壁纸", "本地图片", "Wallpaper Engine 壁纸…"};
        int bgIndex = 0;
        for (int i = 0; i < 6; ++i) {
            if (backgroundMode_ == kBgKeys[i]) { bgIndex = i; break; }
        }
        const char* bgPreviewName = (bgIndex == 5 && backgroundMode_ == "we") ? "Wallpaper Engine 壁纸"
                                                                              : kBgNames[bgIndex];
        ImGui::SetNextItemWidth(250.0f);
        if (ImGui::BeginCombo("##background_mode", bgPreviewName)) {
            for (int i = 0; i < 6; ++i) {
                const bool selected = i == bgIndex;
                if (ImGui::Selectable(kBgNames[i], selected)) {
                    if (i == 4) {
                        if (backgroundImagePath_.empty()) pickBackgroundImage();
                        else setBackgroundMode("image");
                    } else if (i == 5) {
                        // 打开本机 WE 壁纸库；选定后才切换到 we 模式
                        settingsDialogRequested_ = false;
                        ImGui::CloseCurrentPopup();
                        openWePicker();
                    } else {
                        setBackgroundMode(kBgKeys[i]);
                    }
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("选择图片…", ImVec2(111.0f, 0.0f))) pickBackgroundImage();
        ImGui::SameLine();
        if (ImGui::Button("选择 WE 壁纸…", ImVec2(133.0f, 0.0f))) {
            settingsDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
            openWePicker();
        }
        if (backgroundMode_ == "image") {
            if (backgroundImagePath_.empty()) {
                ImGui::TextDisabled("还没有选择图片，点击「选择图片…」");
            } else {
                const std::string fileName = pathToUtf8(std::filesystem::path(utf8ToWide(backgroundImagePath_)).filename());
                ImGui::TextDisabled("当前图片：%s", fileName.c_str());
            }
        } else if (backgroundMode_ == "we") {
            const Ui::WeWallpaperEntry* cur = Ui::FindWeWallpaper(weWallpaperPath_);
            if (weWallpaperPath_.empty()) {
                ImGui::TextDisabled("还没有选择 Wallpaper Engine 壁纸，点击「选择 WE 壁纸…」");
            } else if (cur != nullptr) {
                ImGui::TextDisabled("当前 WE 壁纸：%s（%s）", cur->title.c_str(),
                                    Ui::WeWallpaperTypeLabel(cur->type).c_str());
            } else {
                ImGui::TextDisabled("当前 WE 壁纸已不可用，将回退封面氛围；点击「选择 WE 壁纸…」重新选择");
            }
        } else if (backgroundMode_ == "wallpaper") {
            ImGui::TextDisabled("跟随当前 Windows 桌面壁纸；Wallpaper Engine 设置的壁纸会取其静态覆盖图");
        } else {
            ImGui::TextDisabled("丝绸/烟雾/极光会从当前封面提取主色，并随歌曲变化");
        }
        ImGui::Spacing();
        drawWePerformanceSelector();
        ImGui::Spacing();
        drawTitleMarqueeOption();
        ImGui::Spacing();
        if (ImGui::Button("打开数据目录", ImVec2(150.0f, 32.0f))) openDataFolder();
        ImGui::SameLine();
        if (ImGui::Button("播放缓存设置…", ImVec2(150.0f, 32.0f))) {
            settingsDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
            cacheSettingsDialogRequested_ = true;
        }
        if (ImGui::Button("打开日志目录", ImVec2(150.0f, 32.0f))) openDataFolder();
        ImGui::SameLine();
        ImGui::TextDisabled("日志实时写入 · 10 个文件 × 1 MiB 自动轮转");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        ImGui::TextDisabled("卸载只删除程序本体；歌单 / 登录 / 缓存是否保留，在下一步里选。");
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.18f, 0.18f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.24f, 0.24f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.60f, 0.14f, 0.14f, 1.0f));
        if (ImGui::Button("卸载 bilimusic…", ImVec2(170.0f, 32.0f))) {
            settingsDialogRequested_ = false;
            uninstallDialogRequested_ = true;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(3);
        ImGui::SameLine();
        // 关闭用中性色，和红色的「卸载」区分开
        ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::Hover));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::Active));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::Active));
        if (ImGui::Button("关闭", ImVec2(110.0f, 32.0f))) {
            settingsDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(3);
        ImGui::EndPopup();
    }

    // ---- 卸载确认（可选是否保留歌单 / 登录）----
    if (uninstallDialogRequested_) ImGui::OpenPopup("卸载 bilimusic");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("卸载 bilimusic", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!uninstallDialogRequested_) ImGui::CloseCurrentPopup();
        const std::string dataDir = wideToUtf8(LibraryStore::dataDir());
        ImGui::TextUnformatted("确定要卸载 bilimusic 吗？程序会立即退出，随后删除安装目录。");
        ImGui::Spacing();
        bool keep = uninstallKeepData_;
        if (ImGui::Checkbox("保留歌单与登录信息（推荐）", &keep)) uninstallKeepData_ = keep;
        if (uninstallKeepData_) {
            ImGui::TextDisabled("保留：%s 原样不动，重装后歌单 / 登录 / 缓存 / 下载都在。",
                                dataDir.c_str());
        } else {
            ImGui::TextDisabled("不保留：会连 %s 一起删掉（歌单、登录、缓存、下载全部清空）。",
                                dataDir.c_str());
        }
        ImGui::Spacing();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.72f, 0.18f, 0.18f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.86f, 0.24f, 0.24f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.60f, 0.14f, 0.14f, 1.0f));
        if (ImGui::Button("卸载", ImVec2(120.0f, 32.0f))) performUninstall(uninstallKeepData_);
        ImGui::PopStyleColor(3);
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::Hover));
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::Active));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::Active));
        if (ImGui::Button("取消", ImVec2(120.0f, 32.0f))) {
            uninstallDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::PopStyleColor(3);
        ImGui::EndPopup();
    }

    // ---- 定时关闭 ----
    if (sleepDialogRequested_) ImGui::OpenPopup("定时关闭");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("定时关闭", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!sleepDialogRequested_) ImGui::CloseCurrentPopup();
        if (sleepTimerActive_) {
            const uint64_t nowTick = GetTickCount64();
            const uint64_t remainingMs =
                sleepTimerEndTick_ > nowTick ? sleepTimerEndTick_ - nowTick : 0;
            ImGui::Text("将在约 %d 分钟后暂停播放", (int)((remainingMs + 59999) / 60000));
        } else {
            ImGui::TextUnformatted("选择多久后暂停播放：");
        }
        ImGui::Spacing();
        const int minuteOptions[] = {15, 30, 60, 90, 120};
        for (int i = 0; i < 5; ++i) {
            const std::string label = std::to_string(minuteOptions[i]) + " 分钟";
            if (ImGui::Button(label.c_str(), ImVec2(120.0f, 32.0f))) {
                startSleepTimer(minuteOptions[i]);
                sleepDialogRequested_ = false;
                ImGui::CloseCurrentPopup();
            }
            if (i % 3 != 2) ImGui::SameLine();
        }
        ImGui::Spacing();
        if (sleepTimerActive_ && ImGui::Button("取消定时", ImVec2(120.0f, 32.0f))) {
            cancelSleepTimer();
        }
        if (sleepTimerActive_) ImGui::SameLine();
        if (ImGui::Button("关闭", ImVec2(120.0f, 32.0f))) {
            sleepDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    // ---- 播放队列 ----
    if (queueDialogRequested_) ImGui::OpenPopup("播放队列");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("播放队列", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!queueDialogRequested_) ImGui::CloseCurrentPopup();
        const std::vector<const StoredSong*> queueSongs = currentSongs();
        const StoredPlaylist* queuePlaylist = currentPlaylist();
        ImGui::Text("当前歌单：%s · %d 首",
                    queuePlaylist != nullptr ? Ui::DisplayText(queuePlaylist->title).c_str() : "-",
                    (int)queueSongs.size());
        long long pendingQueueSong = -1;
        ImGui::BeginChild("##queue_list", ImVec2(460.0f, 320.0f), ImGuiChildFlags_Borders);
        for (size_t i = 0; i < queueSongs.size(); ++i) {
            const StoredSong& queueSong = *queueSongs[i];
            const bool isCurrent = queueSong.id == playingSongId_;
            std::string label = std::to_string(i + 1) + ". " + Ui::DisplayText(queueSong.title);
            if (isCurrent) label = "▶ " + label;
            if (ImGui::Selectable(label.c_str(), isCurrent)) pendingQueueSong = queueSong.id;
        }
        ImGui::EndChild();
        ImGui::Spacing();
        if (ImGui::Button("关闭", ImVec2(110.0f, 32.0f))) {
            queueDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        if (pendingQueueSong >= 0) playSongFromUser(pendingQueueSong);
        ImGui::EndPopup();
    }

    // ---- 输出设备 ----
    if (outputDeviceDialogRequested_) ImGui::OpenPopup("输出设备");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("输出设备", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!outputDeviceDialogRequested_) ImGui::CloseCurrentPopup();
        ImGui::TextUnformatted("选择音频输出设备（切换后立即生效，会从当前位置续播）：");
        // 每 1 秒查一次「本进程会话实际挂在哪个设备」，把真实路由显示出来（和选择项对比）
        if (outputDeviceDialogRequested_ &&
            GetTickCount64() - deviceInUseTick_ >= 500) {
            deviceInUseTick_ = GetTickCount64();
            deviceInUseId_ = engine_.outputDeviceInUse();
        }
        {
            std::string inUseName = "系统默认设备";
            if (!deviceInUseId_.empty()) {
                inUseName = deviceInUseId_;
                for (const auto& device : outputDevices_) {
                    if (device.first == deviceInUseId_) inUseName = device.second;
                }
            }
            const bool matched = selectedOutputDeviceId_.empty()
                                     ? deviceInUseId_.empty()
                                     : (engine_.outputDeviceConfirmed() ||
                                        deviceInUseId_ == selectedOutputDeviceId_);
            if (deviceInUseId_.empty() && !engine_.outputDeviceConfirmed()) {
                ImGui::TextDisabled("当前实际输出：还没出声（播放一首歌后这里会显示真实设备）");
            } else {
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(matched ? Ui::Colors::Text
                                                                         : Ui::Colors::Brand),
                                   "当前实际输出：%s  %s", Ui::DisplayText(inUseName).c_str(),
                                   matched ? "（已生效）" : "（未生效，正在重试）");
            }
        }
        ImGui::Spacing();
        bool pendingChosen = false;
        std::string pendingDeviceId;
        ImGui::BeginChild("##output_list", ImVec2(460.0f, 240.0f), ImGuiChildFlags_Borders);
        if (ImGui::Selectable("默认设备（系统）", selectedOutputDeviceId_.empty())) {
            pendingChosen = true;
            pendingDeviceId.clear();
        }
        for (const auto& device : outputDevices_) {
            const bool selected = device.first == selectedOutputDeviceId_;
            if (ImGui::Selectable(Ui::DisplayText(device.second).c_str(), selected)) {
                pendingChosen = true;
                pendingDeviceId = device.first;
            }
        }
        ImGui::EndChild();
        ImGui::Spacing();
        if (ImGui::Button("刷新", ImVec2(110.0f, 32.0f))) refreshOutputDevices();
        ImGui::SameLine();
        if (ImGui::Button("关闭", ImVec2(110.0f, 32.0f))) {
            outputDeviceDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        if (pendingChosen) applyOutputDevice(pendingDeviceId);
        ImGui::EndPopup();
    }

    // ---- 收藏夹选择 ----
    if (favFolderDialogRequested_) ImGui::OpenPopup("选择收藏夹");
    ImGui::SetNextWindowPos(center, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("选择收藏夹", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!favFolderDialogRequested_) ImGui::CloseCurrentPopup();
        if (favFoldersLoading_) {
            ImGui::TextUnformatted("正在获取收藏夹列表…");
        } else if (favFolders_.empty()) {
            ImGui::TextDisabled("没有拿到收藏夹（确认已登录且账号里有收藏夹）");
        } else {
            ImGui::TextUnformatted("选择一个收藏夹导入：");
            ImGui::BeginChild("##fav_list", ImVec2(420.0f, 260.0f), ImGuiChildFlags_Borders);
            for (const bili::FavFolder& folder : favFolders_) {
                const std::string label =
                    Ui::DisplayText(folder.title) + "  (" + std::to_string(folder.mediaCount) + " 首)";
                if (ImGui::Selectable(label.c_str())) {
                    favFolderDialogRequested_ = false;
                    ImportContext context;
                    context.title = folder.title;
                    context.sourceType = "FAV";
                    context.sourceTitle = folder.title;
                    context.folderId = folder.id;
                    ImGui::CloseCurrentPopup();
                    beginImport(context);
                }
            }
            ImGui::EndChild();
        }
        ImGui::Spacing();
        if (importRunning_) ImGui::TextDisabled("%s", importProgressText_.c_str());
        if (ImGui::Button("刷新", ImVec2(110.0f, 32.0f))) {
            favFoldersLoading_ = true;
            favFolders_.clear();
            std::thread([this]() {
                std::string error;
                std::vector<bili::FavFolder> folders = bili_.favFolders(accountId_, &error);
                AsyncEvent event;
                event.kind = AsyncEvent::Kind::FavFolders;
                event.ok = error.empty();
                event.message = error;
                event.favFolders = std::move(folders);
                postAsync(std::move(event));
            }).detach();
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(110.0f, 32.0f))) {
            favFolderDialogRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
}

void App::drawDialogs() {
    const ImVec2 display = ImGui::GetIO().DisplaySize;
    const bool escapePressed = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    ImGui::PushStyleColor(ImGuiCol_Text, Ui::Vec4(Ui::Colors::Text));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, Ui::Vec4(Ui::Colors::Text2));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, Ui::Vec4(Ui::Colors::Dialog));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, Ui::Vec4(Ui::Colors::Dialog));
    // 细高光边线 + 中性玻璃按钮（危险操作仍由各弹窗显式推红色）
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.20f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Ui::Vec4(Ui::Colors::TagBg));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, Ui::Vec4(Ui::Colors::Hover));
    ImGui::PushStyleColor(ImGuiCol_Button, Ui::Vec4(Ui::Colors::Hover));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, Ui::Vec4(Ui::Colors::Active));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20.0f, 18.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupBorderSize, 1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f, 10.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 8.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    if (linkDialogRequested_) {
        ImGui::OpenPopup("播放链接");
        linkDialogRequested_ = false;
        autoFillLinkFromClipboard();
    }
    if (loginDialogRequested_) {
        ImGui::OpenPopup("登录 B 站");
        loginDialogRequested_ = false;
        loginTabQr_ = true;
        startQrLogin();
    }

    if (ImGui::BeginPopupModal("播放链接", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("粘贴 B 站视频链接 / BV 号，或歌单分享码（bm://pl/v1/…）：");
        ImGui::SetNextItemWidth(520.0f);
        if (ImGui::InputText("##link", linkInput_, sizeof(linkInput_))) {
            // 用户手动改过输入：之后到达的短链解析结果不再覆盖它
            linkAutoText_.clear();
            linkDialogHint_.clear();
            linkDialogHintError_ = false;
        }
        if (!linkDialogHint_.empty()) {
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 520.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, Ui::Vec4(linkDialogHintError_ ? IM_COL32(0xF2, 0x6B, 0x6B, 255) : Ui::Colors::Text2));
            ImGui::TextUnformatted(linkDialogHint_.c_str());
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
        }
        ImGui::Spacing();
        if (ImGui::Button("播放", ImVec2(110.0f, 32.0f))) {
            const std::string input = linkInput_;
            if (!input.empty()) {
                startPastePlay(input);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("添加到歌单", ImVec2(140.0f, 32.0f))) {
            const std::string input = linkInput_;
            if (!input.empty()) {
                startAddSongToPlaylist(input);
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(110.0f, 32.0f)) || escapePressed) ImGui::CloseCurrentPopup();
        const StoredPlaylist* target = currentPlaylist();
        if (target != nullptr) {
            ImGui::TextDisabled("「添加到歌单」会把它加到当前歌单：%s",
                                Ui::DisplayText(target->title).c_str());
        } else {
            ImGui::TextDisabled("「添加到歌单」需要先在左侧选一个歌单");
        }
        ImGui::EndPopup();
    }

    ImGui::SetNextWindowPos(ImVec2(display.x * 0.5f, display.y * 0.5f), ImGuiCond_Appearing,
                            ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("登录 B 站", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (qrCloseRequested_) {
            qrCloseRequested_ = false;
            ImGui::CloseCurrentPopup();
        }
        // Tab 切换
        if (ImGui::Selectable("扫码登录", loginTabQr_, 0, ImVec2(110.0f, 30.0f))) {
            if (!loginTabQr_) {
                loginTabQr_ = true;
                startQrLogin();
            }
        }
        ImGui::SameLine();
        if (ImGui::Selectable("粘贴 Cookie", !loginTabQr_, 0, ImVec2(120.0f, 30.0f))) {
            if (loginTabQr_) {
                loginTabQr_ = false;
                cancelQrLogin();
            }
        }
        ImGui::Separator();

        if (loginTabQr_) {
            ImGui::TextUnformatted("用 B 站手机 App 扫下面的二维码：");
            const float qrTarget = 200.0f;
            const float box = qrTarget + 24.0f;
            const ImVec2 qrOrigin = ImGui::GetCursorScreenPos();
            const ImVec2 qrTopLeft(qrOrigin.x + 12.0f, qrOrigin.y + 12.0f);
            ImGui::Dummy(ImVec2(box, box));
            if (qrMatrix_.valid()) {
                drawQrCode(qrMatrix_, qrTopLeft, qrTarget);
            } else {
                ImGui::SetCursorScreenPos(ImVec2(qrTopLeft.x + 20.0f, qrTopLeft.y + qrTarget * 0.5f - 10.0f));
                ImGui::TextDisabled("%s", qrMessage_.empty() ? "正在获取二维码…" : qrMessage_.c_str());
            }
            ImGui::Spacing();
            switch (qrState_) {
                case QrState::Loading:
                    ImGui::TextDisabled("正在获取二维码…");
                    break;
                case QrState::Waiting:
                    ImGui::TextDisabled("等待扫码…（二维码 3 分钟内有效）");
                    break;
                case QrState::Scanned:
                    ImGui::TextColored(ImVec4(0.93f, 0.25f, 0.25f, 1.0f), "已扫码，请在手机上确认登录");
                    break;
                case QrState::Expired:
                    ImGui::TextColored(ImVec4(0.93f, 0.25f, 0.25f, 1.0f), "二维码已过期，请刷新");
                    break;
                case QrState::Success:
                    ImGui::TextColored(ImVec4(0.3f, 0.8f, 0.45f, 1.0f), "登录成功");
                    break;
                default:
                    if (!qrMessage_.empty()) ImGui::TextDisabled("%s", qrMessage_.c_str());
                    break;
            }
            ImGui::Spacing();
            if (ImGui::Button("刷新二维码", ImVec2(120.0f, 32.0f))) startQrLogin();
            ImGui::SameLine();
            if (ImGui::Button("关闭", ImVec2(100.0f, 32.0f)) || escapePressed) ImGui::CloseCurrentPopup();
        } else {
            ImGui::TextUnformatted("浏览器登录 bilibili.com 后，把整段 Cookie 粘贴到这里：");
            ImGui::TextDisabled("格式：SESSDATA=xxx; bili_jct=yyy; DedeUserID=123; ...");
            ImGui::InputTextMultiline("##cookie", cookieInput_, sizeof(cookieInput_),
                                      ImVec2(560.0f, 200.0f));
            ImGui::Spacing();
            if (ImGui::Button("保存并登录", ImVec2(130.0f, 32.0f))) {
                const int count = bili_.importCookieText(cookieInput_);
                if (count > 0) {
                    setStatus("Cookie 已保存，正在验证登录态…");
                    startLoginCheck();
                } else {
                    setStatus("Cookie 解析失败：没找到 key=value", true);
                }
                cookieInput_[0] = '\0';
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("清除登录", ImVec2(110.0f, 32.0f))) {
                bili_.clearCookie();
                accountLoggedIn_ = false;
                accountName_.clear();
                accountId_ = 0;
                setStatus("");
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("关闭", ImVec2(100.0f, 32.0f)) || escapePressed) ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    if (!ImGui::IsPopupOpen("登录 B 站") && qrState_ != QrState::Idle) {
        cancelQrLogin();
    }
    drawM3Dialogs();

    ImGui::PopStyleVar(8);
    ImGui::PopStyleColor(10);
}

void App::draw() {
    ImGuiIO& io = ImGui::GetIO();
    if (!engineInitDone_.load(std::memory_order_acquire)) {
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        dl->AddRectFilled(ImVec2(0.0f, 0.0f), io.DisplaySize, IM_COL32(10, 11, 15, 255));
        const char* msg = "正在启动音频引擎…";
        const ImVec2 ts = ImGui::CalcTextSize(msg);
        dl->AddText(ImVec2((io.DisplaySize.x - ts.x) * 0.5f, (io.DisplaySize.y - ts.y) * 0.5f),
                    IM_COL32(232, 234, 240, 255), msg);
        return;
    }

    // 沉浸模式快捷键（Java 版对齐）：空格 播放/暂停、[ ] 切歌、Esc 退出、F11 全屏切换
    // 注意：此处尚未 Begin 窗口，只能按 AnyPopup 查询（不能用按名字的 IsPopupOpen）
    const bool anyImGuiPopupOpen =
        ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
    if (immersiveOpen_ && !wePickerOpen_ && !backgroundPanelOpen_ && !anyImGuiPopupOpen) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) closeImmersive();
        if (ImGui::IsKeyPressed(ImGuiKey_F11, false)) toggleImmersiveFullscreen();
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) togglePlayback();
        // [ / ] 切歌；← / → 快退/快进 3 秒
        if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket, false)) playPrevious();
        if (ImGui::IsKeyPressed(ImGuiKey_RightBracket, false)) playNext();
        if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false)) seekRelative(-3.0);
        if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_RightArrow, false)) seekRelative(3.0);
        // 快捷键也唤醒沉浸页 UI；F11 全屏会重置输入状态，这里补记一次活动时间
        const ImGuiKey shortcutKeys[] = {ImGuiKey_Escape, ImGuiKey_F11, ImGuiKey_Space,
                                         ImGuiKey_LeftBracket, ImGuiKey_RightBracket,
                                         ImGuiKey_LeftArrow, ImGuiKey_RightArrow};
        for (ImGuiKey key : shortcutKeys) {
            if (ImGui::IsKeyPressed(key, false)) { immersiveLastActivityTick_ = GetTickCount64(); break; }
        }
    }
    // 窗口内快捷键：空格 = 播放/暂停，←/→（或 [ ]）= 切歌，F11 = 全屏
    if (!immersiveOpen_ && ImGui::IsKeyPressed(ImGuiKey_F11, false)) toggleImmersiveFullscreen();
    if (!immersiveOpen_ && io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_B, false)) toggleSidebar();
    // Ctrl+Z 撤销上一步（正在输入文字时让给输入框自己的撤销）
    if (!immersiveOpen_ && io.KeyCtrl && !io.WantTextInput &&
        ImGui::IsKeyPressed(ImGuiKey_Z, false)) {
        undoLastOperation();
    }
    // Ctrl+F：下一帧把焦点给歌单内搜索框。正在输入其它文本时不抢焦点。
    if (!immersiveOpen_ && io.KeyCtrl && !io.WantTextInput && selectedPlaylistId_ >= 0 &&
        ImGui::IsKeyPressed(ImGuiKey_F, false)) {
        playlistSearchFocusPending_ = true;
    }
    // Esc 先退出多选（再按才轮到其它 Esc 行为）；输入框/弹窗中让给它们。
    if (!immersiveOpen_ && selectMode_ && !io.WantTextInput &&
        !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel) &&
        ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        selectMode_ = false;
        selectedSongIds_.clear();
    }
    if (!immersiveOpen_ && !io.WantTextInput && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel)) {
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false)) togglePlayback();
        // [ / ] 切歌；← / → 快退/快进 3 秒
        if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket, false)) playPrevious();
        if (ImGui::IsKeyPressed(ImGuiKey_RightBracket, false)) playNext();
        if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false)) seekRelative(-3.0);
        if (!io.KeyAlt && ImGui::IsKeyPressed(ImGuiKey_RightArrow, false)) seekRelative(3.0);
    }
    const float titleBarHeight = Ui::Dimens::TitleBarHeight;
    const float playerHeight = Ui::Dimens::PlayerHeight;
    const float mainHeight = io.DisplaySize.y - titleBarHeight - playerHeight;
    // 左侧栏折叠/展开的宽度动画（Ctrl+B 或标题栏左侧箭头）
    const float targetSidebarWidth = sidebarCollapsed_ ? 0.0f : (float)Ui::Dimens::SidebarWidth;
    const float sidebarSpeed = 1400.0f * io.DeltaTime;
    if (sidebarAnimWidth_ < targetSidebarWidth) {
        sidebarAnimWidth_ = std::min(targetSidebarWidth, sidebarAnimWidth_ + sidebarSpeed);
    } else {
        sidebarAnimWidth_ = std::max(targetSidebarWidth, sidebarAnimWidth_ - sidebarSpeed);
    }
    const float sidebarWidth = sidebarAnimWidth_;

    const bool inImmersive = immersiveOpen_ || immersiveClosing_;
    if (!inImmersive) {
        // 主界面背景画在所有窗口下面（root 透明后，侧栏/播放条半透明透出背景）
        drawBackgroundLayer(ImGui::GetBackgroundDrawList(), 0.0f, 0.0f, io.DisplaySize.x,
                            io.DisplaySize.y, 1.0f, false);
    }
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    const ImGuiWindowFlags rootFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                       ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                                       ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar |
                                       ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::Begin("##root", nullptr, rootFlags);
    ImGui::PopStyleColor();

    if (inImmersive) {
        drawImmersive();
        ImGui::End();
        return;
    }

    const bool maximized = Ui::WindowIsMaximized(window_);
    ImGui::SetCursorPos(ImVec2(0, 0));
    if (Ui::DrawTitleBar(window_, maximized, sidebarCollapsed_)) toggleSidebar();

    // ---------------- 侧栏 ----------------
    Ui::SidebarActions sidebarActions;
    if (sidebarWidth > 1.0f) {
        ImGui::SetCursorPos(ImVec2(0, titleBarHeight));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.047f, 0.047f, 0.056f, 0.60f));
        ImGui::BeginChild("##sidebar", ImVec2(sidebarWidth, mainHeight), ImGuiChildFlags_None,
                          ImGuiWindowFlags_NoScrollbar);
        ImGui::PopStyleColor();
        Ui::DrawSidebar(store_, selectedPlaylistId_, mainHeight, status_, statusError_,
                        (int)store_.playlists().size(), accountLoggedIn_, accountName_, accountId_,
                        sidebarActionsExpanded_, &sidebarActions);
        ImGui::EndChild();
    }

    // ---------------- 歌单页 ----------------
    ImGui::SetCursorPos(ImVec2(sidebarWidth, titleBarHeight));
    ImGui::BeginChild("##content", ImVec2(io.DisplaySize.x - sidebarWidth, mainHeight),
                      ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar);
    Ui::PlaylistPageActions pageActions;
    Ui::DrawPlaylistPage(store_, currentPlaylist(), visibleSongs(), playingSongId_, selectMode_,
                         selectedSongIds_, io.DisplaySize.x - sidebarWidth, mainHeight, &pageActions,
                         nullptr, false, playlistSearch_, (int)sizeof(playlistSearch_),
                         &playlistSearchFocusPending_);
    // 搜索框内容同步到过滤字符串（空串 = 不过滤）
    if (playlistSearchText_ != playlistSearch_) playlistSearchText_ = playlistSearch_;
    ImGui::EndChild();

    // ---------------- 播放条 ----------------
    ImGui::SetCursorPos(ImVec2(0, io.DisplaySize.y - playerHeight));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.037f, 0.039f, 0.049f, 0.74f));
    ImGui::BeginChild("##playbar", ImVec2(io.DisplaySize.x, playerHeight), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleColor();
    Ui::PlayBarData playBarData;
    playBarData.playing = playing_;
    playBarData.hasMedia = hasMedia_;
    playBarData.positionMs = positionMs_;
    playBarData.durationMs = durationMs_;
    playBarData.volume = volume_;
    playBarData.mode = mode_;
    playBarData.title = playingTitle_.empty() ? "还没有在播放" : playingTitle_;
    playBarData.artist = playingArtist_.empty() ? "选一个歌单，或粘贴 BV 号" : playingArtist_;
    fillSingleCover(findSong(playingSongId_), store_.playlists(), &playBarData.coverUrl,
                    &playBarData.coverPath);
    playBarData.showQuality = currentIsOnline_ || localAudioActive_;
    playBarData.qualityLocal = localAudioActive_ && !currentIsOnline_;
    playBarData.qualityId = qualityId_;
    playBarData.qualityLabel =
        playBarData.qualityLocal ? localAudioLabel_
                                 : qualityNameForId(lastStreamQualityId_ > 0 ? lastStreamQualityId_ : qualityId_);
    playBarData.qualityTooltip = playBarData.qualityLocal ? localAudioTooltip_ : std::string();
    playBarData.playbackRate = playbackRate_;
    playBarData.preservePitch = preservePitch_;
    playBarData.immersive = immersiveOpen_;
    Ui::PlayBarActions playBarActions;
    Ui::DrawPlayBar(playBarData, &playBarActions, io.DisplaySize.x, playerHeight);
    ImGui::EndChild();

    drawDialogs();
    drawWePicker();
    drawBackgroundPanel();

    ImGui::End();

    // ================= 动作分发 =================
    if (sidebarActions.selectPlaylist) selectPlaylist(sidebarActions.playlistId);
    if (sidebarActions.reorderPlaylist && sidebarActions.reorderPlaylistId >= 0) {
        pushUndo("调整歌单顺序");
        if (!store_.movePlaylist(sidebarActions.reorderPlaylistId,
                                 sidebarActions.reorderPlaylistIndex)) {
            undoStack_.pop_back();  // 位置没变：不留下空撤销点
        }
        // 顺序已经在眼前变了，不再发“已调整歌单顺序”的状态回执。
    }
    if (pageActions.undoLast) undoLastOperation();
    if (sidebarActions.createPlaylist) openCreatePlaylistDialog();
    if (sidebarActions.pasteLink) linkDialogRequested_ = true;
    if (sidebarActions.login) loginDialogRequested_ = true;
    if (sidebarActions.logout) {
        bili_.clearCookie();
        accountLoggedIn_ = false;
        accountName_.clear();
        accountId_ = 0;
        setStatus("");
    }
    if (sidebarActions.openNowPlaying) openImmersive();
    if (sidebarActions.openBackgroundPanel) openBackgroundPanel();
    if (sidebarActions.openOutputDevice) {
        refreshOutputDevices();
        outputDeviceDialogRequested_ = true;
    }
    if (sidebarActions.openCacheSettings) cacheSettingsDialogRequested_ = true;
    if (sidebarActions.openGameVoice) openGameVoiceDialog();
    if (sidebarActions.openSettings) settingsDialogRequested_ = true;
    if (sidebarActions.toggleActionsExpanded) {
        sidebarActionsExpanded_ = !sidebarActionsExpanded_;
        bili_.setSetting("ui.sidebar_actions_expanded", sidebarActionsExpanded_ ? "1" : "0");
    }
    if (sidebarActions.openLocalMusic) {
        const StoredPlaylist* local = store_.findBySource("LOCAL", "本地音乐");
        if (local == nullptr) {
            for (const StoredPlaylist& playlist : store_.playlists()) {
                if (playlist.title == "本地音乐") {
                    local = &playlist;
                    break;
                }
            }
        }
        if (local == nullptr) {
            scanLocalMusic();
        } else {
            selectPlaylist(local->id);
            setStatus("本地音乐：点右上角「…」→ 扫描本地音乐文件夹");
        }
    }
    if (sidebarActions.toggleImportMenu) importSourceDialogRequested_ = true;

    if (pageActions.playAll) playFirstPlayable();
    if (pageActions.shufflePlay) shufflePlayPlaylist();
    if (pageActions.sharePlaylist) shareCurrentPlaylist();
    if (pageActions.playSongId >= 0) playSongFromUser(pageActions.playSongId);
    if (pageActions.toggleSelectMode) {
        selectMode_ = !selectMode_;
        if (!selectMode_) selectedSongIds_.clear();
    }
    if (pageActions.toggleSong) {
        if (selectedSongIds_.count(pageActions.toggleSongId) != 0) {
            selectedSongIds_.erase(pageActions.toggleSongId);
        } else {
            selectedSongIds_.insert(pageActions.toggleSongId);
        }
    }
    if (pageActions.selectAll) {
        // 全选只选当前搜索结果里看得到的曲目。
        for (const StoredSong* song : visibleSongs()) selectedSongIds_.insert(song->id);
    }
    if (pageActions.clearSelection) selectedSongIds_.clear();
    if (pageActions.setSelection) {
        selectedSongIds_.clear();
        for (long long songId : pageActions.selectionIds) selectedSongIds_.insert(songId);
    }
    if (pageActions.reorderSong && pageActions.reorderSongId >= 0) {
        int reorderIndex = pageActions.reorderSongIndex;
        if (!playlistSearchText_.empty()) {
            // 搜索时行号是过滤后列表的下标，moveSongWithinPlaylist 用的是整张歌单的
            // 插入位。把落点换算回全量顺序：落点前那一首的完整下标；落点是末尾就
            // 放在最后一首可见曲目之后，而不是整张歌单的最后。
            const std::vector<const StoredSong*> visible = visibleSongs();
            const std::vector<const StoredSong*> allSongs = store_.songsOf(selectedPlaylistId_);
            auto fullIndexOf = [&allSongs](long long id) {
                for (int i = 0; i < (int)allSongs.size(); ++i) {
                    if (allSongs[(size_t)i]->id == id) return i;
                }
                return -1;
            };
            if (!visible.empty()) {
                if (reorderIndex >= (int)visible.size()) {
                    const int lastVisibleIndex = fullIndexOf(visible.back()->id);
                    reorderIndex = lastVisibleIndex < 0 ? -1 : lastVisibleIndex + 1;
                } else if (reorderIndex >= 0) {
                    reorderIndex = fullIndexOf(visible[(size_t)reorderIndex]->id);
                }
                if (reorderIndex < 0) reorderIndex = pageActions.reorderSongIndex;
            }
        }
        pushUndo("调整曲目顺序");
        if (!store_.moveSongWithinPlaylist(pageActions.reorderSongId, reorderIndex)) {
            undoStack_.pop_back();  // 位置没变：不留下空撤销点
        }
        // 顺序已经在眼前变了，不再发“已调整曲目顺序”的状态回执。
    }
    if (pageActions.nudgeSong && pageActions.nudgeSongId >= 0 && pageActions.nudgeSongDelta != 0) {
        // 用完整歌单的顺序算，不依赖当前搜索过滤后的可见列表。
        const std::vector<const StoredSong*> allSongs = store_.songsOf(selectedPlaylistId_);
        int fromIndex = -1;
        for (int i = 0; i < (int)allSongs.size(); ++i) {
            if (allSongs[(size_t)i]->id == pageActions.nudgeSongId) {
                fromIndex = i;
                break;
            }
        }
        const int toIndex = fromIndex + (pageActions.nudgeSongDelta < 0 ? -1 : 2);
        if (fromIndex >= 0 &&
            (pageActions.nudgeSongDelta < 0 ? fromIndex > 0 : fromIndex + 1 < (int)allSongs.size())) {
            pushUndo("调整曲目顺序");
            if (!store_.moveSongWithinPlaylist(pageActions.nudgeSongId, toIndex)) {
                undoStack_.pop_back();
            }
        }
    }
    if (pageActions.requestRemoveSong && pageActions.removeSongId >= 0) {
        pendingRemoveSongId_ = pageActions.removeSongId;
        deleteSongDialogRequested_ = true;
    }
    if (pageActions.copySelected) {
        if (selectedSongIds_.empty()) {
            setStatus("先勾选要复制的曲目");
        } else {
            multiAction_ = 1;
            targetPlaylistDialogRequested_ = true;
        }
    }
    if (pageActions.moveSelected) {
        if (selectedSongIds_.empty()) {
            setStatus("先勾选要移动的曲目");
        } else {
            multiAction_ = 2;
            targetPlaylistDialogRequested_ = true;
        }
    }
    if (pageActions.deleteSelected) {
        if (selectedSongIds_.empty()) {
            setStatus("先勾选要删除的曲目");
        } else {
            deleteSongsDialogRequested_ = true;
        }
    }
    if (pageActions.pickCoverFromSong) {
        coverSongDialogRequested_ = true;
        coverSongSelectedId_ = -1;
    }
    if (pageActions.pickCoverFromFile) chooseLocalCover();
    if (pageActions.scanLocalMusic) scanLocalMusic();
    if (pageActions.requestCacheSettings) cacheSettingsDialogRequested_ = true;
    if (pageActions.selectMode) setStatus("多选 / 复制 / 移动：M3 后半段实现");
    if (pageActions.requestRename) openRenamePlaylistDialog();
    if (pageActions.requestDelete) openDeletePlaylistDialog();
    if (pageActions.openMenu) setStatus("封面 / 分享：M3 后半段实现");

    if (playBarActions.togglePlay) togglePlayback();
    if (playBarActions.previous) playPrevious();
    if (playBarActions.next) playNext();
    if (playBarActions.cycleMode) {
        setPlayMode((mode_ + 1) % 4);
        setStatus("播放模式：" + formatModeName(mode_));
    }
    if (playBarActions.seekFinished) {
        const int seekResult = engine_.seekMs((int64_t)playBarActions.seekMs);
        AppLog::info("App", "seek（进度条）-> " + std::to_string((int)playBarActions.seekMs) +
                                " ms rc=" + std::to_string(seekResult));
        if (seekResult < 0) {
            setStatus("这个位置暂时不能跳转", true);
        } else {
            requestSeekPreview(playBarActions.seekMs);
        }
    }
    if (playBarActions.volumeWheelDelta != 0.0f) {
        // 滚轮微调：每格 1%
        int next = volume_ + (int)std::lround(playBarActions.volumeWheelDelta * 1.0f);
        volume_ = next < 0 ? 0 : (next > 100 ? 100 : next);
        engine_.setVolume(volume_);
        bili_.setSetting("desktop.volume", std::to_string(volume_));
    }
    if (playBarActions.volumeChanged || playBarActions.volumeFinished) {
        volume_ = playBarActions.volume;
        engine_.setVolume(volume_);
        if (playBarActions.volumeFinished) {
            bili_.setSetting("desktop.volume", std::to_string(volume_));
        }
    }
    if (playBarActions.qualitySelected) applyQualitySelection(playBarActions.qualityId);
    if (playBarActions.playbackRateSelected) applyPlaybackRate(playBarActions.playbackRate);
    if (playBarActions.preservePitchChanged) applyPreservePitch(playBarActions.preservePitch);
    if (playBarActions.download) startDownloadCurrent();
    if (playBarActions.openQueue) queueDialogRequested_ = true;
    if (playBarActions.openSleepTimer) sleepDialogRequested_ = true;
    if (playBarActions.openOutputDevice) {
        refreshOutputDevices();
        outputDeviceDialogRequested_ = true;
    }
    if (playBarActions.toggleImmersive) openImmersive();
}
