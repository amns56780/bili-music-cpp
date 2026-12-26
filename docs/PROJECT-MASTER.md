# BiliMusic · 项目总纲（长期文档）

> 最后更新：2026-12-26 ｜ 当前版本：**C++ 桌面版 v1.2.0** · **安卓版 v1.3.3**（GitHub 最新 release：C++ v1.2.0 / Android v1.3.3）
> **最新交接（先读）**：`docs/HANDOVER-2026-12-26.md`（当前状态 / 待办 / 20,819 已查清与 .bilimusic 恢复）。
> 本文是**长期文档**：项目结构、约定、发布流程、历史、待办。新 agent 先读 `AGENTS.md`，再读本文。
> 细节补充：`cpp/docs/HANDOVER-AI.md`（C++，约 26KB，含根因/证据）、`source/HANDOVER.md`（安卓旧稿 2026-11-05，只作参考）。2026-12-26 当前快照另见 `HANDOVER-2026-12-26.md`。
> 本文在 `F:/BiliMusic/docs/PROJECT-MASTER.md`，仓库里有同步副本 `cpp/docs/PROJECT-MASTER.md` 与 `source/docs/PROJECT-MASTER.md`。改一处要同步。

---

## 0. 三十秒

- BiliMusic = B 站音频播放器。用户日常用的是 **C++ 桌面版**（`F:/BiliMusic/cpp`）；手机用 **安卓版**（`F:/BiliMusic/source/app`）。
- `source/` 里还有旧的 Kotlin Compose 桌面版（`source/desktop`，packageVersion 1.2.1）——历史参考实现，**不是**主力桌面端。
- 用户数据在 `C:/Users/amns2333/.bilimusic`（**真实数据，别乱删**；与 Java 版共用）。已安装的桌面版通常在 `D:/bilimusic`（**2026-12-26 11:32 重装 v1.1.9；v1.2.0 已于 2026-12-26 发布（未自动安装）**；`.bilimusic` 于 11:56 从 HiBit 备份恢复，见交接 §6）。
- 根目录 `F:/BiliMusic` **不是 git 仓库**；两个git仓库是 `cpp/`（bili-music-cpp）和 `source/`（bili-music）。

## 1. 路径与仓库

| 路径 | 是什么 | Git / 状态 |
|---|---|---|
| `F:/BiliMusic/cpp` | C++ 桌面版（主力） | `github.com/amns56780/bili-music-cpp`，main @ `d8465fd`，tag v1.2.0 |
| `F:/BiliMusic/source` | Kotlin 仓库：`app/` 安卓、`shared/` 安卓共享层、`desktop/` 旧 Kotlin 桌面版 | `github.com/amns56780/bili-music`，origin/main @ `7b93e57`，tag v1.3.3；**本地当前检出 `fix/android-drag`** |
| `F:/BiliMusic/AGENTS.md` | 新 agent 入口 | 本地（不入库） |
| `F:/BiliMusic/docs/PROJECT-MASTER.md` | 本文 | 本地 + 两个仓库的 `docs/` 副本 |
| `F:/BiliMusic/tools` | 工具链（w64devkit / cmake / nsis / 7zip）、截图点击脚本、临时测试程序 | 本地 |
| `C:/Users/amns2333/.bilimusic` | 用户数据：playlists.json / settings.json / cache / stream-cache / cpp-app.log | 用户数据 |
| `D:/bilimusic` | C++ 版安装目录（2026-12-26 用户刚卸载测试安装器；以现场为准） | 安装目录 |
| `F:/BiliMusic-archive/releases` | 历史安装包归档 | 本地 |

**source 仓库注意**：本地 `main`（`2187466`）与 `origin/main` 已分叉（ahead 91 / behind 91），是另一条线的历史。**不要 force push，不要试图合并本地 main**。做法：从 `origin/main` 新建分支（如 `fix/android-drag`）→ 提交 → `git push origin HEAD:main`（fast-forward）。当前本地检出就是 `fix/android-drag`（= origin/main）。

## 2. 当前状态（2026-12-20）

> 2026-12-20 更新：C++ v1.1.9 已发布（见 §14）；Android v1.3.2 已发布（见 §13.6）。
>
> **2026-12-26 更新**：安装器测试成功（11:32 重装 v1.1.9 到 `D:/bilimusic`）。HiBit 20,819 项已查清并恢复（§8 第 9 条 / 交接 §6）：它是 HiBit 按名字匹配的清理条目数，误删了旧开发目录、Documents 旧备份和 `.bilimusic`；`.bilimusic` 已从 HiBit 1.6 GB 备份恢复（68/68 SHA256 一致、7 歌单 / 260 首）。**不要再用 HiBit 清 BiliMusic 的剩余项**。

### C++ 桌面版 v1.1.9（2026-12-20）
- Release：https://github.com/amns56780/bili-music-cpp/releases/tag/v1.1.9
- `bilimusic-cpp-setup.exe` 33,754,859 B · sha256 `C40EC94313985D68A04546D17278243422EA2CD8E294B5837FA90EDDCB58D5C8`
- `bilimusic-cpp-portable-win64.zip` 63,703,221 B · sha256 `FDA4894EA319A51E8AA1CAE8040AE7F1401B2BF42DC9AE60EA0CEFFBBAFEE191`
- 已安装到 `D:/bilimusic`；DisplayVersion = 1.1.9；`cpp-app.log` 有「bilimusic v1.1.9 启动」

### 安卓版 v1.3.2（2026-12-20）
- Release：https://github.com/amns56780/bili-music/releases/tag/v1.3.2
- `bilimusic-1.3.2.apk` 18,432,647 B · sha256 `3E9B56E372F3A4E13A89E7618FE04D553722DD2AC63B55A3601CC7BCAAA5B7AC`（versionCode 15 / versionName 1.3.2）
- tag 指向 `31e8d80`（发布 commit；main 后续为 docs commit）

### 2026-12-26 发布 · Android v1.3.3 / C++ v1.2.0

- Android v1.3.3（versionCode 16）：上一首始终切上一首（见 §15）。
- C++ v1.2.0：NSIS 卸载防误删加固 + 交接文档（见 §16）。

## 3. 架构速览

### C++ 桌面版（cpp/）
- C++20，CMake + MinGW-w64（`tools/w64devkit`）；Dear ImGui + GLFW 自绘全部 UI；libVLC 3.0.21 动态加载（LoadLibrary）播放；WASAPI 应用级音量；WinHTTP；NSIS 安装器；安装包内置 VLC（约 135 MB）。
- 关键文件：
  - `src/app/App.{h,cpp}` ≈4.5k 行：业务逻辑、弹窗、快捷键（God object）
  - `src/ui/PlaylistPage.cpp`：歌单页（行渲染、多选/框选、拖动排序、右键菜单、头部布局）
  - `src/ui/`：Sidebar / PlayBar / TitleBar / WindowFrame（无边框窗口 WM_NCHITTEST / WM_NCCALCSIZE）/ Components / Theme / Icons / ImageCache
  - `src/media/VlcEngine.*`、`AppVolume.*`（多会话音量）、`AudioSpectrum.*`
  - `src/data/LibraryStore.*`：playlists.json 读写、撤销快照
  - `src/bili/BiliService.*`、`src/net/HttpClient.*`
  - `src/main.cpp`：主循环（glfwPollEvents → app.tick() → app.draw() → ImGui render → glViewport → swap）；窗口最小 1100×640（glfwSetWindowSizeLimits）
  - `CMakeLists.txt` 的 `project(bilimusic_cpp VERSION x.y.z)` 是**版本唯一来源**
- 构建：`cd F:/BiliMusic/cpp; powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build.ps1` → `build/bilimusic.exe`
- 打包：`scripts/package.ps1` → `build/dist/bilimusic-cpp-setup.exe` + `bilimusic-cpp-portable-win64.zip`（打包自检；按 §5.10 默认跳过冒烟/自动测试）
- 安装：`build/dist/bilimusic-cpp-setup.exe /S "/D=D:/bilimusic"`；或停进程 `bilimusic` → 备份旧 exe 为 `bilimusic.exe.bak-YYYYMMDD-HHMM` → Copy-Item 新 exe → 启动
- 日志：`C:/Users/amns2333/.bilimusic/cpp-app.log`

### 安卓版（source/app + shared）
- Kotlin + Jetpack Compose Material3 + Hilt + KSP；Gradle 8.9；`JAVA_HOME` 用 JDK 17/21。
- 构建：`cd F:/BiliMusic/source; .\gradlew.bat assembleRelease --console=plain` → `app/build/outputs/apk/release/app-release.apk`（release 用 debug 签名，可直接安装）。
- 版本：`app/build.gradle.kts` 的 `versionCode` / `versionName`。
- 相关界面：`ui/playlist/PlaylistListScreen.kt`（歌单列表，长按拖动排序）、`ui/playlist/PlaylistDetailScreen.kt`（歌单内曲目）。

### 共享数据
- Java 桌面 / C++ 共用 `C:/Users/amns2333/.bilimusic/playlists.json`（C++ 直接读写）；歌单分享码 `bm://pl/v1/...` 安卓也能识别。

## 4. 版本与发布流程

- 版本号规则：C++ 用「逢十进一」（1.1.9 之后是 1.2.0，不写 1.1.10）；安卓 versionCode 每次 +1。
- **C++ 发版**：改 `CMakeLists.txt` 版本 + `README.md` 加一节 + `docs/HANDOVER-AI.md` 版本行 → `scripts/package.ps1`（background job，5–10 分钟）→ `git commit`（`chore(release): x.y.z —— …`）→ **push main** → `git tag vX` → push tag → `gh release create vX -R amns56780/bili-music-cpp --title "…" --notes-file … setup.exe zip` → 本机安装并验证 DisplayVersion + 启动日志。
- **安卓发版**：改 `app/build.gradle.kts` versionCode/versionName → `gradlew assembleRelease` → 提交（在 origin/main 的分支上）→ push main → tag v1.2.x → push tag → `gh release create v1.2.x -R amns56780/bili-music --notes-file … bilimusic-1.2.x.apk`。
- **2026-12-12 的教训**：`gh release create vX` 如果 main 还没推到远端，它会拿**远端旧 HEAD** 建 tag（v1.1.7 第一次就指到了 486029e）。正确顺序：**先 push main、本地打好 tag、push tag，再 gh release**；建完用 `git ls-remote origin refs/tags/vX` 或 `git rev-parse vX^{commit}` 核对。若错了：`gh release delete vX -R … --yes --cleanup-tag` → 在正确 commit 上 `git tag -f -a vX` → push tag → 再建 release。
- **网络/代理**：GitHub 要走代理；系统代理会变（2026-12-12 从 `127.0.0.1:65532` 变为 `127.0.0.1:65533`）。`cpp` 仓库 local git config 里还写着旧端口 65532 → push 会失败；用 `git -c http.proxy=http://127.0.0.1:65533 push …`（端口按当时实际）。查当前代理：`reg query "HKCU\Software\Microsoft\Windows\CurrentVersion\Internet Settings" /v ProxyServer`。`gh` 走系统代理一般直接可用；直连连 GitHub 不稳。
- **不要主动发版**：用户说「攒一攒」「先不发」就只提交/安装，不问不发；发版要么用户说，要么先问。
- 打包后看输出 `[ok] exe/installer version`；按 §5.10，默认不跑冒烟/自动测试（需要打包时用 `package.ps1 -SkipRuntime`）。

## 5. 硬约定（来自用户，优先遵守）

1. 用户说「桌面端」= C++ `cpp/`；「手机端/安卓」= `source/app`。**别改错平台**（曾误改安卓被要求撤回）。
2. 不要动用户数据（`~/.bilimusic`）；测试前先备份 `playlists.json`。
3. 中文 UI / 日志 / 注释 / 提交信息。
4. 「桌面端不必全部用 C++」——用户 2026-12-12 原话：只是想减小性能开销，有的地方用别的方式更好也可以集百家之长。原则：热路径保持 C++（渲染、播放、音量、线程），其它按合适性选。
5. 不要恢复 7z SFX 打包（曾被卡巴斯基删文件）→ 用 NSIS。
6. 不 force push；不合并分叉的 source 本地 main。
7. 发版要 bump 版本（用户会看 DisplayVersion / 版本号）。
8. 改 `D:/bilimusic` 的 exe 之前先备份；停进程再拷。
9. 验证要用证据（截图 / 日志 / 哈希）；没实测就明说没实测。
10. **默认不主动跑自动测试（2026-12-20 用户明确）**：改完不要主动运行单元测试、仪器测试、冒烟、UI 自动化等测试套件；只做必要编译/构建（如 `build.ps1`、`gradlew assembleRelease`、`package.ps1 -SkipRuntime`）把安装包交给用户。用户自己启动软件实测，发现问题反馈后再排查；只有用户明确要求时才跑自动测试。aapt/版本号/哈希等产物核对属于交付检查，照常做。

> 用户 2026-12-20：「可以，你这次没跑乱七八糟的测试干得很好，以后继续这样，并把这个写进开发长期文档里。」

## 6. 测试方法论与坑

> 2026-12-20 起按 §5 第 10 条：默认不主动跑本章的自动化测试；以下内容仅在用户明确要求跑自动化时参考。

- 桌面 UI 自动化（`F:/BiliMusic/tools/*.ps1`）：窗口矩形用 GetWindowRect，截图 CopyFromScreen，点击用 mouse_event；坐标是窗口相对。
- **桌面是用户在实时使用的共享桌面**：聊天窗/浏览器会盖住播放器，点击会落到别的窗口。先 `WindowFromPoint` 确认，或把播放器 SetWindowPos 到屏幕右侧空白区（屏幕 2560×1440）。
- `SetForegroundWindow` 不一定生效。常用组合：ShowWindow + 模拟按一下 Alt 键 + SetWindowPos(HWND_TOPMOST) → SetForegroundWindow → SetWindowPos(HWND_NOTOPMOST)；或者先点一次窗口内空白处激活再操作。
- `PostMessage` 发 WM_LBUTTONDOWN / WM_MOUSEMOVE 对 GLFW/ImGui **不生效**，别用。
- 每次只做一小段动作并截图；sleep > 5s 会被 PTC 拒（用 background job 或短 sleep）。
- 发生过测试拖错把歌单顺序改了 → **Ctrl+Z 可撤销**（App 有 undo）。
- 日志：`C:/Users/amns2333/.bilimusic/cpp-app.log`。
- 音量诊断：`F:/BiliMusic/tools/tmp/sessdump.exe`、twosess_test.exe、dupsess_test.exe。
- 安卓本机没模拟器：`assembleRelease` 构建 + aapt 验证版本；真机验证靠用户。aapt 在 `%LOCALAPPDATA%\Android\Sdk\build-tools\...`。

## 7. 变更编年史（近期）

### C++ 桌面版
- v1.2.0（2026-12-26）：NSIS 卸载防误删加固 + 交接文档；HiBit 20,819 已查清与 .bilimusic 恢复（§16）。
- v1.1.5（2026-11-12）：沉浸播放页 / 拖动排序 / 框选多选。
- **v1.1.6（2026-11-27，commit 486029e）**：
  - 沉浸音量条：悬停展开动画、hover 桥、延迟收起；滚轮只在音量区生效（fb54a88）
  - 暂停时切输出设备不再自动起播，进度保留（6f5c553）
  - 多会话音量：同设备全部会话写入 + 每 2 秒核对（c14db9a、a0c0f71）；目标设备离线时兜底绑定实际出声会话（f6c4a25）
  - 多选单击选不中：根因 `pendingToggleId` 是每帧重置的局部变量（按下记、松手用 → 松手帧已是 -1）；改为按下即切换（7cb814f）；新增单曲右键菜单：播放 / 多选 / 从歌单删除（确认弹窗）
- **v1.1.7（2026-12-12，commit 7ed7d9e）**：
  - 框选重写：不用 `IsWindowHovered`（行按钮 ActiveId 时误判），用子窗口客户区矩形判断起手；松手统一判定（无拖动=切换选中，有拖动=框选）；`bandPressSongId` 改 static
  - 窗口：`WM_NCCALCSIZE` 最大化时把客户区修正到显示器工作区；最小窗口 1000×640 → 1100×640；窄窗口搜索框按剩余空间收缩（≥160px，不够隐藏）不再压按钮；缩放热区 6px → 8px
- **v1.1.8（2026-12-17，commit ff9a9e3）**：桌面端交互优化 — 跟手浮卡 / 空槽 / 插入线，56px 距离平方变速自动滚动（曲目页+侧栏），右键上移下移 + Alt+↑↓，更多菜单撤销；成功状态文案清理；修复搜索过滤排序索引、空撤销、Esc 退多选、选中底色。
- 更早：v1.1.4 换曲瞬间音量变大；v1.1.3 撤销；v1.1.2 扫描本地音乐写错歌单；v1.1.1 输出设备切换；v1.1.0。

### 安卓版
- v1.3.3（2026-12-26）：上一首始终切上一首（去掉 3 秒回开头阈值，见 §15）。
- v1.2.2 随机播放起点 / 下载前确认；v1.2.3 拖动排序 / 框选 / 合集时长；v1.2.4 合集文字竖排；v1.2.5 单曲拖动误触/无反馈/不可撤销；v1.2.6 单曲拖动跟手预览、松手落位。
- **v1.2.7（2026-12-12，commit 72f77ae）**：歌单列表拖动「鬼畜闪动」→ 拖动时只跟手（卡片 zIndex 置顶 + 1.04 缩放），**松手按落点一次性移动**（不再每帧 reorder 并清零位移导致两张卡片互踢）。
- **v1.3.0（2026-12-17，commit 91672d0）**：安卓端交互改进 — 56dp 距离平方变速边界滚动、预览排序 + 空槽 / animateItem、按 id 撤销、菜单上移下移 + TalkBack、成功 Snackbar 清理；另含返回键退多选、0 选中性、重复添加内联、选中底色、下载无障碍等。

## 8. 已知问题与待办

1. **v1.1.7 的框选 / 缩放修复用户尚未确认**（2026-12-16 用户未反馈）。当时自动化点击被桌面窗口遮挡，没能实测到。若用户再说框选不行：在 PlaylistPage 的 bandArmed/bandActive/rowHits 处加日志排查。
2. **v1.2.7 安卓拖拽修复未在真机确认**（构建 + aapt 版本验证过）。
3. `source/HANDOVER.md` 是 2026-11-05 旧稿（写 v1.2.1，远端写成 bili-music-android）→ 只作历史参考，以本文 / 代码为准。文首已加过期提示。
4. `source` 本地 main 分叉（ahead 91 / behind 91），当前检出 `fix/android-drag`（= origin/main）。本地 main 上另一条线的提交是否合并由用户决定。
5. 旧 Kotlin 桌面版 `source/desktop` 仍是 1.2.1，不作为桌面主线。
6. 根目录 `README.md` 已于 2026-12-16 重写（此前是 11-08 的旧版）。
7. `cpp/docs/HANDOVER-AI.md` 是 C++ 详细交接（含多会话音量等根因）；`cpp/docs/ROADMAP.md` 是早期规划。
8. **v1.1.8 / v1.3.0 的交互改进还没做人工验收**：Android 无真机（构建+29 单测+aapt），桌面只过了构建/打包自检/启动冒烟/单测；手感与 TalkBack 仍需用户确认。详见 §11.6。
9. **HiBit 20,819 项已查清并恢复（2026-12-26 下午）**：20,819 = 20,602 文件 + 156 键值 + 59 键 + 1 快捷方式 + 1 失败；HiBit 按名字匹配误删了旧 `C:/Users/amns2333/BiliMusic`（18,695）、Documents 旧备份（1,827）、`.bilimusic`（71，68 文件 + 3 目录）和 prefetch（9）。`.bilimusic` 已从 HiBit 1.6 GB 备份恢复，68/68 SHA256 一致（7 歌单 / 260 首）。**不要再用 HiBit 的「剩余项清理」**；NSIS 卸载段已加固（只清自有项）。详见 `HANDOVER-2026-12-26.md` §6。
> **2026-12-26 下午**：已发布 Android v1.3.3（versionCode 16，上一首始终切上一首）与 C++ v1.2.0（NSIS 卸载加固）；两者均为各自 GitHub Latest，详见 §15 / §16。

## 9. 新 agent 30 分钟上手清单

1. 读 `AGENTS.md` → 本文 → `cpp/docs/HANDOVER-AI.md`（至少前 2 节）。
2. `git -C F:/BiliMusic/cpp log --oneline -8`；`git -C F:/BiliMusic/source log --oneline -5`；看版本（CMakeLists.txt / build.gradle.kts）。
3. 构建 C++（build.ps1）→ 跑 `build/bilimusic.exe` 或看 `D:/bilimusic` 是否在运行。
4. 改东西前：确认平台；备份数据；改完 build → install → 验证（日志 / 截图）。
5. 发版走 §4 流程（bump 版本 + commit + push main + tag + gh release）。
6. 不确定的（要不要发版、改哪个平台）问用户。

## 10. 文档索引

| 文档 | 内容 |
|---|---|
| `AGENTS.md` | 入口、铁律、常用命令 |
| 本文 | 长期总纲 |
| 本文 §11 | 2026-12 双端交互优化与发版全过程：标准、用户决定、实现、验证、遗留 |
| 本文 §12 | 2026-12-18 后续：拖动目标位置提示、歌单内搜索、Android v1.3.1 发布 |
| 本文 §13 | 2026-12-20：Android 蓝牙/麦克风自动暂停、ColorOS 多应用同播覆盖排查、Android v1.3.2 发布 |
| 本文 §14 | 2026-12-20：C++ v1.1.9 GitHub Release |
| 本文 §15 | 2026-12-26：Android v1.3.3（上一首始终切上一首） |
| 本文 §16 | 2026-12-26：C++ v1.2.0 GitHub Release（NSIS 卸载加固） |
| `docs/CODE-SIZE-50-PLAN.md` | 2026-12-26 有效源码缩减尝试：基线、S1 结果（−348 行）；用户澄清 50% 非硬性、不改 UI |
| `HANDOVER-2026-12-26.md` | 2026-12-26 当前交接（先读；含 20,819 已查清与 .bilimusic 恢复） |
| `cpp/docs/HANDOVER-AI.md` | C++ 细节（架构 / 接口 / 根因记录） |
| `cpp/docs/ROADMAP.md` | 早期功能规划 |
| `source/HANDOVER.md` | 安卓旧交接（2026-11-05，过期） |
| `MIGRATION-2026-11-08.md` | 11-08 从 C 盘迁到 F 盘 |
| `HANDOVER-CPP.md` / `HANDOVER-JAVA.md` | 2026-11-05 旧交接稿（历史） |
| `cpp/README.md` | C++ 用户向说明 + 各版本更新 |
| `source/README.md` | 安卓说明 |
| `tools/release-notes-v1.1.8.md` / `v1.3.0.md` | 最近两次 release notes |


---

## 11. 2026-12 双端交互优化与发版记录

> 记录：2026-12-17。对应发布：安卓 **v1.3.0**（`91672d0`）、C++ 桌面 **v1.1.8**（`ff9a9e3`）。
> 这一节把「用户要什么 → 我们怎么判断 → 用户怎么拍板 → 改了什么 → 怎么验证 → 还剩什么」留档；细节 release notes 在 `tools/release-notes-v1.1.8.md` / `v1.3.0.md`。

### 11.1 标准

用户原始要求（2026-12-16）：安卓端交互要更符合人类直觉，例如单曲在歌单内拖动时屏幕不会自动滑动；也不要在每次操作后弹一条白色提示框，而应让反馈「无形但让人明白生效」。次日又说「按照这个标准，再优化一下电脑端的吧」，并要求主动发现其它问题，但**改进前先发问答征求意见**。

落地成 5 条：

1. **结果就是回执**：界面已经变了（行移动、标题变了、计数变了）就不发成功 Snackbar / 状态回执；错误、校验、需要解释的数量（重复跳过）或路径保留提示。
2. **直接操作**：被拖的行跟手变成浮起卡片，落点看得见（空槽 / 插入线）；拖动中不写库，松手提交。
3. **连续但安静**：靠近边缘平滑变速滚动；触觉只在抓起 / 越行 / 落位；不能只依赖触觉或动画。
4. **可逆 / 有替代**：撤销有可见入口，不只藏在快捷键；不用拖着也能上移 / 下移。
5. **先问再扩大**：未点名的问题先列证据、影响、建议，选项问答后才改；未选中的不动。

设计依据：M3 Snackbar guidelines（低优先级、临时、不中断）；Apple HIG Drag and drop（连续反馈、优先允许撤销、提供替代方式）；NN/g drag-drop（抓起 + 落点预览）；WCAG 2.5.7 Dragging Movements（拖动必须有单指针替代）；M3 easing/duration；Reorderable（边缘滚动速度随距离、animateItem）。

### 11.2 过程与用户决定

- **12-16 安卓**：先审代码 → 旧滚动用 `130f` 原始像素阈值、每帧固定 16px、忽略 `scrollBy` 返回值；`itemBounds` 不清，边界会漂；`showSnackbar` 串行排队把成功提示越积越多；撤销还是索引反推。给方案并问了三件事，用户选：**P0+P1 一起做**、**撤销放 ⋮ 菜单 + TalkBack 动作**、**长按手势保持现状**（长按整行=多选，长按把手=拖动；把手热区 32→48dp）。
- **12-16 追加 7 项**，用户全选：返回键先退框选/多选、0 选中性文案、重复添加留在弹窗、空歌单文案去掉「下一阶段」、选中行底色、下载进度无障碍文案、其它页面成功 Snackbar 清理。
- **12-17 桌面**：按同一标准审 `cpp/` → 旧滚动为 44/36px 固定线性步长且按帧加，不是按时间；拖动仅有原行变亮+插入线；排序后写 `setStatus("已调整…")`；撤销只有隐藏的 Ctrl+Z。额外 5 项也用户全选：搜索过滤时排序落点、空撤销、Esc 退多选、选中行底色、其余成功状态清理。
- **版本与发版**：安卓 12-16 先从 `1.2.7/12` 改到 `1.3.0/13`；桌面 12-17 按递增规则 `1.1.7 → 1.1.8`。之后双端分别跑 build / package / test，按「push main → 本地 tag → push tag → gh release create」顺序发布，再补文档提交。
- **语言/工具**：R1 约定语言不设限；这轮使用现有 Kotlin/Compose + C++20/ImGui，没有为“混语言”而换实现。

### 11.3 安卓 v1.3.0 改了什么

- 新 `app/src/main/java/com/bilimusic/app/ui/components/EdgeAutoScroll.kt`：56dp 上下热区，速度 `700×depth² dp/s`，按帧时间积分，按 `scrollBy` 实际消费量补偿；指针在列表外不滚。曲目拖动、框选、歌单列表拖动共用。
- 新 `ui/playlist/SongDragMath.kt`：`previewDragSongs`（拖动期间只改显示顺序，不写库）、`orderSongsByPendingIds`、`dragTargetIndexFor`。
- `PlaylistDetailScreen.kt`：拖动跟手浮起 1.03 倍 / 6dp 阴影、空槽占位、邻行 `animateItem` 180ms；落定后 `pendingOrderIds` 保持乐观顺序，等 DB Flow 回来后清掉；把手 48dp；返回键先退出（BackHandler）；选中行主题色底；下载进度环加内容描述。
- `PlaylistDetailViewModel.kt`：`LastSongMove` 按歌曲 id 存 beforeIds / afterIds；`moveSong(songId,toIndex)`、`moveSongBy`、`undoLastMove()`；成功 Message 删除，错误/重复/跳过保留；`SongAdded` 事件让新曲滚入视野并高亮 600ms；同屏同时只保一条 Snackbar（新条 dismiss 旧条）。
- 其它页面：`PlaylistListViewModel`、`SettingsViewModel`、`ImportViewModel`、`LocalMusicViewModel`、`EpisodeSelectionViewModel`、`LoginScreen` 的纯成功 Snackbar 清理；`SettingsScreen` 缓存上限副标题补「重启 App 后生效」。
- 验证：`:app:testDebugUnitTest` 29/29 通过（新增 `EdgeAutoScrollTest` 5 项、`SongDragMathTest` 7 项）；`assembleRelease` 成功；aapt：`versionName='1.3.0' versionCode='13'`；APK 18,432,647 B，sha256 `5A31D97E…E3E39201`。

### 11.4 C++ v1.1.8 改了什么

- 新 `cpp/src/ui/DragScroll.h`（纯函数）+ `cpp/tests/drag_scroll_test.cpp`：56px 热区、900px/s 上限、距离平方速度、`min(dt,0.05s)`。`PlaylistPage.cpp` 和 `Sidebar.cpp` 共用。
- 拖动视觉：记 `dragGrabOffsetY`；原行在 child drawlist 上、画成空槽；浮卡跟鼠标画在最上层（曲目：标题/UP主/时长；侧栏：标题/来源/数量）；保留插入线。替换原来的「原行变亮」提示。
- 替代操作：曲目右键「上移一位（Alt+↑）/ 下移一位（Alt+↓）」；悬停时也可按 Alt+↑/↓；「更多操作」里新增「撤销上一步（Ctrl+Z）」。
- `App.cpp`：删掉排序成功的状态栏回执，清掉一批纯成功 `setStatus`（新建/重命名/删除/封面/添加/登录/退出），保留数量/路径/进度/错误/解释；Esc 先退多选。
- 修复：搜索过滤时把过滤列表的落点用曲目 id 映射回整张歌单的完整索引（末尾落到最后可见曲目之后）；`LibraryStore::moveSongWithinPlaylist` / `movePlaylist` 先归一化删后索引再判空 —— 原位或原位下一条返回 false，不押空撤销点。
- 验证：`scripts/build.ps1` 成功；`scripts/package.ps1` 自检（exe/installer 1.1.8，payload 374 files）、冒烟 1004ms / 212.9MB；`drag_scroll_test` 通过；NSIS 装到 D:/bilimusic，DisplayVersion 1.1.8、filever 1.1.8.0、日志「bilimusic v1.1.8 启动」。

### 11.5 发布产物

- 安卓 v1.3.0：https://github.com/amns56780/bili-music/releases/tag/v1.3.0 — `bilimusic-1.3.0.apk` 18,432,647 B，sha256 `5A31D97E031649C8AFCC49A90DB18D0CD63EC4E5B2E5149870A25390E3E39201`；tag → `91672d0`；main 文档同步后 `97ef0c8`。
- 桌面 v1.1.8：https://github.com/amns56780/bili-music-cpp/releases/tag/v1.1.8 — `bilimusic-cpp-setup.exe` 33,750,887 B，sha256 `E9B2D99E2B9BD3983BCB26C56081663F4F6B2C17664467BF001D6CDA81FC113E`；`bilimusic-cpp-portable-win64.zip` 63,700,872 B，sha256 `DE3BB46DA526733156ABFDF99EC2D3F9070441E8B9F1AEDD038D3B1D49D54BEF`；tag → `ff9a9e3`；main 文档同步后 `a23bad0`。
- GitHub 的 asset digest 与本地 sha256 一致；两个 Release 都是 Latest；`D:/bilimusic` 已安装 1.1.8。完整 notes / 校验和在 `tools/release-notes-v1.1.8.md` / `v1.3.0.md`。

### 11.6 尚未验证 / 注意事项

- **安卓没真机验收**：`adb devices` 当时为空；29 个单测只覆盖滚动速度 / 落点纯函数，拖动跟手、落位动画、TalkBack、返回键是编译 + 静态检查。
- **桌面：发布时没做完整人工窗口验收**（构建、打包自检、启动冒烟、纯函数单测）。发版后为验证浮卡坐标补丁，2026-12-17 19:20 用 CUA 系统鼠标做了第 2 行向上轻拖 8px 的实拍（见 §11.8）；长距离滚动、Esc、Alt+↑↓ 的真实手感仍待确认。
- ImGui 没有系统级读屏语义；桌面给的是键盘 / 菜单替代（不等于屏幕阅读器）。安卓用了 `announceForAccessibility`（不是 `liveRegion`）。
- 历史遗留：`source` 本地 main 与 origin/main 已分叉（ahead 91 / behind 91），不合并；v1.1.7 / v1.2.7 的旧修复也仍待用户确认。
- 撤销：安卓是最后一笔内存快照（一层），桌面 Ctrl+Z 是 20 步整份快照、没有 redo。后续可选：多步 Undo/Redo、完整无障碍层。

### 11.7 复核命令

    cd F:/BiliMusic/source
    .\gradlew.bat :app:testDebugUnitTest
    .\gradlew.bat :app:assembleRelease
    # aapt dump badging 看 versionName 1.3.0 / versionCode 13

    cd F:/BiliMusic/cpp
    powershell -NoProfile -ExecutionPolicy Bypass -File scripts/build.ps1
    powershell -NoProfile -ExecutionPolicy Bypass -File scripts/package.ps1
    g++ -std=c++20 -O0 -I src tests/drag_scroll_test.cpp -o tests/drag_scroll_test.exe && tests/drag_scroll_test.exe

---

### 11.8 发版后补丁：拖动浮卡左移 240px

发版约 15 分钟后用户发来截图：拖动单曲排序时，红色浮卡只剩 UP 主与 4:04，序号与标题不见了，并且怀疑「左半部分进入左侧歌单列表范围」。

- **根因（坐标）**：`PlaylistPage.cpp` 在 `##song_rows` child 的 drawlist 上画浮卡，坐标应是屏幕坐标；但 `ghostMin(rowX, ghostY)` 的 x 是 content 窗口局部坐标（22），没加 content 窗口的 `windowPos.x`（240）。浮卡从屏幕 x=22 开始，被 child 的 clip 裁掉左侧 240px，正好丢掉 # 与标题；UP主在 702、时长在 924，仍落在可见区，所以只剩它们。
- **修**：`ghostMin(windowPos.x + rowX, ghostY)`。`ghostY = io.MousePos.y - dragGrabOffsetY` 本来就是屏幕 y，**不能再加 windowPos.y**（我第一版写成 `abs(rowX, ghostY)`，结果矩形下移约 36、文字留原地 → 空红框；立即改回）。补画 `draggedIndex` 的序号；时长的 `rowX + ...` 改成 `ghostMin.x + ...`；title 的最大宽/位置随 ghostMin 正确；浮卡算式与普通行 `pos.x + ...` 对齐。
- **同类的表头 bug**：`UP主` 表头原先 `abs(artistX)` 多加了一次 windowPos.x（行内歌手上 x=702、表头 x=943）；改为 `ImVec2(artistX, windowPos.y + tableTop + 9)` 后与行对齐。标题/时长表头原本正确。
- **实测**：重新 `build.ps1` → 停进程 → 备份旧 exe → 覆盖 `D:/bilimusic/bilimusic.exe`（sha256 `DFFA194845D2DAA7EE945391D4C938D52DBF6E3213C93F9086F162403508CC4B`）→ 重启。CUA 把窗口置前后，系统鼠标在列表第 2 行向上轻拖 8px：截图里浮卡显示「2」+ `【2022动物园拜年祭单品】我还年轻 我还年轻` + `沈默沈默` + `5:51`，横跨 262..1207，没有越过侧栏；松手在原位，`playlists.json` 的 sha256/mtime 都不变（no-op）。
- **状态**：这是 v1.1.8 发布后的本地补丁，只 commit/push main；没有 bump 版本、没有重做 GitHub release（v1.1.8 的 setup/zip 仍是补丁前构建）。要发布修正版，可下一步走 1.1.9。

---

## 12. 2026-12-18 后续：拖动目标位置提示 + 歌单内搜索

用户反馈：「电脑端拖动的时候没有目标位置的提示框了」，并要求「同时给两端添加一个歌单内搜索单曲的功能，方便操作」。

### 12.1 背景

- 拖动目前只有红色插入线 / 空槽 / 跟手浮卡，没有文字提示框；旧 v1.1.7 也没有，这次补上而非恢复。
- Windows 原来已有搜索框（`playlistSearch_` + `currentSongs()` 按标题/UP 主过滤）。但 `currentSongs()` 同时被下一首、随机、预取、队列使用，**搜一下会改变整条播放队列**；搜索的「体验」也不完整（无计数/清空/空态）。
- Android 完全没有歌单内搜索。

### 12.2 Windows 改动（C++）

- `src/ui/DragScroll.h` 新增 `DestinationIndex(from, insertionIndex)`（插入位→松手后的最终下标：原位/原位之后都是原位），`tests/drag_scroll_test.cpp` 加 4 条断言，`drag_scroll_test` 通过。
- 拖动时用 `ImGui::SetTooltip` 显示两行：「目标位置：第 N 位」「原位置：第 M 位」；搜索中写「搜索结果第 N 位」；原位显示「（原位）」。目标一变就更新，松手自动消失。用 `draggedIndex` 同时画浮卡序号。
- 拆分歌单：`App::currentSongs()` 恢复完整歌单（playFirstPlayable/shuffle/stepSong/rebuildShuffleOrder/预取/队列都安全），新增 `App::visibleSongs()` 才过滤；`DrawPlaylistPage` 传 `visibleSongs()`、`selectAll` 用 `visibleSongs()`、过滤后排序映射用 `visibleSongs()`。
- 搜索 UI 在顶部：占位改为「搜索歌曲 / UP 主（Ctrl+F）」，输入后显示「匹配 N / 总数 首」+「清空」GhostButton，零结果显示独立空态；`Ctrl+F` 设置 `playlistSearchFocusPending_`，下一帧 `SetKeyboardFocusHere()`；切歌单（`selectPlaylist`）清空搜索。窄窗口过滤后搜索框宽度阈值从 160 降到 60，避免刚打完字输入框消失、无法清空。
- 实测（CUA 系统鼠标/键盘，窗口 focused）：第 2 行拖到第 3 位时提示「目标位置：第 3 位 / 原位置：第 2 位」，拖回原位提示「第 2 位（原位）」，松手提示消失；`playlists.json` hash 不变。Ctrl+F 后直接输入 `2022` → 「匹配 1 / 27 首」且列表只剩该曲；点「清空」恢复 27 首；输入 `zzzz` → 「匹配 0 / 27 首」+「没有找到匹配的曲目……」空态；再清空恢复正常。
- 安装：重构建 `build/bilimusic.exe` → 停旧进程 → 备份 `D:/bilimusic/bilimusic.exe.bak-20261218-193058`（DFFA1948…）→ 覆盖 → 重启；当前 exe sha256 `0E9A94B6B89EF75B3B90E08D31BD43D8C930EFEDA8BC2972F91D270162840464`，大小 6,249,152 B，DisplayVersion 1.1.8。

### 12.3 Android 改动（Kotlin）

- `SongDragMath.kt`：`filterSongsByQuery`（标题或 UP 主，trim、英文忽略大小写，空查询原对象返回）；`fullMoveIndexForFilteredDrag`（可见最终下标→完整歌单 moveSong 下标；拖到结果末尾锚在上一个可见项后，不跑到全表最后；原位返回 null）；`SongDragMathTest.kt` 加 2 个测试。
- `PlaylistDetailScreen.kt`：`rememberSaveable` 的 `searchQuery`、`visibleSongs`、`visiblePendingSongs`；在 `PlaylistHeader` 后插入 `PlaylistSearchField`（OutlinedTextField、搜索图标、× 清空、下方「匹配 N / 总数 首」/未找到）；无结果用独立 `EmptyState`；全选/反选只传 `visibleIds`；`playAt` 仍用 `uiState.songs` 的完整下标；框选/拖动预览/上移下移都走可见列表 → `fullMoveIndexForFilteredDrag` → `moveSong`。
- `PlaylistDetailViewModel.kt`：`selectAllSongs(visibleIds)` / `invertSelection(visibleIds)` 带默认参数（默认全量），搜索时 Screen 传可见 id；隐藏的已选 id 在反选时保留。
- 验证：`gradlew :app:testDebugUnitTest :app:assembleRelease` → **BUILD SUCCESSFUL**；5 个测试 XML 共 **31 tests，0 failures/errors**；aapt versionCode 13 / versionName 1.3.0；新 APK 18,432,647 B，sha256 `82B12D70BC0C74B7CB6E8A66708E14B742B5A0B8F30BBD414EF83103E6F34B6D`（未发版 / 未上 GitHub）。

### 12.4 状态与未做

- 两端改动都是本地 main 提交；**未 bump 版本、未重新打包发布 / 未推 tag**：GitHub v1.1.8 / v1.3.0 仍是旧构建。
- Android 无真机/模拟器：搜索框、过滤、空态、清空只做了编译 + 31 单测；真机交互待用户确认。
- Windows 未用 CUA 实测过滤状态下真拖到别位的写库映射（只测了原位回拖 + 纯函数）；代码审核了映射，见 §11 之前记录与 §12.2。

### 12.5 版本 +0.0.1 与 IME 候选框修复（2026-12-18 晚）

- 用户要求两个版本号各 +0.0.1：C++ `1.1.8→1.1.9`、Android `1.3.0→1.3.1` / `versionCode 13→14`；README/ROADMAP/HANDOVER/AGENTS/PROJECT-MASTER 同步。随后 Android v1.3.1 已打包发布（见 §12.6）；C++1.1.9 仍未发 GitHub。
- 用户实机反馈：在 Windows 搜索框输入中文时，输入法候选条飘到窗口左上角。根因：ImGui 在非 MSVC（MinGW）下 `imgui.cpp:1312` 默认定义 `IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS`；`imconfig.h:42` 要 `IMGUI_ENABLE_WIN32_DEFAULT_IME_FUNCTIONS` + `-limm32`。项目既没定义也没链接 → `Platform_SetImeDataFn_DefaultImpl` 是空函数，候选窗不跟光标。
- 修：`CMakeLists.txt` 的 WIN32 分支 `target_link_libraries(imgui PUBLIC opengl32 imm32)` 且 `target_compile_definitions(imgui PRIVATE IMGUI_ENABLE_WIN32_DEFAULT_IME_FUNCTIONS)`。验证 `build/CMakeFiles/imgui.dir/flags.make` 含该宏、`build/CMakeFiles/bilimusic.dir/linkLibs.rsp` 含 `-limm32`。
- 构建/打包（按用户要求不跑测试/冒烟）：`build.ps1` 成功；`package.ps1 -SkipBuild -SkipRuntime` → setup 33,754,859 B sha256 `C40EC94313985D68A04546D17278243422EA2CD8E294B5837FA90EDDCB58D5C8`；zip 63,703,221 B sha256 `FDA4894EA319A51E8AA1CAE8040AE7F1401B2BF42DC9AE60EA0CEFFBBAFEE191`。
- 安装：备份 1.1.8 exe `D:/bilimusic/bilimusic.exe.bak-20261218-194814`（sha 0E9A94B6…），NSIS `/S /D=D:/bilimusic` exit 0 → **DisplayVersion 1.1.9**、filever 1.1.9.0；安装 exe 6,250,568 B sha `720D45F392BB878DF9A8E287344DAD9D5DA7229E87E1537C50A33B96CBFB7D6A` == build exe；日志 19:48:20「bilimusic v1.1.9 启动」；PID 16764。
- 未做：没有运行自动单元测试/冒烟（用户要求以后由用户自己启动实测）；IME 是否正确定位由用户实机确认。Android 1.3.1/14 随后在 §12.6 单独 build 并发布。

### 12.6 Android v1.3.1 GitHub Release（2026-12-18 晚）

- 用户要求单独打包 Android 1.3.1 并交到 GitHub。只跑 `gradlew :app:assembleRelease`（不跑单测）；BUILD SUCCESSFUL in 14s。
- APK 18,432,647 B，aapt `versionName='1.3.1' versionCode='14'`，sha256 `A65F0EC63C0F7DEF08DA59CAFD83136562D308C7F3E1053CF7486EE13975A19F`；已复制 `tools/bilimusic-1.3.1.apk`（同哈希），notes `tools/release-notes-v1.3.1.md`。
- tag `v1.3.1` → `4b455eb`（= 当时 source main），已 push；`gh release create v1.3.1` → https://github.com/amns56780/bili-music/releases/tag/v1.3.1 ；资产 `bilimusic-1.3.1.apk` 18,432,647 B digest `sha256:a65f0ec63c0f7def08da59cafd83136562d308c7f3e1053cf7486ee13975a19f` == 本地；release list 显示 **Latest**。tag v1.3.0 未动。
- C++ v1.1.9 仍未发布（最新 tag 仍 v1.1.8）。Android 1.3.1 未做真机验收。

---

## 13. 2026-12-20 Android：蓝牙断连 / 麦克风占用自动暂停

用户反馈：BM 安卓端前台服务后台播放时，蓝牙设备断开后音乐不会自动暂停；麦克风被占用时也不会停止，甚至影响麦克风。要求从 `F:\BiliMusic-archive\xuexi\NeteaseCloudMusic_Music_official_9.6.45.261215222410_3264.apk` 学习并复刻。

### 13.1 网易云 APK 的对照证据（versionName 9.6.45 / versionCode 9006045）

- Manifest 声明 `MODIFY_AUDIO_SETTINGS`、`BLUETOOTH_CONNECT`、`RECORD_AUDIO`。
- **蓝牙/耳机断连**（classes17）：`Ldl0/m$a.onReceive` 接收 `android.media.AUDIO_BECOMING_NOISY`，`Handler.post` 到 `Ldl0/l`，最终 `Ldl0/m$a.b(String)`：`isPlaying()` 为真时打日志 `PausedByAudioBecomingNoisy`，调用 `onAudioBecomingNosiy()` 与 `IPlayService.onAudioPause(false)`。classes12 的 `EnginePlaybackBase$e` 对同一广播也是 `onAudioBecomingNosiy` + `onAudioPause(false)`。
- **麦克风占用**（classes18）：`Lom0/o$a` 继承 `AudioManager$AudioRecordingCallback`；`om0.o.u()` 用 `AudioManager.registerAudioRecordingCallback(cb, Handler(Looper...))` 注册（`om0.o.z()` 反注册）；`onRecordingConfigChanged(List)` → `om0.o.k(o, list.size())` 把活跃录音配置数量存进字段 `h`。`om0.o.q()` 在 `h>0` 时走 `Handler` 计时器循环等待，日志 `SniffingFocusHelper/tryToGetAudioFocus/succeed?loopTimes=`；等录音结束/焦点条件 OK，`om0.o.y()` 调 `IPlayService.playOrResume()`。另有 `onAudioFocusChangeBeforePlaybackChange`。
- 结论：网易云在系统 `AUDIO_BECOMING_NOISY` 广播后暂停，并用 `AudioRecordingCallback` 观察录音活跃状态、麦克风释放后才尝试恢复；不是靠常驻录音。

### 13.2 BM 改动

- `PlaybackService.kt`：`ExoPlayer.Builder(...).setHandleAudioBecomingNoisy(true)`（从 false 改 true）。Media3 内部 `AudioBecomingNoisyManager` 监听同一个 `ACTION_AUDIO_BECOMING_NOISY` 广播并 pause；蓝牙/有线耳机断开都走这条。独立于「与其他 App 同时播放」/handleAudioFocus 设置。
- `PlaybackService.kt`：新增 `AudioManager.AudioRecordingCallback`（`getSystemService(AudioManager::class.java)` + `registerAudioRecordingCallback(callback, Handler(Looper.getMainLooper()))`，`onDestroy` 反注册）。`onRecordingConfigChanged(configs)` 的 configs 非空（等价网易云的 h>0）→ 若 `player.playWhenReady` 则记住「原本在播」并 `player.pause()`；为空 → 若占用前在播（且用户没主动暂停）则 `player.play()`。录音占用期间用户再点播放（通知栏/锁屏/耳机键）也会被 `Player.Listener.onPlayWhenReadyChanged` 按回暂停。`ignoringRecordingPause` 在监听回调用消费，不假设回调同步/异步。
- **不是常驻录音**：不申请 `RECORD_AUDIO`，不改 Manifest 权限；`registerAudioRecordingCallback` 是观察系统活跃录音配置（API24+，minSdk26），没有创建 AudioRecord。`javap -v` 的 Android 35 SDK stub 未标 `@RequiresPermission`；注册用 runCatching，个别 ROM SecurityException 只写日志不崩溃。
- UI 文案：设置页「与其他 App 同时播放」副标题、已知限制（删掉旧的『拔耳机不会自动暂停』声明）、README、CONTRIBUTING 都改为新行为。音频焦点默认行为不变——默认仍不申请焦点，只有断连/麦克风占用这两条强制保护。

### 13.3 验证与产物

- 只跑 `gradlew :app:assembleRelease`（按用户要求不跑单测/冒烟）；BUILD SUCCESSFUL in 48s（Kotlin 编译仅原有 warning）。
- 新 APK：`F:\BiliMusic\tools\bilimusic-1.3.1-audio-guard.apk`，18,432,647 B，sha256 `D95954C520E713821A249659BFB2762E60BFFB58E4608A0CBABF408ECC6EB817`；aapt versionName `1.3.1` / versionCode `14`（版本号未变，未发 GitHub）。
- 现有 GitHub v1.3.1 release 资产仍是上一版（sha A65F0EC6…），**未覆盖**；`F:\BiliMusic\tools\bilimusic-1.3.1.apk` 也还是旧版。测试请装新 `audio-guard.apk`。
- **未真机验证**：蓝牙断连/麦克风占用需要在手机上实测；用户按之前约定自己启动测试，有问题反馈。

### 13.4 微信语音录制开头漏音：延迟分析与先静音优化（2026-12-20 晚）

- 用户复测反馈：蓝牙断连已经没问题；但在微信使用语音（发语音消息）时，暂停还是有一点延迟，语音消息开头约 1 秒仍有音乐。
- 排查：当前逻辑等系统 `AudioManager.AudioRecordingCallback` 报告有活跃录音配置后才暂停。这个回调是普通 App 在**不自己占用/监听麦克风**情况下能拿到的最早公开信号之一；它只会在系统已经认定录音开始后触发，回调之前的时间 App 无法预知。
- 对照 Media3 1.5.1 源码：`DefaultAudioSink.pause()` 最终是 `AudioTrack.pause()`；`setVolume()` 是直接 `audioTrack.setVolume()`。`ExoPlayerImpl.setVolume` 走 renderer 消息，`setPlayWhenReady` 也经 playback thread。网易云始终申请音频焦点（APK 里 `Ljb0/c.a` 调 `requestAudioFocus`），如果微信开录前先请求焦点，它可通过 AudioFocusManager 更早暂停；BM 的「与其他 App 同时播放」默认不申请焦点（历史设计，FR-6），所以不能靠焦点提前知道。未改动这个默认行为。
- 优化（PlaybackService）：`pauseForRecording()` 里先保存 `player.volume`、把 `player.volume = 0f`，再 `player.pause()`；录音配置变空时 `restoreRecordingVolume()` 无条件恢复原音量，避免用户期间点暂停后被永久静音。这个改动压缩「回调已经到达 → AudioTrack 真正停下」的尾音，不改变蓝牙断连保护，也不增加权限。
- **仍不能保证为 0**：如果 1 秒漏音主要发生在系统回调到达之前，普通 App 层无法消除；若测试时连着蓝牙耳机，A2DP/SCO 切换和输出缓冲还可能有额外延迟。若 v2 仍明显漏音，下一步需要用户提供手机型号/Android 版本、是否连蓝牙耳机，并评估是否临时改走音频焦点方案（会改变同时播放体验，需用户同意）。
- 验证：只 `gradlew :app:assembleRelease`（不跑单测/冒烟）；BUILD SUCCESSFUL in 49s。aapt 仍 `versionName=1.3.1` / `versionCode=14`；`F:\BiliMusic\tools\bilimusic-1.3.1-audio-guard-v2.apk`，18,432,647 B，sha256 `F911F72F863D3DD99AB1280BE20227670F63DC107BC37A5C855981C37A4A6174`。上一版 `audio-guard.apk`（D959…）和 GitHub v1.3.1 附件未覆盖；**未真机验证，等用户装 v2 反馈**。

### 13.5 「与其他 App 同时播放」开关失效：ColorOS 系统级「多应用同时输出音频」覆盖（2026-12-20 晚）

- 用户反馈：v2 改善漏音后，设置里「与其他 App 同时播放」关掉仍像开启——开关保持关闭（退出重进仍关），BM 先播再打开抖音/微信/音乐 App 都不暂停。
- 现场真机：OnePlus PLC110（Android 17 / SDK 37，`PLC110_17.0.0.100(CN01)`）。在 BM 中把开关留在关闭态，点歌单「播放全部」；`dumpsys media_session` 为 PLAYING，`dumpsys audio` 焦点栈中 BM 是 `GAIN, loss:none, notified:true`。用 adb 启动抖音（`com.ss.android.ugc.aweme`）后：栈里 BM `loss:none, notified:false`、抖音在栈顶 `notified:true`，BM 仍 PLAYING；logcat 出现 `D/FocusRequester: ignorehandleFocusLoss for ...com.bilimusic... and winner is ...com.ss.android.ugc.aweme`，以及 `I/MediaFocusControlExtImpl: ignoreFocusRequest: usage = 1, contentType = 0`。不是开关没写/没 collect，也不是 BM 没申请焦点（日志确认 BM 以 ExoPlayer `AudioFocusListener` 调过 `requestAudioFocus req=1`）。
- 根因：手机「设置 → 声音与振动 → 更多设置 → **多应用同时输出音频**（允许多个应用同时播放媒体音频）」是**开启**的。设备值 `settings get system multi_sounds_play` = 1、`getprop ro.oplus.audio.multi_sounds_play` = true，另有 `multi_app_volume_switch=1`。从手机 `/system/framework/oplus-services.jar` 解出 `com.android.server.audio.MediaFocusControlExtImpl`：`ignoreFocusRequest(FocusRequester)` 在 `mInitialized && mMultiSoundsPlay && isAudioFocusLossSwitchOpen() && mRusSwitch` 成立且新赢家是 `USAGE_MEDIA`（日志 `usage=1`）时返回 true，从而不给旧焦点 owner 发 loss；其 `AudioFocusLossSwitchContentObserver` 实时观察 Settings.System `multi_sounds_play`，日志 `multi sounds play switch changed to false`。
- **可逆实测**：`adb shell settings put system multi_sounds_play 0` → 再启动抖音，BM MediaSession 变为 PAUSED（焦点栈只剩抖音）；改回 1 后恢复「被系统忽略」。诊断结束后已还原 1，没有改用户其他设置。
- 网易云对照：本机 `dumpsys audio` 历史里网易云的请求是 `USAGE_MEDIA/CONTENT_TYPE_UNKNOWN req=1`，按上面的 ColorOS 规则同样会被忽略；其 `AudioPlaybackCallback` 位于 `com.netease.lava.audio.LavaAudioDeviceManager$4`，`onPlaybackConfigChanged` 只把配置写日志、不暂停播放。它 APK 里确有「允许同时播放」设置（`AudioPlayConfigHelper$AudioFocusDialogConfig`：“音频播放中断，您可开启「允许同时播放」保持音频播放”）。结论：音频焦点是协作信号，不是独占锁；“持有焦点”和“允许同时播放”不矛盾（按策略决定是否响应 loss）。BM 也是这个模型；这次是 ColorOS 系统总开关在**所有 App 之上**吞掉了焦点丢失，不是 BM 少了网易云的能力。
- BM 改动（不改焦点主逻辑）：设置页 `SystemMultiAudioWarning` —— 仅当「与其他 App 同时播放」为关且 `Settings.System multi_sounds_play == 1` 时，在该卡片下显示“系统「多应用同时输出音频」已开启 / 它会拦截音频焦点丢失，使本开关无法让其他 App 暂停 …” +「去设置」按钮（`Settings.ACTION_SOUND_SETTINGS`）；`ON_RESUME` 重新检查。同步更新「已知限制」和 README。用户把系统总开关关掉后，本 App 的焦点开关就恢复正常（上述临时设 0 已实测）。
- 验证：`gradlew :app:assembleRelease` BUILD SUCCESSFUL in 46s（没跑自动测试）。`F:\BiliMusic\tools\bilimusic-1.3.1-audio-guard-v3.apk`，18,432,647 B，sha256 `772DFA22CF2B1CA8AE9292C98FB4D0C0026DCB95576D2B266C118BBBE6D2B2E4`，aapt `1.3.1/14`。adb 覆盖安装到 OnePlus 后实机确认：设置页出现警告文字与「去设置」；点击可打开 `SoundSettingsActivity`；`multi_sounds_play=0` 时警告消失、改回 1 重现（最终值 1）。GitHub v1.3.1 附件与旧 v1/v2 包未覆盖。

### 13.6 Android v1.3.2 GitHub Release（2026-12-20 晚）

- 用户要求把这一批安卓修复正式作为 **1.3.2** 发布，并申明并非只适配 ColorOS。
- `app/build.gradle.kts`：`versionName 1.3.2` / `versionCode 15`。设置页的 ColorOS 警告标题改为「ColorOS『多应用同时输出音频』已开启」，文案明确其他品牌机型不受这条提示影响；「已知限制」与 README 新增「兼容范围（不限于 ColorOS）」：蓝牙/耳机断连、麦克风占用/先静音、音频焦点开关使用 Android 标准 API，适用于 Android 7.0+ 各品牌；只有识别系统多应用同时输出音频的检测提示是 ColorOS 专属（读取 Settings.System `multi_sounds_play`），其他系统无提示也不影响功能；其他厂商若有同类系统总开关，也可能覆盖音频焦点。
- 构建：只 `gradlew :app:assembleRelease`（不跑自动测试），BUILD SUCCESSFUL in 1m 4s；aapt `versionName=1.3.2 / versionCode=15`；APK 18,432,647 B，sha256 `3E9B56E372F3A4E13A89E7618FE04D553722DD2AC63B55A3601CC7BCAAA5B7AC`；`tools/bilimusic-1.3.2.apk` 同哈希；release notes `tools/release-notes-v1.3.2.md`。
- 实机核对：adb 覆盖安装到 OnePlus，`dumpsys package` 显示 versionName 1.3.2/versionCode 15；设置页正确显示 `ColorOS「多应用同时输出音频」已开启` 校验文案（系统 `multi_sounds_play` 已还原为原值 1）。
- 发布：release commit `31e8d80`；tag `v1.3.2`（annotated，peel→`31e8d80`）已 push；`gh release create v1.3.2 -R amns56780/bili-music` → https://github.com/amns56780/bili-music/releases/tag/v1.3.2 ，资产 `bilimusic-1.3.2.apk` digest `sha256:3e9b56e372f3a4e13a89e7618fe04d553722dd2ac63b55a3601cc7bcaaa5b7ac`、18,432,647 B，`gh release list` 显示 **Latest**；v1.3.1 保留为旧版。C++ v1.1.9 仍未发布（最新 C++ 仍 v1.1.8）。

---

## 14. C++ v1.1.9 GitHub Release（2026-12-20）

- 用户要求「1.1.9也发布吧」。只发布 C++ 桌面版；Android v1.3.2 已在此前发布，不受影响。
- 沿用 2026-12-18 构建并安装的 1.1.9 产物，本轮未重新构建/未跑自动测试：`bilimusic-cpp-setup.exe` 33,754,859 B sha256 `C40EC94313985D68A04546D17278243422EA2CD8E294B5837FA90EDDCB58D5C8`；`bilimusic-cpp-portable-win64.zip` 63,703,221 B sha256 `FDA4894EA319A51E8AA1CAE8040AE7F1401B2BF42DC9AE60EA0CEFFBBAFEE191`（zip 内 exe FileVersion 1.1.9.0）。
- Release notes：`F:\BiliMusic\tools\release-notes-v1.1.9.md`（拖动目标提示、歌单内搜索、拖动浮卡/UP 主表头坐标修复、Windows 中文输入法候选框跟随搜索框）。
- 发布：C++ main `8f1b2df` 已 push；annotated tag `v1.1.9`（peel→`8f1b2df`）已 push；`gh release create v1.1.9 -R amns56780/bili-music-cpp` → https://github.com/amns56780/bili-music-cpp/releases/tag/v1.1.9 。资产为 `bilimusic-cpp-setup.exe`（digest `sha256:c40ec94313985d68a04546d17278243422ea2cd8e294b5837fa90eddcb58d5c8`）和 `bilimusic-cpp-portable-win64.zip`（digest `sha256:fda4894ea319a51e8aa1cae8040ae7f1401b2bf42dc9ae60ea0ceffbbafee191`），与本地一致；`gh release list` 显示 **Latest**，v1.1.8 等旧 Release 保留。

---

## 15. 2026-12-26 Android v1.3.3：上一首始终切上一首

- 用户反馈：歌曲播放超过约 10 秒后点「上一首」会回本曲开头，而不是切上一首（实际阈值是 3 秒）。
- 根因：`PlaybackConnection.previous()` 中 `player.currentPosition > 3_000L -> player.seekTo(0L)`；Media3 1.5.1 的 `seekToPrevious()` 也按 `maxSeekToPreviousPositionMs`（默认 3000）处理。
- 修（只改 source/app）：`PlaybackConnection.previous()` 改为有上一首就 `seekToPreviousMediaItem()`，否则 `seekTo(0L)`；`PlaybackService` 的 ExoPlayer builder 加 `setMaxSeekToPreviousPositionMs(Long.MAX_VALUE)`（`@OptIn(UnstableApi::class)`）。播放页、小组件、通知栏 / 锁屏 / 蓝牙 / 线控的上一首统一直接切上一首。
- 验证：用户真机确认「可以可以，确实修好了」；只跑 `gradlew :app:assembleRelease`（不跑单测/冒烟）→ BUILD SUCCESSFUL in 1m 6s；aapt `versionName=1.3.3 / versionCode=16`；APK 18,432,647 B、sha256 `EEEA401831A02547D652CD0D407002AE1725C951CFF3669AA6BDFE8FAE3BADF5`；`tools/bilimusic-1.3.3.apk` 同哈希。
- 发布：release commit `7b93e57`；annotated tag `v1.3.3`（peel→`7b93e57`）已 push；`gh release create v1.3.3 -R amns56780/bili-music --latest` → https://github.com/amns56780/bili-music/releases/tag/v1.3.3 ；资产 `bilimusic-1.3.3.apk` digest `sha256:eeea401831a02547d652cd0d407002ae1725c951cff3669aa6bdfe8fae3badf5`、18,432,647 B；`gh release list` 显示 **Latest**，旧 v1.3.2 等保留。

## 16. 2026-12-26 C++ v1.2.0 GitHub Release（NSIS 卸载防误删加固）

- 用户要求「cpp版的也是，把最新的发上去，版本号+0.0.1」；按总纲 §4「逢十进一」：1.1.9 → **1.2.0**（不写 1.1.10）。
- 内容：NSIS 卸载段加固（只删自有项；不碰共享 MuiCache / AppListBackup 等）；交接 §6 已查清 20,819 并记录 .bilimusic 恢复；播放器功能代码未改。详见交接 §6、`cpp/docs/HANDOVER-AI.md` §15。
- 构建/打包：`scripts/build.ps1` 成功；`scripts/package.ps1 -SkipBuild -SkipRuntime` → `[ok] exe/installer version 1.2.0`。`cpp/build/bilimusic.exe` FileVersion 1.2.0.0（6,250,568 B，sha256 `E078556A0E5BA8BF1479C9A84E81E872594B0BAE0A9BB43CB1843F058722EE98`）；`bilimusic-cpp-setup.exe` 33,752,298 B sha256 `15E20513A223F6D19BC1B85466B4CC42BD2206C59DEF692E7FE3ECBD3D28AF51`；`bilimusic-cpp-portable-win64.zip` 63,703,219 B sha256 `2C8B8A6D2AD7079882BEC6FC4FCCD80EED711210FC0CC58227A0AE68A8F567FE`。未跑自动测试/冒烟。
- 发布：release commit `d8465fd`；annotated tag `v1.2.0`（peel→`d8465fd`）已 push；`gh release create v1.2.0 -R amns56780/bili-music-cpp --latest` → https://github.com/amns56780/bili-music-cpp/releases/tag/v1.2.0 。两个资产 digest 与本地一致；`gh release list` 显示 **Latest**，旧 v1.1.9 等保留。
- 本机 `D:/bilimusic` 仍是 11:32 装的 v1.1.9 —— v1.2.0 **未自动安装**，等用户用新 setup 实测。
