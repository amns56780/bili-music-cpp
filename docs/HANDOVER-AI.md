# bilimusic · C++ 桌面版 —— AI 交接文档

> 生成时间：2026-11-08 ｜ 当前版本：**v1.3.1**
> 交接范围：F:/BiliMusic 下的 cpp/（主用，本机日常播放器）与 source/（Kotlin/Compose 桌面 + Android，参考实现）
> **长期总纲（项目结构 / 约定 / 发布流程 / 历史 / 待办）：`docs/PROJECT-MASTER.md`；新 agent 入口：`AGENTS.md`**
> 姊妹文档：source/HANDOVER.md（Kotlin/Android 旧稿 2026-11-05，部分已过时，以 PROJECT-MASTER 为准）
> 迁移记录：项目根目录 2026-11-08 从 C 盘迁到 **F:/BiliMusic**，清理与验证见 ../MIGRATION-2026-11-08.md（本文内路径已同步更新）
> 仓库：https://github.com/amns56780/bili-music-cpp
> 说明：本文路径统一用 / 分隔（Windows 资源管理器里等价）。

---

## 0. 三十秒速览

- cpp/ 是一个 **C++20 + Dear ImGui + GLFW + libVLC 3.0.21** 的 B 站音频播放器（Windows 桌面、自绘 UI，无 Qt / 无 Electron）。约 45 个源文件、1.9 万行。
- 已到"能当日常播放器"：登录（扫码 + Cookie）、收藏夹 / 稍后再看 / UP主投稿 / 合集导入、本地音乐扫描、在线播放（含 Hi-Res 降级链）、整首缓存 + 预取、seek、随机（洗牌袋）/单曲/列表/顺序、定时关闭、系统托盘、单实例、应用内设置与卸载、歌单分享码 bm://pl/v1/...（与 Java/Android 互通）、封面选择与补全、Ctrl+Z 撤销。
- 产物：bilimusic-cpp-setup.exe（NSIS MUI2，按用户安装、免 UAC、内置 VLC）与 bilimusic-cpp-portable-win64.zip；发版到 GitHub Releases。
- 安装位置：D:/bilimusic；用户数据：C:/Users/amns2333/.bilimusic（**真实数据，动前先备份**）。
- 最近三天主要在修 bug：分享码编码、导入封面、缓存截断、输出设备、撤销。根因与实测证据都在第 6 节，**别重走弯路**。

---

## 1. 仓库结构

    F:/BiliMusic/
    ├─ cpp/                        ← 主项目
    │  ├─ CMakeLists.txt           ← 版本单一来源 project(bilimusic_cpp VERSION x.y.z)
    │  ├─ src/
    │  │  ├─ app/App.{h,cpp}       ← 约 4.3k 行，业务逻辑 / 弹窗 / 快捷键（God object）
    │  │  ├─ bili/BiliService.*    ← B 站 API：登录、收藏夹、UP主、合集、view、playurl、分享码
    │  │  ├─ data/LibraryStore.*   ← playlists.json 读写、命名规则、快照（撤销）
    │  │  ├─ media/VlcEngine.*     ← libvlc 动态加载（LoadLibrary + GetProcAddress），播放/音量/输出设备
    │  │  ├─ media/AppVolume.*     ← WASAPI 应用级音量 + 会话设备查询（诊断）
    │  │  ├─ media/AudioSpectrum.* ← 真实频谱
    │  │  ├─ net/HttpClient.*      ← WinHTTP 封装（注意 maxBytes，第 7 节坑 1）
    │  │  ├─ platform/SystemTray.* ← 托盘
    │  │  ├─ ui/                   ← Sidebar / PlaylistPage / PlayBar / TitleBar / Components / Theme / Icons / EmojiAtlas / ImageCache / WindowFrame
    │  │  └─ util/                 ← AppLog、ShareLink、QrCode、Md5
    │  ├─ docs/                    ← ROADMAP.md、HANDOVER.md（旧）、HANDOVER-AI.md（本文）
    │  ├─ scripts/                 ← build.ps1、package.ps1、run.ps1、packaging/bilimusic.nsi
    │  └─ third_party/             ← imgui、glfw、nlohmann、miniz、stb、qrcodegen、icons
    ├─ source/                     ← Kotlin 版（desktop + Android），只作行为参考
    ├─ tools/                      ← w64devkit、cmake、nsis、7zip、截图脚本、临时测试程序
    └─ HANDOVER-CPP.md             ← 旧交接稿（保留作历史）

source/ 仓库**历史已分叉**（本地 ahead 73 / behind 76，merge-base 780e073）：**不要 force push、不要尝试合并**，只当参考实现读（同名冲突规则、随机播放语义、音量曲线等）。

---

## 2. 环境与命令速查

| 用途 | 命令 |
|---|---|
| 构建 | cd cpp -> powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build.ps1 |
| 带控制台构建 | scripts/build.ps1 -Console |
| 干净重建 | scripts/build.ps1 -Clean |
| 运行 | cpp/build/bilimusic.exe（或 scripts/run.ps1） |
| 打包（zip + 安装器 + 冒烟测试） | scripts/package.ps1（可加 -SkipBuild / -SkipRuntime） |
| 静默安装到 D 盘 | cpp/build/dist/bilimusic-cpp-setup.exe /S "/D=D:/bilimusic" |
| 查版本 | powershell -c "(Get-ItemProperty 'HKCU:/Software/Microsoft/Windows/CurrentVersion/Uninstall/bilimusic').DisplayVersion" |
| 日志 | C:/Users/amns2333/.bilimusic/cpp-app.log |

工具链固定路径（脚本内写死，可用环境变量覆盖）：

- MinGW-w64：F:/BiliMusic/tools/w64devkit（W64DEVKIT）
- CMake：F:/BiliMusic/tools/cmake（CMAKE_DIR）
- NSIS 3.x：F:/BiliMusic/tools/nsis（NSIS_DIR）
- 打包时 VLC 运行时来源：优先 source/desktop/build/portable/bilimusic/vlc，退 tools/portable-test/vlc（package.ps1 的 vlcCandidates）

**PowerShell 脚本必须纯 ASCII、不带 BOM**：Windows PowerShell 5.1 会把无 BOM 的 .ps1 当 ANSI 解析，中文注释会炸。

---

## 3. 版本规则与发版流程

### 3.1 版本号规则（用户明确要求）

major.minor.patch，**逢十进一**：1.1.9 -> 1.2.0，1.9.9 -> 2.0.0。第 10 个补丁不要叫 1.0.10，直接进位（v1.0.10 就是这么变成 v1.1.0 的，旧 tag/release 已删）。

**唯一来源**：cpp/CMakeLists.txt 的 project(bilimusic_cpp VERSION x.y.z)。exe 资源版本、安装器 DisplayVersion、关于页都从这里取（package.ps1 用正则读）。

### 3.2 一次完整发版

    1) 改版本：cpp/CMakeLists.txt / cpp/README.md 标题与版本行 / cpp/docs/ROADMAP.md 加一条
       写 tools/release-notes-vX.Y.Z.md
    2) 打包：cd cpp && powershell -NoProfile -ExecutionPolicy Bypass -File ./scripts/package.ps1
    3) 安装：./build/dist/bilimusic-cpp-setup.exe /S "/D=D:/bilimusic"  然后核对 DisplayVersion
    4) 校验和：sha256sum build/dist/bilimusic-cpp-setup.exe build/dist/bilimusic-cpp-portable-win64.zip
       填进 release notes 的 SETUP_SHA / ZIP_SHA 占位
    5) 提交：git add -A && git commit -m "release: vX.Y.Z —— 一句话"
             git tag -a vX.Y.Z -m "..."
             git -c credential.helper='!gh auth git-credential' push origin main
             git -c credential.helper='!gh auth git-credential' push origin vX.Y.Z
    6) 发布：export HTTPS_PROXY=http://127.0.0.1:65532 HTTP_PROXY=http://127.0.0.1:65532
             gh release create vX.Y.Z --repo amns56780/bili-music-cpp \
               --title "bilimusic vX.Y.Z（C++ 桌面版）" --notes-file tools/release-notes-vX.Y.Z.md \
               build/dist/bilimusic-cpp-setup.exe build/dist/bilimusic-cpp-portable-win64.zip

release notes 固定结构：本版修复/新增 -> 根因与实测日志 -> 下载表 -> SHA256 两行。

### 3.3 git 推送的两个硬坑

1. 没有存储 git 凭据：直接 git push 会挂在 "could not read Username"，必须
   git -c credential.helper='!gh auth git-credential' push origin main。
2. GitHub 直连不通：gh 命令必须带 HTTPS_PROXY=http://127.0.0.1:65532（git 走 helper 可以不用代理）。
   曾因漏加 helper 让后台任务挂住 10 分钟，只能 job_kill。

---

## 4. 架构地图与关键链路

### 4.1 App 的职责（App.cpp）

- 启动：App::init() —— 加载 store、VLC、设置；**读 audio.outputDevice 后要重建 VLC 实例**（见 6.4）。
- 每帧：App::tick() -> syncPlaybackState()（位置/时长/音量/设备核对）、checkTrackEnd()、checkPlaybackStall()、checkSleepTimer()、pollAsync()。
- 异步：postAsync(AsyncEvent) + pollAsync()，全部后台 std::thread + 事件队列。Kind 枚举：Play / BvPlay / ImportDone / ImportProgress / DownloadDone / LocalScanDone / Login / QrGenerate / QrPoll / CacheReady / Prefetched / Covers / AddSong。
- 播放：startOnlinePlayFor()（核心，约 100 行）决定"整首缓存命中 -> 本地播放 / 命中流地址 -> playUrl / 重新解析 -> 起播"；stepSong(direction) 管上/下一首；playShuffleStep() 是洗牌袋。
- 导入：ImportContext + startImportWorker()（后台取数据）-> finishImport()（落库 / 冲突弹窗）；handleConflictChoice() 处理"覆盖 / 自动重命名 / 取消"。
- 分享码：shareCurrentPlaylist()（编码 + 剪贴板 + 弹窗）、startShareLinkImport()（解码 + 逐首 view 补信息 + 落库，forceNew=true）。
- 撤销：pushUndo(label) / undoLastOperation()，快照来自 LibraryStore::Snapshot。

### 4.2 播放链路（排障必看）

    双击曲目 -> playSongFromUser(id) -> playSongById(id)
             -> startOnlinePlayFor(songId, bvid, cid, title, artist)
                  ├─ 整首缓存命中(cacheFileUsable) -> engine_.playPath(cache)（含时长完整性校验）
                  ├─ 未命中 -> engine_.playUrl(流地址, Referer/UA) + startCacheDownload()
                  └─ 预取下一首 -> prefetchNextSongCache()
    VLC 状态 -> syncPlaybackState() -> checkTrackEnd()（ended / nearEnd）-> stepSong(1)

音量不经过 VLC：AppVolume（WASAPI ISimpleAudioVolume）直接写应用会话；VlcEngine::pumpVolume() 每帧自愈（VLC 换曲会把会话音量重置）。

注意：同一设备上可能同时挂着本进程的**多个**会话（VLC 重建音频输出会残留旧会话）。AppVolume 会绑定并**同时写入该设备上的全部会话**——只绑一个会绑到不出声的那个，表现就是「音量条拖了没反应，声音一直 100%」。

### 4.3 数据落盘

LibraryStore::save() 写 C:/Users/amns2333/.bilimusic/playlists.json，**与 Java 版共用**：字段名与可空写法必须保持一致，否则两端互相踩。

---

## 5. 这几天交付了什么（v1.0.1 -> v1.1.3）

| 版本 | 主题 | 关键内容 |
|---|---|---|
| v1.0.1 | 文档对齐 | README / ROADMAP / HANDOVER 与实现同步 |
| v1.0.2 | 播放逻辑对齐 Java | 曲目表滚动裁剪修复、随机播放按钮、洗牌袋、音量曲线、起播 |
| v1.0.3 | 单实例 + 应用内管理 | CreateMutexW 单实例 + 命名事件唤起；应用内设置 / 卸载（可保留数据） |
| v1.0.4 | 分享 / 下载 / 搜索 | 歌单分享码、下载确认弹窗、歌单内搜索（标题 + UP主） |
| v1.0.5 | 导入入口 | 「导入歌单」弹窗加「分享链接」，按钮统一中性灰 |
| v1.0.6 | **分享码 zlib 修复** | Java Deflater 产出 zlib 包装，C++ 原用 raw -> 解不开；改为双向兼容 |
| v1.0.7 | **导入封面** | view 没解析 pic -> 导入的歌没封面；补 VideoInfo.coverUrl + 「补全缺失封面」 |
| v1.0.8 | **播一半切歌** | httpGet 里 8 MiB 硬截断 -> 缓存只有半首；参数化 maxBytes（音频 256 MiB）+ 清旧缓存 |
| v1.0.9 | 加单曲 | 粘贴框「添加到歌单」，按 (bvid,cid) 去重 |
| v1.0.10 -> v1.1.0 | 输出设备（第一版）+ 编号进位 | 钉 mmdevice + 起播后重设 + 弹窗显示实际输出；版本号改逢十进一 |
| v1.1.1 | **输出设备真修复** | 进程内换设备无效 -> 按 --mmdevice-audio-device **重建 libvlc 实例**；启动先重建再起播；WASAPI 会话核对 |
| v1.1.3 | **撤销 + 扫描目标** | LibraryStore::Snapshot 整份快照 20 步 + Ctrl+Z；扫描本地音乐进「当前选中歌单」 |
| v1.1.4 | **换曲炸音** | 会话音量被系统重置回 100% 后，旧逻辑要等 250ms 才纠回；改为每帧回读、只在不一致时写 |
| v1.1.5 | **沉浸/排序/多选** | 沉浸输出设备、点外部关音量条、频谱跟随设备、歌单/曲目拖动排序（可 Ctrl+Z）、拖动框选多选 |

注：v1.0.10 与 v1.1.0 是同一份二进制，仅编号进位，v1.0.10 的 release 与 tag 已删除。v1.1.2 的包打出后用户又提了撤销需求，合并进 v1.1.3 一起发。

---

## 6. 六个"看起来像玄学"的 bug 与真根因

### 6.1 手机端分享链接导入失败 —— zlib vs raw deflate

- Java 侧 new Deflater(Deflater.BEST_COMPRESSION)（1 参构造）= nowrap=false -> **zlib 包装**（RFC1950，78 9c / 78 da 头 + adler32 尾）。
- C++ 原用 raw deflate（-15）编解码 -> 手机端链接一律 DECODE_FAIL；C++ 生成的链接 Java Inflater() 也解不开。
- 修法：编码用 +15（zlib）；解码先 zlib、失败再 raw 兜底。
- 验证：tools/tmp/sharelink_test.cpp（编成 sharelink_test.exe）+ tools/tmp/mkjava_link_exact.py（Python zlib.compressobj(9, zlib.DEFLATED, 15)）。

### 6.2 导入的歌单没有视频封面

- BiliService::fetchVideo（x/web-interface/view）原来只解析 bvid/cid/title/owner/duration，**没有 data.pic**，VideoInfo 也没有封面字段。
- 分享码导入靠 fetchVideo 逐首补信息 -> 落库 coverUrl 全空 -> 列表/侧栏/封面弹窗都退化成占位（弹窗里还有 if (song->coverUrl.empty()) continue;）。
- 修法：VideoInfo.coverUrl + 解析 pic + 导入时写入 + setSongCover() + 弹窗「补全缺失封面」（26 首约 3 秒）。

### 6.3 歌播到一半自动切歌 —— httpGet 的 8 MiB 截断

- net/HttpClient.cpp 原有一行 if (response->body.size() > 8*1024*1024) break;，缓存下载与「下载歌曲」都走它。
- 超过 8 MiB 的歌只存前一半 -> 切本地播放后播到文件尾 Ended -> checkTrackEnd 判"播完" -> 自动下一首。
- 铁证：缓存目录里三个不同时长（7:08 / 5:51 / 4:52）的文件**大小完全相同 = 8,396,800 字节**（8 MiB + 一个 8 KiB 块）。
- 修法：httpGet(..., size_t maxBytes = 8MiB)，音频缓存/下载传 256 MiB；启动清一次旧截断缓存（标记 cache/.cache-v2-complete，本机清掉 29 个）；兜底——ended 但位置离总时长 >3s 判为损坏，删缓存改走流续播（同一首只重试一次）。

### 6.4 输出设备切换"只改了界面" —— VLC aout 只在创建时读设备

- VLC 3 的 mmdevice 输出在 aout 创建时读一次设备；**进程内一旦建过 aout，后续 libvlc_audio_output_device_set 或媒体项 :mmdevice-audio-device= 基本被忽略**。
- 用 tools/tmp/devicetest.cpp（直接驱动 VlcEngine）实测：起播前设设备（首次）生效；播放中设 + 重载媒体无效；媒体项再重载无效；**重建 libvlc 实例（--aout=mmdevice --mmdevice-audio-device=<id>）生效**。
- 还发现启动顺序 bug：engine_.init() 先跑、之后才读 audio.outputDevice，等于实例创建时没带设备。
- 修法：VlcEngine::switchAudioDevice(id)（释放 player/instance -> 带设备参数重建 -> 重新起播）；启动读完设置就重建实例。
- 校验：AppVolume::findSessionDeviceId() 枚举所有 render endpoint 找本进程会话（**跳过 Expired、优先 Active**），切换后 12 秒内每秒采样；弹窗显示「当前实际输出：xxx（已生效 / 未生效，正在重试）」。VLC 3.0 没有回读当前设备的 API（libvlc_audio_output_device_get 是 4.0 的），别白找。

### 6.5 扫描本地音乐全进"本地音乐"

- finishLocalScan 写死：先 findBySource("LOCAL","本地音乐")，再按标题「本地音乐」，都没有才新建；当前选中歌单根本没参与。
- 修法：扫描目标 = 当前选中歌单（复用 event.songId 存目标 id）；状态栏显示「新增 N 首到「歌单名」」。另加 BILIMUSIC_SCAN_DIR 环境变量跳过文件夹选择框（自动化用）。

### 6.6 UI 自动化点击总是点偏

- tools/tmp/shot3.ps1 用 GetWindowRect 取窗口矩形，点击点 = rect + (x,y)；**截图坐标与点击坐标在部分区域存在约 32px 垂直偏差**（实测点侧栏行要 +32 才准）。
- 教训：每次点击后**必须再截图确认状态变了**，点「删除 / 卸载」这类按钮前更要确认；曾误点打开卸载确认框（已取消，无损失）。

### 6.7 音量条拖了没反应（同设备残留双会话）

- 现象：暂停几小时 / 切过输出设备后，拖动音量条数字在变，但声音大小不受控。
- 排查：`tools/tmp/sessdump.exe` 打印本进程全部音频会话 —— 同一耳机设备上出现两个会话：一个 3%、一个 100%。AppVolume 只绑了其中一个（不出声的），真正的输出会话一直是 100%。
- 修法：AppVolume 绑定该设备上本进程的**全部**会话，调音量时对所有会话同时下发并逐个读回纠偏；会话失效/切设备时整组重枚举。
- 验证：`tools/tmp/twosess_test.cpp` 做 A→B→A 切换复现双会话，两个会话都写到目标值；另可把会话强制改成 100% 观察 pumpVolume 纠回。
- 教训：不要假设「一个进程一条设备一个会话」；VLC 重建 aout 会留下旧会话。

---

## 7. 坑位清单（红线）

1. **httpGet 默认 8 MiB**：任何下载二进制的地方都要显式传 maxBytes，否则静默截断。
2. **NSIS 脚本必须保留 UTF-8 BOM**：scripts/packaging/bilimusic.nsi 是 UTF-8 BOM；edit 工具会剥 BOM，改完用 python utf-8-sig 写回，否则中文安装界面乱码。
3. **VIProductVersion 必须 4 段**："版本号.0"，写死版本号会在进位后过期（现在用 CMake 变量拼接）。
4. **单实例 + 托盘**：CreateMutexW(L"Local/bilimusic-single-instance") + 事件 L"Local/bilimusic-show-window"（源码里是反斜杠分隔）；quitRequested_ 让主循环真正退出（卸载/退出必须用），否则进程残留锁住 exe，链接报 "cannot open output file bilimusic.exe"。
5. **卸载器会延迟自删目录**：不要"先跑 uninstall.exe 再马上装新版"，其延时 rd /s /q 会把刚装好的 payload 删掉（曾把 assets/ 整个删掉，界面全变 "?"）。卸载要等它跑完再装。
6. **ImGui 行要画在子窗口 drawlist 上**：曲目行若用父窗口 drawlist 会盖到表头（v1.0.2 修的就是这个）；点击也必须落在子窗口裁剪区内才生效。
7. **libvlc_media_new_path 要 Windows 反斜杠路径**：正斜杠 C:/... 在部分构建下返回 null（表现为"无法打开文件"）。
8. **miniz 3.0.2 拆分源文件要用 gcc 编**：miniz_tdef.c / miniz_tinfl.c 用 g++ 编报 s_tdefl_num_probes 重定义；另缺 miniz_export.h，项目里手写（MINIZ_EXPORT 定义成空）。
9. **source/ 分叉**：别 merge、别 force push，只读参考。
10. **真实用户数据**：当前 7 歌单 / 249 首（「星露谷」是用户新建的空歌单）。批量改动前 cp 一份 .bak-日期，改完用 python 校验每歌单曲目数。
11. **不要用 shell 内联拼复杂 PowerShell**：写 .ps1 文件再执行（踩过多次引号 / $ 被 bash 吃掉）。
12. **前台长任务（构建/推送）用后台 job**：run_in_background + job_output；前台 120s 会超时。

---

## 8. 数据与运行态

### 8.1 数据目录 C:/Users/amns2333/.bilimusic

| 文件/目录 | 说明 |
|---|---|
| playlists.json | 歌单 + 曲目（与 Java/Android 共用）。顶层 nextPlaylistId / nextSongId / playlists[] / songs[] / titleMigrationVersion；playlist 字段 id/title/createdAt/sourceType/sourceTitle/coverUrl/coverPath；song 字段 id/playlistId/cid/durationMs/sortOrder/bvid/title/artist/coverUrl/localPath |
| settings.json | 键：audio.full_cache、audio.network_cache、audio.outputDevice、audio_quality、cookie_blob、desktop.playmode、desktop.selectedPlaylist、desktop.volume、ui.sidebar_actions_expanded、ui.sidebar_collapsed、window.geometry（cookie_blob 是登录态，**别外传**） |
| cache/ | 整首缓存 bvid_quality.m4s + 标记 .cache-v2-complete |
| covers/ | 歌单封面本地图片 |
| cpp-app.log | C++ 版日志（中文，实时按行追加；1 MiB 自动轮转，共 10 个文件） |
| app.log | Java 版日志（历史） |
| playlists.json.bak-* | 历次备份（保留最近一份即可） |

sourceType 语义：FAV（收藏夹）/ TOVIEW（稍后再看）/ UPLOAD（UP主投稿）/ SEASON（合集）/ LOCAL（本地音乐桶）/ SHARE（分享码导入）/ MANUAL（手动新建）。

### 8.2 运行态

- 安装目录 D:/bilimusic（NSIS 按用户安装，375 个文件，exe 约 6.1 MB + vlc 约 135 MB）。
- 单实例；关窗口默认进托盘，托盘菜单可退出。
- 最近一次安装：v1.1.6，启动日志「bilimusic v1.1.6 启动」。

---

## 9. 调试与验证手册

### 9.1 日志关键词

    grep -a "播放结束，自动下一首" cpp-app.log | tail     # 带 pos/duration/ended，能区分正常播完与异常中断
    grep -a "整首缓存命中|在线播放：|切换到整首缓存播放"    # 播放链路
    grep -a "输出设备核对|设备观察|已按设备重建"           # 输出设备
    grep -a "本地音乐扫描|添加单曲到歌单|撤销上一步"        # 数据操作
    grep -a "缓存不完整|播放提前结束"                      # 缓存损坏兜底
    grep -a "换曲后重新写入应用级音量|会话音量被重置为"      # 音量：换曲写入 / 被系统重置后纠正

### 9.2 环境变量开关

| 变量 | 作用 |
|---|---|
| BILIMUSIC_VLC_DIR | 指定 libvlc.dll 所在目录（自检时用） |
| BILIMUSIC_VLC_VERBOSE=1 | VLC --verbose=2，看 aout 模块与设备选择 |
| BILIMUSIC_SCAN_DIR | 扫描本地音乐时跳过文件夹选择框，直接用该目录（自动化测试用） |

### 9.3 独立测试程序（tools/tmp）

| 程序 | 用途 |
|---|---|
| sharelink_test.cpp/.exe | 分享码编解码（bm://pl/v1/...），支持 zlib 与 raw |
| mkjava_link_exact.py / mkdup_link.py | 用 Python 复刻 Java 端 zlib 编码，造测试链接 |
| devicetest.cpp/.exe | 直接驱动 VlcEngine 验证输出设备切换（打印 WASAPI 会话所在设备） |
| sessprobe.cpp/.exe | 观察换曲时 WASAPI 会话的音量/状态/峰值；可强制把会话改成 1.0 量测 pumpVolume 纠正延迟。启动即静音默认端点，`sessprobe.exe unmute` 恢复 |
| sessdump.cpp/.exe | 只读打印所有音频会话（pid / 设备 / 状态 / 音量），排查「音量写错会话」 |
| twosess_test.cpp/.exe | A→B→A 切换复现同设备双会话，验证音量是否写入全部会话 |
| shot3.ps1 | 置顶 + 截图 + 点击（-clickX -clickY，注意 32px 偏差） |
| dbl2.ps1 | 双击指定坐标 |

独立程序编译示例：

    tools/w64devkit/bin/g++.exe -std=c++20 -O1 -Icpp/src -o tools/tmp/devicetest.exe \
      tools/tmp/devicetest.cpp cpp/src/media/VlcEngine.cpp cpp/src/media/AppVolume.cpp \
      cpp/src/util/AppLog.cpp -lole32 -loleaut32 -luuid -lshlwapi

### 9.4 数据核对片段（改完数据必跑）

    PYTHONIOENCODING=utf-8 python -c "
    import json,io
    d=json.load(io.open(r'C:/Users/amns2333/.bilimusic/playlists.json',encoding='utf-8'))
    for p in d['playlists']:
        print(p['id'], p['title'], p['sourceType'], sum(1 for s in d['songs'] if s['playlistId']==p['id']))
    print('total', len(d['songs']))"

### 9.5 UI 自动化注意

- 每次点击后截图确认（状态栏文字 / 头部标题 / 高亮行）。
- 危险按钮（卸载、删除歌单）先确认弹窗再点。
- 侧栏行 y 坐标容易差 30px：以截图文字中心为准，必要时 +32 试第二次。

---

## 10. 已知问题与建议下一步

> 本节主体写于 2026-11-08；与 v1.1.8 冲突的已就地修正，最新交互改动见 §13。

已知小问题：

- 撤销栈**只在内存**，重启即清空；没有 redo（Ctrl+Shift+Z）。
- 撤销是整份快照，歌多时每步几十 KB，20 步上限；不影响正确性。
- 扫描本地音乐无增量提示；重复文件按 localPath 去重，换路径会重复。
- 「从歌单视频选封面」需要歌单里至少一首带封面的曲目；老数据要手动点一次「补全缺失封面」。
- ~~歌单列表与曲目表都没有手动拖拽排序。~~ v1.1.5 起已有拖拽排序；v1.1.8 加入跟手浮卡、空槽与边缘变速滚动。
- 沉浸式页（openImmersive）已实现但与播放状态耦合深，改动小心。

建议优先级（用户可能提）：

1. Ctrl+Shift+Z 重做 / 撤销栈持久化到 undo.json。
2. ~~歌单内拖拽排序（sortOrder 字段已就绪，缺 UI + LibraryStore::reorderSongs()）。~~ 已完成：v1.1.5 拖动排序；v1.1.8 浮卡 + 边缘滚动。
3. 批量添加单曲（一次粘贴多个 BV / 从一段文本提取所有 BV）。
4. 下载管理页（已下曲目、重下、打开目录）。
5. 播放缓存上限设置（当前无上限，cache/ 会一直涨）。
6. Windows SMTC / 媒体键（ISystemMediaTransportControls）。NetEase 审计结论：fade 包络、预加载、降级重试、SMTC 可参考，但**不要**移植 cloudmusic.dll（只有 16 个导出，播放器是静态链接的）。
7. 无缝衔接（gapless）——VLC 3 不支持，成本高。

---

## 11. 交接约定

1. 语言：代码注释、提交信息、Release notes 用中文；标识符英文。
2. 提交风格：release: vX.Y.Z —— 一句话 / fix(scope): ... / feat(scope): ...。
3. 发版必做：改版本 -> 打包 -> 装 D 盘验证 DisplayVersion 与启动日志 -> commit/tag/push -> gh release create（两个产物 + 校验和）。
4. 不动真实数据：批量操作前备份 playlists.json，用 python 校验前后条目数；不在用户数据上做试验性写入。
5. 不要 force push source/，不要试图合并其分叉历史。
6. 用户偏好：直接干、少解释；改完给实测证据（日志/截图）；发版后给 SHA256 并告知「已装到 D:/bilimusic」。

---

## 12. 十分钟上手路线

1. 读 cpp/README.md（功能清单与截图）。
2. 读 cpp/docs/ROADMAP.md（M1-M5 里程碑与版本历史）。
3. cd cpp && scripts/build.ps1 构建 -> 跑 build/bilimusic.exe，确认能登录、能播。
4. 看 src/app/App.h 的成员（AsyncEvent、UndoEntry、设备观察相关），再粗读 App.cpp 的 startOnlinePlayFor / checkTrackEnd / finishImport / applyOutputDevice / undoLastOperation —— 覆盖 80% 日常改动面。
5. 改网络/下载相关代码前先回看第 7 节坑 1（8 MiB）。
6. 发版照 3.2 抄。

---

## 13. 2026-12 桌面端交互优化（v1.1.8）

> 只列这次新增的入口与坑；背景、用户决定、完整验证见 `docs/PROJECT-MASTER.md` §11，release notes 见 `../../tools/release-notes-v1.1.8.md`。

### 13.1 新文件 / 入口

- `src/ui/DragScroll.h`：纯函数 `Ui::DragScroll::ScrollVelocity` / `ScrollDelta`。56px 热区、速度上限 900px/s、深度平方变速、`dt` 封顶 0.05s；正值为向列表末尾滚。`PlaylistPage.cpp`（拖动 + 框选）与 `Sidebar.cpp` 共用。独立测试 `tests/drag_scroll_test.cpp`。
- `ui/PlaylistPage.h` 的 `PlaylistPageActions` 新增 `nudgeSong / nudgeSongId / nudgeSongDelta`、`undoLast`。`PlaylistPage.cpp` 新增：右键「上移一位 / 下移一位」、悬停 Alt+↑↓、page_menu「撤销上一步（Ctrl+Z）」。
- `App.cpp`：`pageActions.nudgeSong`（完整歌单找 fromIndex；-1 传 from-1，+1 传 from+2——底层 newIndex 是「插到第几行前」）、`pageActions.undoLast` → `undoLastOperation()`、Esc 退多选、搜索过滤时 reorder 索引映射到完整歌单。
- `data/LibraryStore.cpp`：`moveSongWithinPlaylist` / `movePlaylist` 先把删源后的 `target` 归一化，再判 `target == from` → false（原位或原位下一条均为 no-op，不押空撤销点）。

### 13.2 ImGui 拖动绘制约定

- 拖动开始（`IsItemActive` + `IsMouseDragging(...,6px)`）时记 `dragGrabOffsetY = mouse.y - itemRect.min.y`，松手清。
- 行循环画完后，用同一个 child window drawlist：原行矩形覆盖为 `Colors::Bg`（曲目页）/ `Colors::BgSide`（侧栏）+ Divider 边框 = 空槽；在 `mouse.y - dragGrabOffsetY` 画 rowWidth 宽的浮卡（`Colors::Active`、Brand 边框、下移 4px 阴影）；插入线保留。
- 不能用外层窗口 drawlist（会被 child 裁掉或漏到表头上）。侧栏浮卡里用 `CoverImage` 画封面。
- 滚动量用 `DragScroll::ScrollDelta(mouse.y, winTop, winBottom, io.DeltaTime)`；`winTop/winBottom` 必须是当前 child window（`##song_rows` / `##playlist_list`）的 pos/size。`SetScrollY` 要 clamp 到 0..`GetScrollMaxY()`。

### 13.3 容易踩的坑

- **搜索过滤排序**：`currentSongs()` 返回过滤后的列表，拖动索引是过滤后下标；`moveSongWithinPlaylist` 要整表插入下标。App 已用 `visible[targetIndex]->id` 找 `store_.songsOf(...)` 的完整索引；末尾是最后一首可见曲目的完整索引 +1。以后改过滤排序必须保留这一层。
- **下移传 from+2**：底层在 from<target 时会先 --target；传 from+1 会变回原位。
- **Alt+方向键冲突**：全局 ←/→ 是快退/快进 3 秒，两处 seek 判定已加 `!io.KeyAlt`；nudge 还要 `!dragSongActive`，防拖放与 nudge 同帧触发。
- **空撤销点**：`pushUndo` 在 move 之前；move 返回 false 必须 `undoStack_.pop_back()`。
- **状态清理**：删掉纯成功 `setStatus("已…")` 后，若前文是「正在验证…」这类临时句，成功回调要 `setStatus("")`（登录/退出已这样做），否则状态栏会停在旧提示；错误/异步进度/路径/数量说明要留。

### 13.4 验证入口（2026-12-17）

- `scripts/build.ps1` → `build/bilimusic.exe`；`scripts/package.ps1` → `build/dist/bilimusic-cpp-setup.exe` + `bilimusic-cpp-portable-win64.zip`（含自检+冒烟）。
- 安装：`build/dist/bilimusic-cpp-setup.exe /S "/D=D:/bilimusic"`；验证 `HKCU\...\Uninstall\bilimusic` 的 DisplayVersion 与 `cpp-app.log` 的启动行。
- v1.1.8 实测：DisplayVersion 1.1.8，`bilimusic v1.1.8 启动` 日志；package 自检 374 payload files、startup 1004ms、Working Set 212.9MB；g++ 单测通过。
- **未做**：真窗口人工操作验收（浮卡、边缘滚动、Esc、Alt+↑↓ 的真实手感）。

---

### 13.5 发版后补丁：浮卡左移 240px（2026-12-17）

- 用户截图：拖动单曲时红框浮卡只剩 UP 主与时长，序号/标题不见。根因不是图片裁切，是 `ghostMin(rowX, ghostY)` 的 x 用了 content 窗口局部坐标。`rowDraw` 是 child window 的 drawlist，坐标是屏幕系：content 窗口 x=240、`rowX=22`，少加 `windowPos.x` → 浮卡从 22 开始，被 child clip 切掉左侧 240px，正好是 # / 标题列；UP主(702) 与时长(924) 只是侥幸还在可见区。
- 正确写法：`const ImVec2 ghostMin(windowPos.x + rowX, ghostY);`。**y 不要再加 windowPos.y**：`ghostY = io.MousePos.y - dragGrabOffsetY` 本身就是屏幕 y。我第一版错写成 `abs(rowX, ghostY)`，把 y 又加了 ~36，矩形下移而文字留在原 y，截图就变成「空的整宽红框」。
- 同时补 `draggedIndex` 的序号绘制（`ghostMin.x + 48 - numberWidth`），并把时长 x 改成 `ghostMin.x + rowWidth - 30 - durationWidth`，`TextEllipsis` 的 title 宽度/位置自动跟着 ghostMin 走；这些公式现在与普通行 `pos.x + ...` 完全一致。
- 顺带修表头：`UP主` 原来用 `abs(artistX)`，而 `artistX` 本身已是屏幕 x，结果表头比行里歌手（702）右偏 240（943）；改为 `ImVec2(artistX, windowPos.y + tableTop + 9)` 后与行对齐。标题/时长表头原本就是对的。
- 验证：`build.ps1` → 备份旧 exe → 覆盖 D:/bilimusic（sha `DFFA1948…`）→ 重启；CUA 把窗口置前后，用系统鼠标在第 2 行向上轻拖 8px：浮卡显示 `2` + 标题 + UP主 + `5:51`，左右边界=262..1207，松手原位后 `playlists.json` hash 与 mtime 不变。
- **这是发版后补丁，未 bump 版本 / 未重发 GitHub**：v1.1.8 release 的两个资产仍是原构建。要公开修正版需另走 `1.1.9` 的 bump → package → main/tag/release 流程。

---

## 14. 2026-12-18：拖动目标提示 + 歌单内搜索

### 14.1 拖动目标提示

- 新纯函数 `Ui::DragScroll::DestinationIndex(fromIndex, insertionIndex)`：`insertionIndex` 是“插到第几行前”的删前坐标；`> from` 要 -1；原位/原位之后最终等于 from。`tests/drag_scroll_test.cpp` 有断言。
- `PlaylistPage.cpp` 的 `if (dragSongActive)` 中提前求 `draggedIndex`；浮卡画完后 `ImGui::SetTooltip("目标位置：第 %d 位…\n原位置：第 %d 位")`；`filtering` 时写“搜索结果第 N 位”；` DestinationIndex` 为 from 时加「（原位）」。松手 dragSongActive=false 自动消失。

### 14.2 歌单内搜索（重要：currentSongs 永远是完整歌单）

- `App::currentSongs()` **不再过滤**；`App::visibleSongs()` 才应用 `playlistSearchText_`。`DrawPlaylistPage`、`selectAll`、过滤后 reorder 的 `visible` 映射三处用 `visibleSongs()`；播放/下一首/随机/预取/队列/封面候选/backfill 继续用 `currentSongs()`。**以后加功能别把 visibleSongs 传进队列逻辑**。
- `DrawPlaylistPage` 签名末增 `bool* searchFocusRequested = nullptr`；`App` 新增 `playlistSearchFocusPending_`，`draw()` 在 `!io.WantTextInput` 时处理 Ctrl+F 并设 true；页面发 `ImGui::SetKeyboardFocusHere()` 后清 flag。
- 搜索控件：`InputTextWithHint("##playlist_search", "搜索歌曲 / UP 主（Ctrl+F）")`；有字时显示 `匹配 {songs.size()} / {store.songCount} 首`，并在左侧画 GhostButton「清空」（`search_clear`）；过滤后宽度阈值 60（未过滤 160），防止窄窗口输入后搜索框消失。`selectPlaylist` 清空 `playlistSearch_` 与 text。
- 空列表（`songs.empty()`）区分 `filtering`：有 query 显示「没有找到匹配的曲目。换个关键词，或点上方「清空」。」而非「这个歌单还没有曲目。」
- 实测：CUA system mouse 拖到第3位→tooltip「目标位置：第3位 / 原位置：第2位」，拖回→「第2位（原位）」，松手消失，playlists.json hash 不变；Ctrl+F 后直接 type 2022→匹配1/27；清空→27；zzzz→匹配0/27+空态；再清空。

### 14.3 结果 & 状态

- 安装 D:/bilimusic sha256 `0E9A94B6B89EF75B3B90E08D31BD43D8C930EFEDA8BC2972F91D270162840464`（6,249,152 B）；旧备份 `bilimusic.exe.bak-20261218-193058`（DFFA…）；DisplayVersion 1.1.8（未 bump）。
- 同一轮 Android 用 `filterSongsByQuery` / `fullMoveIndexForFilteredDrag`（见 `SongDragMath.kt`）；31/31 tests；APK 82B12D70…（1.3.0/13，未发版）。

### 14.4 版本 1.1.9 / Windows 中文输入法候选框（2026-12-18）

- 症状：在搜索框输入中文时，IME 候选条在窗口左上角，不是搜索框光标处。
- 根因（第三方库默认）：`third_party/imgui/imgui.cpp:1311-1313` 在非 MSVC 且未定义 `IMGUI_ENABLE_WIN32_DEFAULT_IME_FUNCTIONS` 时，自动定义 `IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS`。`imconfig.h:42` 说明：MinGW 要显式启用宏并 `-limm32`。CMake 原来两样都没做 → `Platform_SetImeDataFn_DefaultImpl` 为空，候选窗不跟随 `InputPos`。
- 修：`CMakeLists.txt` WIN32 分支 `target_link_libraries(imgui PUBLIC opengl32 imm32)` + `target_compile_definitions(imgui PRIVATE IMGUI_ENABLE_WIN32_DEFAULT_IME_FUNCTIONS)`。`imgui_impl_glfw` 已设 `PlatformHandleRaw=HWND`，默认回调随后会 `ImmSetCompositionWindow` / `ImmSetCandidateWindow`。
- 验证：`build/CMakeFiles/imgui.dir/flags.make` 的 CXX_DEFINES 含宏、`build/CMakeFiles/bilimusic.dir/linkLibs.rsp` 含 `-limm32`；build.ps1 成功；`package.ps1 -SkipBuild -SkipRuntime` → setup 1.1.9 sha C40E…；NSIS 安装 exit 0，DisplayVersion 1.1.9、filever 1.1.9.0、sha 720D45F3… == build，log 19:48:20 `bilimusic v1.1.9 启动`。按用户要求未跑单测/冒烟，IME 定位由用户实机确认。

---

## 15. 2026-12-26 C++ v1.2.0：卸载段防误删加固

- 背景：HiBit Uninstaller 4.0.10 的「剩余项清理」按名字误删了旧开发目录、Documents 旧备份、`.bilimusic` 等 20,819 项（细节见 `docs/HANDOVER-2026-12-26.md` §6）。
- 改动仅 `scripts/packaging/bilimusic.nsi` 的卸载段：任务栏 `bilimusic.lnk` 精确删除；删数据的询问默认改「否（保留）」（`MB_DEFBUTTON2`）；卸载确认页加防 HiBit 提醒；写临时 bat 前先清 `$TEMP\bilimusic-uninstall.bat`。未碰 MuiCache / AppListBackup / CloudStore / FeatureUsage 等共享项。
- 未改播放器代码；版本 1.1.9 → 1.2.0（逢十进一）。`build/bilimusic.exe` 1.2.0.0；setup 33,752,298 B sha256 `15E20513…AF51`；portable 63,703,219 B sha256 `2C8B8A6D…67FE`。
---

## 16. 2026-12-26 C++ v1.2.1：覆盖安装保护 + 有效源码缩减

- **覆盖安装**：`bilimusic.nsi` 的 `.onInit` 检测 `bilimusic.exe` 是否运行；运行则 MessageBox「检测到 bilimusic 正在运行」→ 确认后 `taskkill /F /T` → 等最多约 3 秒退出 → 继续安装；选否 Abort；静默 `/S` 自动关闭旧版。
- **根因与修法**：v24 用 `nsExec::Exec 'cmd.exe /C "$SYSDIR\tasklist.exe" ... | find.exe ...'`，cmd 的引号规则使返回码为 1，检测永不命中；v25 改 `nsExec::ExecToStack '"$SYSDIR\tasklist.exe" /FI "IMAGENAME eq bilimusic.exe" /NH'` + NSIS 内置 `StrCpy` 循环搜索 `bilimusic.exe`（NSIS 探针 rc=0 命中），并在真实旧版运行时验证：提示 → 关闭 → 37% 安装 → 完成。
- **有效源码缩减**：11,779 → 11,129（−650，−5.52%）；改动 util/net/data/bili/media/Components；不改界面与外部行为；Android 未改；详见 `docs/CODE-SIZE-50-PLAN.md`。
- 版本 1.2.0 → 1.2.1。
---

## 17. 2026-12-29 C++ v1.2.2：实时轮转日志

- `AppLog`：保留 info/warn/error 接口；`std::mutex` 串行化，每条用 `WriteFile(FILE_APPEND_DATA)` 立即写盘；仍是 `~/.bilimusic/cpp-app.log` 与中文按行格式。
- 轮转：每文件 1 MiB，共 10 个（当前 `cpp-app.log` + `cpp-app.1.log`…`cpp-app.9.log`），最旧自动淘汰，稳态约 10 MiB；单条超过 1 MiB 会截断。
- 首次升级的 27.6 MB 旧日志保留尾部约 1 MiB 的完整行，随后轮为 `cpp-app.1.log`。
- 设置页新增「打开日志目录」按钮及“日志实时写入 · 10 个文件 × 1 MiB 自动轮转”说明。
- 版本 1.2.1 → 1.2.2；Android 未改。

---

## 18. 2027-01-02 C++ v1.3.0：Aurora Glass 界面、沉浸式完善、本机 WE 视频壁纸

- **侧栏平铺工具条**：Sidebar.cpp 底部改为 4×2 常驻入口（正在播放/本地音乐/输出设备/游戏放歌/背景/播放缓存/导入歌单/设置）；Sidebar.h 新增 openBackgroundPanel；App 接入 drawBackgroundPanel 玻璃面板（六种背景 + 频谱开关）。
- **玻璃二级菜单**：新增 MenuBlur.cpp/.h 对 ImGui drawData 做 main/popup 双层 FBO 合成——只有真正的 Popup 窗口（不含 Tooltip）触发景深；main 两遍分离高斯模糊 + 压暗，popup 层保持清晰并透出模糊背景，SDF 外侧投影；有真弹窗时 Tooltip 跟随 popup 层。Theme.h Dialog 改为半透明玻璃 (0x12,0x14,0x1C,156)。
- **修复模态泛白**：ImGui 1.93 StyleColorsDark 默认把 ImGuiCol_ModalWindowDimBg 设为浅灰白 (0.80,0.80,0.80,0.35)，Ui::InitStyle 统一覆盖为黑色 (0,0,0,0.40)。
- **沉浸式**：5 秒无操作渐隐；左侧播放器常驻并在顶部栏隐去后 0.65 秒缓慢居中（回位 0.45 秒）；顶部栏/右侧舞台独立透明度，播放器居中时舞台让位；顶部齿轮「沉浸设置」（ui.immersive_keep_right 保留右侧卡片、ui.immersive_no_center 空闲时不居中，均默认关）；音量区滚轮调节并持久化；喇叭/音量条/百分比对齐；删除封面后两个取色圆圈；快捷键弹窗守卫改用 AnyPopup 查询。
- **背景与清晰度**：WeWallpaper.* 本机 WE 壁纸扫描（视频 28 / 场景 100 / 网页 15 / 预设 7，共 150）；libVLC vmem 视频背景静音循环，显示尺寸联动 1280×800 / 1600×900 / 1920×1080 三档上限并重启解码；WebSceneWallpaper.* 为环境变量 BILIMUSIC_WE_SCENE_PROTO 开启的 WebView2 + WebWallGL Scene 原型（原型依赖只复制到 build，不进安装包/设置）。
- **同批功能**：本地音质胶囊、本地音乐扫描、单曲剪贴板识别、倍速/保持音调、整首缓存/下载、游戏内放歌（VB-CABLE 官方包随安装包分发）、歌单导入（收藏夹/UP主/合集/链接/分享码）、拖动排序与撤销等。
- 版本 1.2.2 → 1.3.0；发版产物 build/dist/bilimusic-cpp-setup.exe 与 bilimusic-cpp-portable-win64.zip。

---

## 19. 2027-01-02 C++ v1.3.1：场景/网页壁纸接入、性能优化、无缝切换与标题滚动

- **场景 / 网页壁纸**：WebSceneWallpaper.* 正式接入本机 WE Scene / Web 壁纸（WebView2 + WebWallGL，页面 URL 带 profile 参数）；窗口态按实际窗口像素、全屏/大窗口按主显示器原生分辨率（最高 3840×2160，JPEG q82，约 30fps）离屏抓帧；宿主窗口始终位于屏幕外，隐藏/最小化暂停、失焦降帧。index.html 按 profile 设置 fps / renderDpr / quality。打包包含 WebView2Loader.dll 与 assets/webwallgl/*。
- **视频壁纸自适应解码**：WeWallpaper.* 按渲染区 cover 需求以 128 步进选择解码上限（最大 3840×2160，250ms 防抖），不再固定 1080p 封顶。
- **性能优化**：VLC 后台初始化 + 启动画面、壁纸库预览后台 152×84 缩略图、场景 JPEG 异步解码（独立线程 + RGB 免拷贝）、主循环前台 60fps / 失焦 30fps、壁纸失焦降帧。4K 场景同条件实测整进程树 CPU 约 2.56 → 1.31 核（−49%），私有内存约 1956 → 1113 MB。
- **无缝壁纸**：场景/视频保留上一帧并在新首帧后约 280ms 淡入；启动使用 .bilimusic/cache/wallpaper-last.bin 缓存占位（RGB，最大宽 1600），无缓存用预览缩略图；跨类型切换用上一模块保留帧占位（硬切）。
- **WE 性能档位**：ui.we_performance = saver / balanced（默认）/ high；设置与背景面板可选，切换后重载当前壁纸。场景抓帧 saver 约 70% 分辨率、24fps、renderDpr 0.75、低后处理；balanced 窗口像素 / 全屏原生、30fps、medium；high 始终屏幕原生、30fps、high。视频同步按档位调整目标尺寸与上传帧率。
- **沉浸式标题**：封面在左侧与居中布局均以封面中心为轴居中；长标题单向向左循环滚动（ui.title_marquee，默认开；主设置与沉浸设置可开关；开头停 1.2s，周期 = 标题全宽 + 72px）；短标题居中静止、关闭时居中省略。
- **窗口**：main.cpp 设 GLFW_AUTO_ICONIFY=false，修复全屏失焦被 GLFW 自动最小化。
- 版本 1.3.0 → 1.3.1；发版产物 build/dist/bilimusic-cpp-setup.exe 与 bilimusic-cpp-portable-win64.zip；Android 未改。
