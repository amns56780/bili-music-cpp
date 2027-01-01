# 路线图（C++ 桌面版）

目标：在保留 Kotlin/Java 版的同时，用 C++ 做一版原生桌面端。**M1–M5 已全部完成，当前版本 v1.3.0，可日常使用。**

## M1 · 工程骨架 + 播放内核（已完成）

- [x] CMake + MinGW-w64（w64devkit）构建，不依赖 Qt / vcpkg / Visual Studio
- [x] 依赖源码内嵌：Dear ImGui 1.93.0、GLFW 3.5.1、nlohmann/json 3.12.0
- [x] 深色 UI 骨架：左侧歌单栏、右侧曲目表、底部播放条（暂停/停止/进度/音量）
- [x] 读取 Java 版数据文件 `%USERPROFILE%\.bilimusic\playlists.json`（字段完全兼容）
- [x] libVLC 运行时加载：优先 `exe 所在目录\vlc`，其次 `BILIMUSIC_VLC_DIR`、系统安装的 VLC
- [x] 本地文件播放 / 进度显示 / seek / 音量（已实测：本地音乐 38 首，双击播放进度正常推进）
- [x] 静态链接 MinGW 运行时（免 libstdc++-6.dll 等依赖，单 exe 可直接启动）

## M1.5 · UI 与模块化组件（已完成）

- [x] 无边框自绘标题栏（拖动 / 双击最大化 / 最小化 / 最大化 / 还原 / 关闭）
- [x] 侧栏 / 歌单页 / 播放条三个页面模块，布局尺寸与 Java 版 BmDimens 对齐
- [x] 可复用控件库：IconButton、PrimaryButton、GhostButton、SidebarAction、PlayCircleButton、ThinSlider、CoverPlaceholder、TagChip
- [x] Material Icons 字体合并进正文字体，按钮图标与 Java 版对应
- [x] 播放模式按钮、上一首/下一首、进度拖动、音量拖动已接到 libVLC
- [x] emoji 标题显示降级（最初替换成音符图标；v1.0.x 已升级为彩色 emoji，见下）

## M1.6 · 交互与渲染修复（已完成）

- [x] 应用级音量：WASAPI ISimpleAudioVolume，音量绕开 VLC（即时生效），不可用时回退 libvlc
- [x] 原生无边框窗口：WM_NCHITTEST → HTCAPTION 系统拖动、HT* 四边缩放、WM_NCCALCSIZE 去边框、WM_GETMINMAXINFO 工作区最大化
- [x] 封面圆角/头像抗锯齿：渐变条带 + 四角扇形（AA），不再有逐行台阶
- [x] 修复音量条每帧被重置回 80% 的问题

## M2 · B 站接口与在线播放（已完成）

- [x] WBI 签名（nav → mixin_key 重排、wts、md5 w_rid，24h 缓存）
- [x] Cookie 与 Java 版共用 settings.json（cookie_blob），启动校验 nav、显示昵称/UID
- [x] 登录弹窗（粘贴 Cookie）/ 退出登录
- [x] view 接口取 cid/标题/UP主；wbi/playurl 取流 + 强刷 key 重试 + 备选接口
- [x] 音质降级链（指定档位 → 192K → 132K → 64K → 最高带宽）与 durl 兜底
- [x] 在线播放（libVLC + Referer/UA）、上一首/下一首自动取流、粘贴 BV 弹窗
- [x] 音质档位 UI（自动/192K/132K/64K/Hi-Res/杜比，写入 audio_quality 与 Java 共用）
- [x] 备用 URL 自动切换 + 起播无进度时强制重新取流（URL 过期兜底）
- [x] 网络缓存 20s（后可配置 2/5/10/20s，默认 5）
- [x] 扫码登录（qrcodegen 编码 + poll 轮询 + Set-Cookie 导入）

## M3 · 歌单导入与管理（已完成）

- [x] 收藏夹列表 / 稍后再看 / UP主投稿 / 合集（season）导入，实时进度条
- [x] 歌单新建 / 重命名 / 删除 / 排序（重名规则对齐 Java 版：覆盖 / 自动重命名 (n) / 取消）
- [x] 曲目多选：复制到歌单 / 移动到歌单 / 批量删除（按 bvid+cid 去重）
- [x] 歌单封面：从视频封面选 / 本地图片 / 渐变占位；网络封面异步缓存
- [x] 离线缓存：下载当前曲目到 ~/.bilimusic/downloads/
- [x] 本地音乐扫描（mp3/flac/wav/m4a/aac/ogg/opus/wma/ape）

## M4 · 体验对齐（已完成）

- [x] 封面图（网络图异步缓存 + 自定义本地图，ContentScale.Crop 裁切）
- [x] 沉浸模式（自下而上滑入 / 壁纸模糊背景 / 真实频谱 / 全屏 / 滚轮音量 / 鼠标空闲隐藏）
- [x] 播放模式（顺序 / 列表循环 / 单曲循环 / 随机）
- [x] 系统托盘（图标 + 菜单；关闭收进托盘）
- [x] 全局媒体键 + Ctrl+Alt+Space/←/→/H
- [x] 窗口内快捷键：空格、←/→ 3s、[ / ]
- [x] 定时关闭、防熄屏
- [x] 输出设备选择（WASAPI/mmdevice 枚举 + 切换 + 持久化；VLC 枚举失败用 IMMDeviceEnumerator 兜底）
- [x] 播放队列面板（高亮当前、点击切歌）
- [x] 整首缓存 + 预取下一首（`~/.bilimusic/cache`，命中即本地播放）
- [x] 侧栏整体折叠 + 底部功能入口折叠

## M5 · 打包分发（已完成）

- [x] 内置 VLC（复用 Java 版 portable 的 vlc/ 目录：libvlc + libvlccore + plugins，369 文件 / 135MB）
- [x] 免安装 zip（60.6MB）+ **NSIS 安装向导**（32.1MB，MUI2 简体中文，按用户安装免 UAC）
    - 历史：早期用 7zSD.sfx + py7zr 写 LZMA1 载荷；自定义 SFX 曾被卡巴斯基删文件，已废弃并换成官方 NSIS
- [x] 体积/内存/启动时间对比 Java 版：启动 0.66–0.81s、Working Set 215–241MB（Java 版约 3.2s / 430MB）
- [x] exe VERSIONINFO / 安装器图标 / 注册表 DisplayVersion 统一来自 CMake VERSION

## 版本号规则（自 v1.1.0 起）

`major.minor.patch`，逢十进一：`1.1.9 → 1.2.0`、`1.9.9 → 2.0.0`。来源只有 `CMakeLists.txt`。

## v1.3.0（2027-01-02）

- [x] 侧栏平铺工具条（8 入口）+ 玻璃背景快速选择面板
- [x] 玻璃二级菜单（主层高斯模糊压暗 + popup 层清晰玻璃 + 投影；Tooltip 不再误触发）
- [x] 修复模态压暗为浅灰白导致的整屏泛白
- [x] 沉浸式：5 秒渐隐、左侧播放器空闲缓慢居中、顶部齿轮沉浸设置（保留右侧卡片 / 空闲时不居中）、音量滚轮、对齐、去圆圈
- [x] 本机 Wallpaper Engine 视频壁纸库 + 视频背景 1280/1600/1920 三档分辨率
- [x] 版本号 1.2.2 → 1.3.0（GitHub Release v1.3.0）

## v1.2.2（2026-12-29）

- [x] 实时轮转日志：逐条落盘 + 互斥锁；1 MiB × 10 文件（约 10 MiB）；旧超大日志首次只留最近约 1 MiB 完整行
- [x] 设置页「打开日志目录」入口与说明；README 同步
- [x] 版本号 1.2.1 → 1.2.2（GitHub Release v1.2.2）

## v1.2.1（2026-12-26）

- [x] NSIS 覆盖安装保护：启动时检测 bilimusic.exe 运行 → 确认关闭旧实例 → 继续安装（ExecToStack+StrCpy；静默自动关）
- [x] C++ 有效源码 11,779 → 11,129（−5.52%）；不改外部行为，Android 未改
- [x] 版本号 1.2.0 → 1.2.1（GitHub Release v1.2.1）

## v1.2.0（2026-12-26）

- [x] NSIS 卸载段加固：精确删任务栏 `bilimusic.lnk`；删数据询问默认「否（保留）」；卸载确认页防 HiBit 提醒；写 bat 前清 `$TEMP` 残留
- [x] 交接文档：HiBit 20,819 已查清、`.bilimusic` 已从 HiBit 备份恢复（68/68 SHA256 一致）、防复发说明
- [x] 版本号 1.1.9 → 1.2.0（GitHub Release v1.2.0）

## v1.1.9（2026-12-18）

- [x] 拖动目标位置文字提示（第 N 位 / 原位置 / 原位 / 搜索结果），松手消失；DestinationIndex 纯函数+测试
- [x] 修拖动浮卡缺 windowPos.x 的坐标位移；UP主表头对齐
- [x] 歌单内搜索：Ctrl+F、匹配计数、清空、空态；currentSongs 完整队列 vs visibleSongs 仅显示/全选/排序映射
- [x] Windows IME：CMake 启用 `IMGUI_ENABLE_WIN32_DEFAULT_IME_FUNCTIONS` 并链接 `imm32`，候选框跟随搜索框
- [x] 版本号 1.1.8 → 1.1.9（本轮先构建/安装，未发 GitHub release）

## v1.1.8（2026-12-17）

- [x] 拖动排序：跟手浮卡 + 空槽 + 插入线；56px 距离平方变速自动滚动，曲目页/侧栏共用
- [x] 右键上移/下移 + Alt+↑/↓；更多菜单「撤销上一步（Ctrl+Z）」
- [x] 去掉排序成功状态栏回执；清理其余纯成功状态文案
- [x] 修复：搜索过滤后拖动落点错位、空撤销、Esc 退多选、选中行底色

## v1.1.5（2026-11-12）

- [x] 沉浸模式：输出设备按钮 + 弹窗（切换后立即生效、从当前位置续播）
- [x] 沉浸模式：点击音量面板外任意位置隐藏音量条
- [x] 音律条：抓 App 当前输出设备（不是系统默认设备），切换设备时自动重建 WASAPI loopback
- [x] 沉浸输出设备弹窗：圆角 + 内边距样式，选中设备品牌色高亮
- [x] 歌单列表 / 歌单内曲目拖拽排序（写回 sortOrder / 数组顺序，可 Ctrl+Z 撤销）
- [x] 拖拽体验：拖起行高亮 + ResizeNS 光标，拖到列表上下边缘自动滚动
- [x] 修复曲目拖拽后内存未重排导致界面不即时更新的问题
- [x] 修复热切换输出设备后音量调不动：WASAPI 音量会话改绑新设备（启动时也按已保存设备绑定）
- [x] 多选模式：拖动框选（类似 Windows 资源管理器）
- [x] 基于 v1.1.4，包含换曲音量修复

## v1.1.4（2026-11-09）

- [x] 修复换曲瞬间「突然变响」：系统把 WASAPI 会话音量重置为 100% 后，pumpVolume 以前要等最多 250ms 才纠回
- [x] pumpVolume 改为每帧回读真实会话电平、只在不一致时写（避免每帧写导致的爆音）
- [x] 会话重试节流 500ms -> 100ms，起播/换曲清零；VLC 回退分支同样每帧回读

## v1.1.3（2026-11-07）

- [x] Ctrl+Z 撤销上一步（LibraryStore::Snapshot 整份快照，最多 20 步）
- [x] 覆盖：新建/重命名/删除歌单、删曲目、导入、添加单曲、扫描、复制/移动、换封面

## v1.1.2（2026-11-07）

- [x] 扫描本地音乐改为进「当前选中的歌单」（原来写死进「本地音乐」）
- [x] 状态栏显示目标歌单名；支持 BILIMUSIC_SCAN_DIR 直接指定目录

## v1.1.1（2026-11-07）

- [x] 输出设备切换改为「重建 libvlc 实例（--mmdevice-audio-device）+ 重新起播」，实测生效
- [x] 启动时按已保存设备重建实例（原来 init 后再设，无效）
- [x] WASAPI 会话核对（跳过 Expired、优先 Active）+ 切换后 12 秒观察
- [x] 弹窗显示「当前实际输出 + 已生效/未生效」

## v1.1.0（2026-11-07）

- 编号调整：原 v1.0.10 直接进位为 v1.1.0（内容相同）
- 输出设备切换修复（aout 钉 mmdevice + 起播后重设校验 + 弹窗显示实际输出）

## v1.0.10（2026-11-07）

- [x] 修复输出设备切换无效：aout 模块先钉 mmdevice，起播后在活 player 上重设 + 回读重试
- [x] WASAPI 会话级校验（AppVolume::findSessionDeviceId），确认过的设备不重复核对
- [x] 输出设备弹窗显示「当前实际输出 + 已生效/未生效」

## v1.0.9（2026-11-07）

- [x] 粘贴框「添加到歌单」：BV / 链接 → 当前歌单（取 view 信息，bvid+cid 去重）

## v1.0.8（2026-11-06）

- [x] httpGet 增加 maxBytes（默认 8 MiB），音频缓存/下载放宽到 256 MiB —— 修复「播一半就切歌」
- [x] 升级时清理旧版截断缓存（标记文件 .cache-v2-complete）
- [x] ended 但位置远未到结尾 → 判定缓存损坏，删缓存 + 改走在线流续播（单曲只重试一次）
- [x] 自动切歌日志带上 pos / duration / ended，便于定位

## v1.0.7（2026-11-06）

- [x] view 接口解析 `pic`，VideoInfo 增加 coverUrl
- [x] 分享链接导入写入 coverUrl（新导入直接带封面）
- [x] 「从歌单视频选封面」新增「补全缺失封面」，回填老歌单的空封面（LibraryStore::setSongCover）

## v1.0.6（2026-11-06）

- [x] 分享链接改用 zlib 包装（对齐 Java Deflater），修复手机端链接导入失败
- [x] 解码同时兼容 zlib 与 raw（老链接不失效）
- [x] 同名歌单导入确认：覆盖 / 自动重命名「名字 (2)」/ 取消（分享链接同样适用）

## v1.0.5（2026-11-06）

- [x] 「导入歌单」加入「分享链接」入口（粘贴 bm:// 链接直接导入）
- [x] 导入弹窗按钮改为中性灰（比对话框底色淡一档），不再用品牌红

## v1.0.4（2026-11-06）

- [x] 歌单分享链接 `bm://pl/v1/…`（编解码与 Java 版 PlaylistShareCodec 一致，base64url + raw deflate）
- [x] 粘贴分享链接导入整个歌单（逐首取 view 信息，新建歌单，不复用同来源）
- [x] 下载前确认弹窗（设置里也能看到保存目录）
- [x] 歌单内搜索（标题 / UP 主子串过滤，参与播放顺序）
- [x] 引入 miniz（public domain）做 raw deflate/inflate，third_party/miniz

## v1.0.3（2026-11-06）

- [x] 单实例保护（CreateMutex + 命名事件把已有窗口唤到前台，托盘隐藏也能拉回）
- [x] 侧栏「设置」入口：版本、数据目录、打开数据目录、播放缓存设置
- [x] 应用内卸载：可选保留 / 删除歌单与登录（默认保留），延迟批处理 → 静默卸载

## v1.0.2（2026-11-06）

- [x] 曲目表滚动裁剪修复（行内容改画在子窗口 draw list，不再漏到表头）
- [x] 「时长」表头与数值右对齐
- [x] 歌单页「随机播放」按钮（首曲随机 + 洗牌）
- [x] 「播放全部」图标垂直居中
- [x] 随机播放改洗牌袋（一轮不重复、播完重洗）
- [x] 定时关闭改「本曲播完再停」
- [x] 播放中假死看门狗（12s 不动 → 重建 + 回位）
- [x] 输出设备切换后重载并回位
- [x] 顺序播放到末尾停止
- [x] 音量曲线对齐 Java（低音量段）
- [x] 播放模式记忆 `desktop.playmode`

## v1.0.x 增补（v1.0.0 之后）

- [x] 自动切歌（收进托盘也生效）：`App::tick()` 从 `draw()` 移出 + `VlcEngine::ended()`
- [x] 进度条大跨度 seek 不回弹：15s 预览保持 + 1.2s 重试 + 3s 硬重载
- [x] 彩色 emoji（EmojiAtlas，D2D/DWrite 光栅化 + 富文本混排）
- [x] 输出设备枚举兜底（WASAPI IMMDeviceEnumerator）
- [x] 侧栏「功能」折叠箭头 / 每行 ? 提示
- [x] 任务栏图标（AUMID + 数字图标 ID）
- [x] 整首缓存开关（`audio.full_cache`）

## 功能对等清单

| 能力 | Java 版 | C++ 版 | 状态 |
| --- | --- | --- | --- |
| 本地音乐播放 | 支持 | 支持 | ✅ |
| 在线播放（WBI 取流） | 支持 | 支持 | ✅ |
| 扫码/Cookie 登录 | 支持 | 支持 | ✅ |
| 四种来源导入歌单 | 支持 | 支持 | ✅ |
| 歌单重名处理 | 支持 | 支持 | ✅ |
| 离线缓存 | 支持 | 支持 | ✅ |
| 沉浸模式 / 封面 | 支持 | 支持 | ✅ |
| 歌词页 | 无 | 无 | —（两边都没做） |
| 托盘 / 全局快捷键 / 防熄屏 | 支持 | 支持 | ✅ |
| 单实例保护 | 支持（SingleInstance.kt） | **缺** | 待做 |
| 打包体积/内存/启动 | zip 132.6MB、setup 102.7MB、~430MB、~3.2s | zip 60.6MB、setup 32.1MB、215–241MB、0.66–0.81s | ✅ |

## 后续（按优先级）

- **P0** 文档保持真实（README / ROADMAP 与代码同步）；每次发版 bump CMake VERSION
- **P1** 单实例保护：`CreateMutex` + 激活已有窗口，避免安装版/开发版/多开抢数据
- **P1** seek 稳定性：改用 libVLC 媒体播放器事件（PositionChanged / EndReached）替代轮询兜底
- **P1** 输出设备：切换后做实际路由验证（WASAPI 会话/设备峰值），必要时重启 player 生效
- **P2** `App.cpp`（约 3300 行）拆成 PlayerController / PlaylistController / AuthController；补关键路径测试
- **P2** 统一富文本：队列/弹窗剩余 `TextUnformatted` 调用改用 Rich text
- **P3** 性能：封面/emoji 纹理缓存上限、日志轮转、启动预加载

## 技术决策记录

- **UI 用 Dear ImGui 而不是 Qt**：M1 阶段优先「零第三方 SDK、构建简单、立刻能迭代」。Qt 需要安装 Qt SDK（几 GB）或 vcpkg 编译数小时，对当前目标不划算。ImGui 外观可定制到接近深色音乐播放器，但复杂动画/富文本能力有限；如果后续需要在 UI 上投入更多，可以评估迁移到 Qt6（业务层与 UI 解耦）。
- **libVLC 动态加载（LoadLibrary + GetProcAddress）**：不依赖 VLC SDK 头文件/import lib，打包时只要带 libvlc.dll + libvlccore.dll + plugins 即可。
- **WASAPI 应用级音量而不是 VLC 音量**：VLC 的音量写入自带短斜坡，高频重写会周期性爆音；改用会话级音量后拖动即时生效，且不会被换曲重置。
- **数据格式与 Java 版共用**：playlists.json / settings.json 直接读写，两个版本可以来回切换。
- **MinGW 静态链接**：避免安装版还要附带 libstdc++/libgcc/winpthread 三个 DLL。
- **安装器用官方 NSIS，不用自制 SFX**：7zSD 自定义 SFX 会被杀软误报删文件；NSIS 3.10 的 MUI2 体积更小、可按用户安装、可静默安装。
