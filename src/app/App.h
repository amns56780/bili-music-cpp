#pragma once

#include <atomic>
#include <cstdint>
#include <map>
#include <set>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>

#include "bili/BiliService.h"
#include "data/LibraryStore.h"
#include "media/GameVoice.h"
#include "media/VlcEngine.h"
#include "util/QrCode.h"

struct GLFWwindow;

// C++ 版桌面端应用层（M2）：UI 模块组合 + 本地/在线播放 + 登录态。
class App {
public:
    void init(GLFWwindow* window);
    void draw();
    // 与渲染无关的每帧逻辑：处理异步事件、同步播放状态、定时器、自动切歌。
    // 窗口隐藏到托盘时主循环也会调用它，保证后台播放能自动播下一首。
    void tick();
    void shutdown();

    // M4：托盘 / 全局媒体快捷键用
    void togglePlayback();
    void playNext();
    void playPrevious();

    // 防熄屏用：当前是否在出声
    bool playbackActive() const { return playing_ && hasMedia_; }

    // 播放/进度乐观 UI 用（减少按钮与进度条的延迟感）
    void requestSeekPreview(double positionMs);
    void seekRelative(double seconds);
    void toggleSidebar();

    // 关闭窗口（收进托盘）时也保存窗口位置/大小，下次启动沿用
    void saveWindowState();

    // 应用内卸载：写一个延迟批处理（等本进程退出 → 按选择删数据 → 调 uninstall.exe /S）
    // 之后主循环看到 quitRequested() 就真退出，而不是收进托盘
    bool quitRequested() const { return quitRequested_; }
    void performUninstall(bool keepData);
    void openDataFolder();

private:
    struct AsyncEvent {
        enum class Kind {
            Login,
            Play,
            BvPlay,
            QrGenerate,
            QrPoll,
            FavFolders,
            ImportProgress,
            ImportDone,
            DownloadDone,
            LocalScanDone,
            LocalDurations,
            Prefetched,
            CacheReady,
            Covers,
            AddSong,
            LinkResolve
        };
        Kind kind = Kind::Login;
        bool ok = false;
        long long songId = -1;
        long long cid = 0;
        std::string url;
        std::string title;
        std::string artist;
        std::string bvid;
        std::string message;
        int qualityId = 0;
        int requestedQualityId = -1;
        bool downgraded = false;
        std::vector<std::string> backupUrls;
        int64_t deadlineEpochSeconds = 0;
        // 扫码登录
        std::string qrUrl;
        std::string qrKey;
        int qrStatus = 0;  // 1=已扫码待确认 2=过期 3=成功 0=出错/未知
        std::map<std::string, std::string> qrCookies;
        std::string userName;
        long long userId = 0;
        bool loggedIn = false;
        // M3 歌单导入
        std::vector<bili::FavFolder> favFolders;
        bili::ImportedSongsResult imported;
        std::string progressText;
        int progressCurrent = 0;
        int progressTotal = 0;
        bool overwrite = false;
        std::string sourceType;
        std::string sourceTitle;
        std::string desiredTitle;
        std::string filePath;
        std::vector<std::string> localPaths;
        std::vector<long long> localDurations;  // 与 localPaths 平行：扫描时解析出的音频时长
        bool forceNew = false;  // 分享链接导入：每次都新建歌单，不复用同来源
        // 补全封面：songId -> coverUrl
        std::vector<std::pair<long long, std::string>> covers;
        // 本地时长回填：songId -> durationMs
        std::vector<std::pair<long long, long long>> durations;
        // 添加单曲到歌单（Kind::AddSong）：songId 复用为 playlistId
        std::string coverUrl;
        long long durationMs = 0;
        // 剪贴板短链解析（Kind::LinkResolve）：token 用于丢弃过期的解析结果
        int token = 0;
    };

    // 重名对话框后续动作
    enum class ConflictAction { None, Create, Rename, ImportFav, ImportToView, ImportPending };
    struct ImportContext {
        std::string title;
        std::string sourceType;
        std::string sourceTitle;
        long long folderId = 0;
        long long spaceMid = 0;
        long long seasonId = 0;
        bool toView = false;
        bool overwrite = false;
    };

    void syncPlaybackState();
    void checkTrackEnd();
    void selectPlaylist(long long playlistId);
    void playSongById(long long songId);
    void playFirstPlayable();
    void stepSong(int direction);
    // 随机播放：洗牌袋（队列索引的排列），点播/切模式时当前曲排第一，
    // 一轮播完把刚播完的排到最后再重洗 —— 对齐 Java 版 shuffleOrder 语义，避免 rand() 连续重复同一首
    void rebuildShuffleOrder(long long firstSongId);
    bool playShuffleStep(int direction);
    // 用户手动点歌（双击曲目 / 队列点选 / 播放全部）：随机模式下把这首排到洗牌顺序第一位
    void playSongFromUser(long long songId);
    // 歌单页「随机播放」：切到随机模式，并从歌单里随机挑第一首（不是固定从第一首开始）
    void shufflePlayPlaylist();
    // 统一切换播放模式（会持久化 desktop.playmode，进入随机时按需建洗牌顺序）
    void setPlayMode(int mode);
    // 输出设备切换 / 卡死恢复：重载当前媒体并回到原位置（VLC 3 只在媒体启动时读输出设备）
    bool reloadCurrentMediaAt(double positionMs, bool resumeIfPlaying);
    void applyPlaybackRate(float rate);
    void applyPreservePitch(bool preserve);
    void setStatus(const std::string& text, bool isError = false);
    const StoredPlaylist* currentPlaylist() const;
    // 完整歌单。搜索只过滤界面，不改播放/下一首/随机/预取队列。
    std::vector<const StoredSong*> currentSongs() const;
    // 当前歌单内搜索过滤后的可见曲目，只给列表/全选/过滤状态下的排序映射。
    std::vector<const StoredSong*> visibleSongs() const;
    const StoredSong* findSong(long long songId) const;

    void startOnlinePlay(const StoredSong& song);
    void startOnlinePlayFor(long long songId, const std::string& bvid, long long cid,
                            const std::string& title, const std::string& artist);
    void startLoginCheck();
    void startPastePlay(const std::string& text);
    // 打开“播放链接/添加单曲”弹窗时读取剪贴板，识别 BV 号或 b23.tv 短链并预填
    void autoFillLinkFromClipboard();
    void resolveShortLink(const std::string& shortUrl, int token);
    // 粘贴 BV / 链接 → 添加到当前歌单（不播放）
    void startAddSongToPlaylist(const std::string& text);
    void postAsync(AsyncEvent event);
    void pollAsync();
    void drawDialogs();
    void checkPlaybackStall();

    // 自动切歌防重复：当前曲目已处理过结尾就不再触发
    long long autoNextHandledSongId_ = -1;
    void applyQualitySelection(int qualityId);
    // 本地音质胶囊：播放本地文件/整首缓存时记录自动识别的编码、码率、采样率等
    void setLocalAudioBadge(const std::wstring& path, bool cached, long long knownDurationMs);
    void clearLocalAudioBadge();

    // M3：歌单管理 / 导入
    void openCreatePlaylistDialog();
    void openRenamePlaylistDialog();
    void openDeletePlaylistDialog();
    void handleNameDialogConfirm();
    void handleConflictChoice(int choice);  // 0=覆盖 1=自动重命名 2=取消
    void beginImport(const ImportContext& context);
    void startImportWorker(const ImportContext& context);
    void loadFavFolders();
    void drawM3Dialogs();
    void finishImport(const AsyncEvent& event);
    void applyMultiAction(long long targetPlaylistId);
    void chooseLocalCover();

    // M4：定时关闭 / 播放队列 / 输出设备 / 沉浸模式
    void startSleepTimer(int minutes);
    void cancelSleepTimer();
    void checkSleepTimer();
    void refreshOutputDevices();
    void applyOutputDevice(const std::string& id);
    // 游戏内放歌（虚拟麦克风 BILIMUSIC）
    void openGameVoiceDialog();
    void refreshGameVoiceState(bool forceProbe);
    void setGameVoiceEnabled(bool enable);
    void reconfigureGameVoice();
    void launchVirtualCableInstaller();
    void openVbCableWebsite();
    void renameVirtualMicToBilimusic();
    void openImmersive();
    void closeImmersive();
    void toggleImmersiveFullscreen();
    void pickBackgroundImage();
    void setBackgroundMode(const std::string& mode);
    void openWePicker();
    void drawWePicker();
    void openBackgroundPanel();
    void drawBackgroundPanel();
    void setWePerformance(const std::string& profile);
    void drawWePerformanceSelector();
    void drawTitleMarqueeOption();
    // 背景层（封面取色氛围 / 桌面壁纸 / 本地图片）：主界面与正在播放页共用
    void drawBackgroundLayer(ImDrawList* draw, float x, float y, float width, float height, float alpha,
                             bool nowPlaying);
    void drawImmersive();
    void startDownloadCurrent();          // 弹「确认下载」对话框
    void beginDownload(long long songId); // 确认后真正下载
    // 歌单分享（bm://pl/v1/…，与 Java 版同一协议）
    void startShareLinkImport(const std::string& text);
    void shareCurrentPlaylist();
    // 补全当前歌单里缺失的视频封面（老版本导入的歌单没有 coverUrl）
    void backfillMissingCovers();
    // 撤销：每个会改库的操作前打一份快照（最多 20 步），Ctrl+Z 回退上一步
    void pushUndo(const std::string& label);
    void undoLastOperation();
    void prefetchNextSong();
    // 整首缓存（激进缓存）：后台下载完整音频到 ~/.bilimusic/cache，播本地文件实现秒 seek
    void startCacheDownload(long long songId, const std::string& bvid, long long cid,
                            int qualitySnapshot, const std::string& title, bool manual = false);
    void prefetchNextSongCache();
    void handleCacheReady(const AsyncEvent& event);
    void clearPlaybackCache();
    void scanLocalMusic();
    // 启动后后台解析本地音频时长，回填旧库里 durationMs=0 的本地歌曲
    void backfillLocalDurations();
    void finishDownload(const AsyncEvent& event);
    void finishLocalScan(const AsyncEvent& event);

    // 扫码登录
    enum class QrState { Idle, Loading, Waiting, Scanned, Expired, Success };
    void startQrLogin();
    void startQrPolling(const std::string& qrKey);
    void cancelQrLogin();

    GLFWwindow* window_ = nullptr;
    LibraryStore store_;
    media::GameVoiceEngine gameVoice_;
    VlcEngine engine_;
    bili::BiliService bili_;
    std::thread engineInitThread_;               // 后台加载 libVLC；冷启动可能耗时数秒
    std::atomic<bool> engineInitDone_{false};
    std::atomic<bool> engineInitOk_{false};
    bool engineInitApplied_ = false;
    std::string engineInitError_;

    long long selectedPlaylistId_ = -1;
    long long playingSongId_ = -1;
    std::string playingTitle_;
    std::string playingArtist_;
    int volume_ = 80;
    int mode_ = 1;  // 0=顺序 1=列表循环 2=单曲循环 3=随机
    float playbackRate_ = 1.0f;  // 0.5–3×，设置持久化在 audio.playback_rate
    bool preservePitch_ = true;  // true=只变速不变调；audio.preserve_pitch
    bool importMenuOpen_ = false;

    std::string status_ = "就绪";
    bool statusError_ = false;

    double positionMs_ = 0.0;
    double durationMs_ = 0.0;
    bool playing_ = false;
    bool pendingRestartOnPlay_ = false;  // 暂停时切了输出设备：下次继续播放要按新设备重新起播
    double pausedSwitchPositionMs_ = 0.0;  // 暂停切设备时保存的进度（引擎被重建后要保留显示）
    double pausedSwitchDurationMs_ = 0.0;  // 暂停切设备时保存的时长
    bool hasMedia_ = false;

    // 音质档位（0=自动）与在线播放的当前流信息（用于备用地址/过期重取）
    int qualityId_ = 0;
    bool currentIsOnline_ = false;
    std::string curBvid_;
    std::string curStreamUrl_;
    long long curCid_ = 0;

    // 已解析的流地址缓存（省掉重复取流的 1s 左右；也用于预取下一首）
    struct CachedStream {
        std::string url;
        int requestedQualityId = 0;  // 请求的档位（0=自动），用于判断缓存是否匹配当前音质设置
        int qualityId = 0;           // 实际返回的档位（显示用）
        std::vector<std::string> backupUrls;
        int64_t deadlineEpochSeconds = 0;
    };
    std::map<long long, CachedStream> streamCache_;
    std::set<long long> cachingSongs_;  // 正在下载整首缓存的歌曲 id
    std::vector<std::string> curBackups_;
    int backupIndex_ = 0;
    int64_t curDeadlineEpoch_ = 0;
    int lastStreamQualityId_ = 0;
    double pendingSeekMs_ = -1.0;
    uint64_t stallWatchStartTick_ = 0;
    int stallRetries_ = 0;
    // 播放中假死看门狗（对齐 Java 版：2s 采样，位置连续 12s 不前进就重建并回到原位置）
    uint64_t stallSampleTick_ = 0;
    double stallLastPositionMs_ = 0.0;
    int stallStuckTicks_ = 0;
    int stallRecoverCount_ = 0;
    std::vector<long long> shuffleOrder_;  // 随机播放的洗牌顺序（存 songId）

    // 登录/账号
    std::string accountName_;
    long long accountId_ = 0;
    bool accountLoggedIn_ = false;

    // 异步网络任务（取流/登录都放后台线程，UI 不卡）
    std::mutex asyncMutex_;
    std::vector<AsyncEvent> asyncEvents_;
    long long pendingSongId_ = -1;

    // 弹窗
    bool linkDialogRequested_ = false;
    bool loginDialogRequested_ = false;
    char linkInput_[512] = {};
    // 剪贴板自动填充的提示 / 当前自动填入的文本（用户手动编辑后不再覆盖）
    std::string linkDialogHint_;
    bool linkDialogHintError_ = false;
    std::string linkAutoText_;
    int linkResolveSeq_ = 0;
    // 本地音质胶囊（本地扫描曲目或整首缓存本地播放）
    bool localAudioActive_ = false;
    std::string localAudioLabel_;
    std::string localAudioTooltip_;
    char cookieInput_[8192] = {};

    // 扫码登录状态
    QrState qrState_ = QrState::Idle;
    bool loginTabQr_ = true;
    std::string qrKey_;
    std::string qrMessage_;
    util::QrMatrix qrMatrix_;
    std::shared_ptr<std::atomic<bool>> qrCancel_;
    bool qrCloseRequested_ = false;

    // ---------------- M3 歌单管理 / 导入 ----------------
    bool nameDialogRequested_ = false;
    bool nameDialogIsRename_ = false;
    long long nameDialogPlaylistId_ = -1;
    char nameInput_[256] = {};
    std::string nameDialogError_;

    bool conflictDialogRequested_ = false;
    PlaylistNameConflict conflict_;
    ConflictAction conflictAction_ = ConflictAction::None;
    long long conflictPlaylistId_ = -1;

    bool deleteDialogRequested_ = false;
    long long deletePlaylistId_ = -1;

    bool importSourceDialogRequested_ = false;
    bool favFolderDialogRequested_ = false;
    bool favFoldersLoading_ = false;
    std::vector<bili::FavFolder> favFolders_;
    bool importRunning_ = false;
    std::string importProgressText_;

    ImportContext pendingImport_;
    bool pendingImportValid_ = false;

    // UP主/合集导入在拿到真实标题后才判重，冲突时把数据暂存这里
    bili::ImportedSongsResult pendingImportedResult_;
    std::string pendingImportedSourceType_;
    std::string pendingImportedTitle_;
    bool pendingImportedValid_ = false;

    // UP主 UID / 合集 ID 输入弹窗
    bool importInputRequested_ = false;
    int importInputKind_ = 0;  // 1=UP主投稿 2=合集
    char importInput_[512] = {};
    std::string importInputError_;

    // 多选 / 封面（M3 第三批）
    bool selectMode_ = false;
    std::set<long long> selectedSongIds_;
    int multiAction_ = 0;  // 1=复制 2=移动
    bool targetPlaylistDialogRequested_ = false;
    bool deleteSongsDialogRequested_ = false;
    bool deleteSongDialogRequested_ = false;  // 单曲删除确认（右键菜单）
    long long pendingRemoveSongId_ = -1;
    bool coverSongDialogRequested_ = false;
    long long coverSongSelectedId_ = -1;

    // M4
    bool sleepDialogRequested_ = false;
    bool sleepTimerActive_ = false;
    uint64_t sleepTimerEndTick_ = 0;
    int sleepTimerMinutes_ = 0;
    // 定时关闭到点后「等当前曲播完再停」（Java 版默认语义），而不是立刻掐断
    bool stopAfterCurrentTrack_ = false;
    bool queueDialogRequested_ = false;
    bool outputDeviceDialogRequested_ = false;
    std::vector<std::pair<std::string, std::string>> outputDevices_;  // id, 名称
    std::string selectedOutputDeviceId_;
    // 游戏内放歌（虚拟麦克风 BILIMUSIC）状态；默认不自动开启，避免启动就采集主麦
    bool gameVoiceDialogRequested_ = false;
    bool gameVoiceEnabled_ = false;
    bool gameVoiceMixMic_ = false;
    int gameVoiceMusicVolume_ = 80;
    int gameVoiceMicVolume_ = 100;
    std::string gameVoiceMicDevice_;
    std::string gameVoiceError_;
    std::string gameVoiceNotice_;
    std::vector<media::AudioCaptureDevice> gameVoiceMics_;
    media::VirtualCableStatus gameVoiceCable_;
    uint64_t gameVoiceProbeTick_ = 0;
    // 沉浸模式（对齐 Java Immersive.kt：点击播放条封面自下而上滑入，背景默认桌面壁纸模糊）
    // 乐观 UI：暂停/播放后短暂不信任引擎状态；seek 后先用目标位置显示，引擎追上再切回
    uint64_t playbackOverrideUntil_ = 0;
    double seekPreviewMs_ = -1.0;
    uint64_t seekPreviewUntil_ = 0;
    uint64_t seekPreviewStartTick_ = 0;
    bool seekPreviewSlowShown_ = false;
    double seekPreviewOriginMs_ = 0.0;  // seek 前引擎位置（用于检测 seek 是否真的生效）
    int seekRetryCount_ = 0;
    bool seekHardReloadTried_ = false;

    // 播放缓存范围（秒）：2/5/10/20，写入 audio.network_cache
    int networkCacheSeconds_ = 5;
    bool cacheSettingsDialogRequested_ = false;
    // 下载确认
    bool downloadDialogRequested_ = false;
    long long downloadSongId_ = -1;
    // 歌单分享
    bool shareLinkDialogRequested_ = false;
    std::string shareLinkText_;
    // 「导入歌单 → 分享链接」输入框
    bool shareLinkImportDialogRequested_ = false;
    char shareLinkInput_[8192] = {};
    // 歌单内搜索（空 = 不过滤）
    char playlistSearch_[128] = {};
    std::string playlistSearchText_;
    bool playlistSearchFocusPending_ = false;  // Ctrl+F：下一帧把焦点给搜索框
    // 设置 / 卸载
    bool settingsDialogRequested_ = false;
    bool uninstallDialogRequested_ = false;
    bool uninstallKeepData_ = true;
    bool quitRequested_ = false;
    // 提前结束（缓存不完整）只重试一次，避免死循环
    long long earlyEndRetrySongId_ = -1;
    // 输出设备弹窗里的「实际输出」缓存（每秒刷一次，避免每帧枚举 WASAPI 会话）
    std::string deviceInUseId_;
    uint64_t deviceInUseTick_ = 0;
    // 撤销栈（快照 + 操作名）
    struct UndoEntry {
        LibraryStore::Snapshot snapshot;
        std::string label;
    };
    std::vector<UndoEntry> undoStack_;
    // 自动整首缓存（含预取下一首），写入 audio.full_cache，默认开启
    bool fullCacheEnabled_ = true;
    // 侧栏底部入口（本地音乐/输出设备/播放缓存/导入歌单）折叠状态
    bool sidebarActionsExpanded_ = true;

    // 左侧栏折叠（带宽度动画，状态持久化）
    bool sidebarCollapsed_ = false;
    float sidebarAnimWidth_ = 240.0f;

    bool immersiveOpen_ = false;
    bool immersiveClosing_ = false;
    float immersiveAnim_ = 0.0f;
    bool immersiveFullscreen_ = false;
    float immersiveUiAlpha_ = 1.0f;            // 5 秒无操作后渐隐前景 UI（背景保留）
    uint64_t immersiveLastActivityTick_ = 0;   // 最近一次操作时刻（鼠标/键盘/滚轮/控件激活）
    float immersiveCenterAnim_ = 0.0f;        // 空闲居中动画：0=左侧原位，1=窗口中央
    bool immersiveCenterDocked_ = false;      // 已进入/保留居中布局（悬停或操作居中播放器时保持）
    float immersiveCenterDockTimer_ = 0.0f;   // 唤醒后指针离开居中播放器区域的累计时间
    bool immersiveKeepRight_ = false;         // 空闲时保留右侧舞台卡片（ui.immersive_keep_right）
    bool immersiveNoCenter_ = false;          // 空闲时播放器不居中、留在左侧原位（ui.immersive_no_center）
    bool immersiveSettingsRequested_ = false; // 请求打开顶部齿轮的沉浸设置弹层
    bool immersiveSettingsPopupVisible_ = false; // 仅用于状态日志/调试：弹层当前是否可见
    // 新背景设置：silk / mist / aurora / wallpaper / image / we（Wallpaper Engine 本机壁纸库）
    std::string backgroundMode_ = "silk";
    std::string backgroundImagePath_;
    std::string weWallpaperPath_;   // 选中的 Wallpaper Engine 工程目录（ui.we_wallpaper）
    std::string wePerformance_ = "balanced";  // WE 性能/画质档：saver / balanced / high（ui.we_performance）
    // 正在播放页长标题滚动显示（ui.title_marquee，默认开）；状态用于按标题/视口重置滚动相位。
    bool titleMarqueeEnabled_ = true;
    std::string titleMarqueeTitle_;
    uint64_t titleMarqueeStartTick_ = 0;
    bool titleMarqueeWasScrolling_ = false;
    bool wePickerRequested_ = false;
    bool wePickerOpen_ = false;
    bool weScanRequested_ = false;
    int weFilter_ = 0;              // 0 全部 / 1 可立即使用 / 2 视频 / 3 场景 / 4 网页 / 5 预设
    char weSearch_[128] = {};
    std::string wePickerHint_;
    bool backgroundPanelRequested_ = false;
    bool backgroundPanelOpen_ = false;
    int immersiveTab_ = 0;  // 正在播放页标签：0=正在播放 1=待播清单 2=歌曲信息
    bool immersiveShowWave_ = true;
    bool immersiveDeviceDialogRequested_ = false;  // 沉浸模式下的「输出设备」弹窗
    std::string immersiveModeTip_;
    uint64_t immersiveModeTipUntil_ = 0;
    int savedWindowX_ = 0;
    int savedWindowY_ = 0;
    int savedWindowW_ = 1240;
    int savedWindowH_ = 860;
};
