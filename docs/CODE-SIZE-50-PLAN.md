# BiliMusic · 双端有效源码 −50% 重构方案（阶段 0）

> 日期：2026-12-26 ｜ 任务卡 v7 ｜ 状态：**阶段 0：基线与方案**，业务代码未改。
> 测量脚本：`tools/code-size.ps1`（唯一的进度口径）。

## 1. 口径（用户已确认）

- **有效源码行** = 总行 − 空行 − 纯注释行（trim 后以 `//`、`/*`、`*` 开头）。
- C++ 范围：`cpp/src/**/*.{cpp,h,hpp,c,cc}`，**排除 `ui/AppIcon.h`**（7,077 行内嵌 RGBA 图标数据，视为资源）。
- Android 范围：`source/app/src/main/**/*.kt` + `source/shared/src/main/**/*.kt`（**不含测试**）。
- 不计：`cpp/third_party`（245,716 行）、`source/desktop`（旧 Kotlin 桌面版）、测试、文档、资源、构建产物。
- **双端各自 −50%**：
  - C++ 11,779 → **≤ 5,889**（减 5,890 行）
  - Android 12,692 → **≤ 6,346**（减 6,346 行）
  - 合计 24,471 → ≤ 12,235。

### 基线（2026-12-26，`tools/code-size.ps1` 输出）

| 范围 | files | total | blank | comment | effective | target |
|---|---:|---:|---:|---:|---:|---:|
| C++（cpp/src，不含 AppIcon.h） | 45 | 13,467 | 1,041 | 647 | **11,779** | **5,889** |
| Android（app/src/main + shared/src/main .kt） | 93 | 15,394 | 1,389 | 1,313 | **12,692** | **6,346** |
| 合计 | 138 | 28,861 | 2,430 | 1,960 | **24,471** | **12,235** |

> 2026-12-26 12:30 的初版基线曾把 `source/shared/src/test` 的 319 行测试计入 Android（13,011）。按约定「不含测试」已用 task adjust 修正为 **12,692 → 6,346**。C++ 数字不变。

## 2. 每阶段红线

- **不删功能、不改外部效果**：UI 布局、文案、交互、设置、通知栏/锁屏/蓝牙、数据格式、升级兼容必须保持。
- **不靠压行/删注释/删空行凑数**：有效行口径已排除空行与纯注释，照常保持可读格式。
- 只用已有测试（用户已批准跑现有测试；不新增/不改测试），加上双端构建。
- 不动用户数据（`C:/Users/amns2333/.bilimusic`）、`cpp/third_party`、已发布资产；不 commit/push、不发版。
- 每阶段汇报：`code-size.ps1` 的前后数字 + 构建/测试结果 + 风险。达不到目标就如实说，不用删功能凑数（需要改约定就走 task adjust）。

## 3. C++ 模块预算（`floor(当前/2)`，正好合计 5,889）

| 目录 | 现在 | 目标 |
|---|---:|---:|
| app（App.cpp 4,108 + App.h 331） | 4,439 | 2,219 |
| ui（含 PlaylistPage / Components / Sidebar…） | 2,872 | 1,436 |
| media（VlcEngine / AppVolume / AudioSpectrum） | 1,582 | 791 |
| bili（BiliService） | 1,084 | 542 |
| data（LibraryStore） | 680 | 340 |
| util | 402 | 201 |
| main.cpp | 290 | 145 |
| platform | 238 | 119 |
| net | 192 | 96 |
| **合计** | **11,779** | **5,889** |

## 4. Android 模块预算（按阶段分组）

| 阶段 | 范围 | 现在 | 目标 |
|---|---|---:|---:|
| S5 | data/player（PlaybackConnection 441 / PlaybackService 228 / SleepTimer 303…） | 1,200 | 600 |
| S6 | data/repository + data/local + di + shared/src/main | 3,808 | 1,904 |
| S7 | ui/player + ui/components + ui/navigation + ui/theme + widget | 2,058 | 1,029 |
| S8 | ui/playlist + ui/settings + ui/login + ui/local + ui/collection | 5,569 | 2,783 |
| S9 | 根类（MainActivity / BiliMusicApplication 等） | 57 | 28 |
| **合计** |  | **12,692** | **6,344**（差 2 行，最终以合计 ≤6,346 为准） |

Android 最大块：`ui/playlist` 3,078（其中 PlaylistDetailScreen 1,406、ImportScreen 494、PlaylistDetailViewModel 364、PlaylistListScreen 362）、`data/repository` 1,575（ImportRepository 677）、`data/player` 1,200。

## 5. 阶段路线（先做 C++，再 Android；每阶段后编译/测试并汇报）

- **S0（本文件）**：基线 + 测量脚本 + 方案。
- **S1 C++ 基础层**：util + net + data + bili（2,358 → ≤1,179）。
- **S2 C++ 媒体层**：media（1,582 → ≤791）。
- **S3 C++ UI 层**：ui（2,872 → ≤1,436）。
- **S4 C++ App 层**：app + main.cpp + platform（4,967 → ≤2,483）。
- **S5 Android 播放数据层**：data/player（1,200 → ≤600）。
- **S6 Android 数据层**：repository/local/di/shared（3,808 → ≤1,904）。
- **S7 Android 播放 UI**：player/components/navigation/theme/widget（2,058 → ≤1,029）。
- **S8 Android 歌单等 UI**：playlist/settings/login/local/collection（5,569 → ≤2,783）。
- **S9 Android 根类 + 收尾**：57 → ≤28；总验收。

**手段（等价内部重构，不改外部行为）**：去重相同的回调/对话框/列表渲染；把重复的 UI/数据样板收进 helper/循环/表驱动；消除只转一次的 wrapper 与重复状态；合并小文件/重复分支；精简数据拷贝和错误分支。先做机械、可验证的等价改写，再做 state/UI 层的大块去重。

**风险与验收**：App.cpp 是 4,108 行的 god object，S4 风险最高；Compose UI 只能用户真机确认观感。每阶段：

1. `tools/code-size.ps1`（数字必须下降）
2. C++：`scripts/build.ps1`；必要时 `scripts/package.ps1 -SkipBuild -SkipRuntime`；C++ 现有测试 `cpp/tests/drag_scroll_test.cpp`（g++ 编译运行）
3. Android：`gradlew.bat :app:testDebugUnitTest :shared:test`；有设备时 `connectedAndroidTest`；`gradlew.bat :app:assembleRelease`
4. 汇报数字与结果，等下一阶段。

## 6. 阶段 0 基线测试（现有测试，用户已许可）

- Android：`gradlew.bat :app:testDebugUnitTest :shared:test --console=plain` → **BUILD SUCCESSFUL in 52s**（35 tasks）。测试 XML 汇总：tests=70（failures=0 errors=0 skipped=0）。
- C++：`g++ -std=c++20 -O0 -I src tests/drag_scroll_test.cpp -o tests/drag_scroll_test.exe && tests/drag_scroll_test.exe` → exit 0。
- 仪器测试：当前 `adb devices` 为空，未跑（以后有设备时再跑 connectedAndroidTest）。

## 7. S1 中途记录（2026-12-26，blocked）

- 已做：util 402→233（BCrypt MD5、ShareLink 精简、AppLog/QrCode）；net 192→152（HttpClient 去样板）；data 680→541（LibraryStore 模板化 + JSON 数据驱动）。
- C++ 有效行 11,779 → **11,431（−348，−3.0%）**。Android 未动。
- 已验证：三次 `build.ps1` 成功；MD5 三组标准向量 + ShareLink 往返（中文标题 / 空白 / 300 首上限）通过。
- bili 1,084 还没动。若要 S1 总计 1,179，即使 bili 砍到 253 也不现实；继续保持「不删功能、不压行」的标准，50% 目标不可达。已向用户发 task adjust(blocked) 请求选择。

## 8. 最终（本轮尝试）结果（用户澄清后，2026-12-26）

> 用户澄清：**不要改 UI，代码缩减不是硬性指标，尽力就行。** 任务卡 v9 已把 −50% 硬目标改为「尽力、如实报告」。

- 最终 C++ 有效源码：**11,779 → 11,431（−348，−2.95%）**。
  - util 402 → **233**；net 192 → **152**；data 680 → **541**。
  - 改动：Md5 改 CNG BCrypt；ShareLink 用 mz_compress2 + base64 收紧；AppLog/QrCode 去样板；HttpClient 去重复错误分支与 cookie 解析；LibraryStore 模板化 + JSON 数据驱动 + 合并重复 setter/删除逻辑。
  - 没改 UI 文件、没压行/改注释凑数；bili / media / ui / app 还没动。
- Android 有效源码：**12,692，未改**（只读了 shared 的 WbiSigner / PlaylistShareCodec 评估，未找到不冒行为风险的明显缩减）。
- 验证：`build.ps1` 成功（多次）；Android `:app:testDebugUnitTest :shared:test` 基线 **70/70 通过**，`assembleRelease` BUILD SUCCESSFUL；`drag_scroll_test` exit 0；MD5 标准向量 + ShareLink 往返临时 harness 通过；LibraryStore load/save/rename/move/snapshot harness 通过（临时 USERPROFILE）；未登录、未动 `.bilimusic` 用户数据。
- 未 commit/push，未发版。

### 7.1 BiliService（续作第 2 轮）

- BiliService 1,084 → **935**（−149）。`ApiFailure` / `responseData` / `apiData` / `applyMixinKey` 四个 helper 收口重复 HTTP+JSON+code 检查；fetchVideo / resolveAudio / qrGenerate / favFolders / importFavFolder / importToView / importSpaceUploads / importSeason 改用 helper。
- C++ 累计 **11,779 → 11,282（−497，−4.22%）**。`build.ps1` 成功。
继续做 = 下一次迭代（BiliService / media / ui / app / Android UI），不是本次已达标。

### 7.2 media（续作第 3 轮）

- media 1,582 → **1,460**（−122）：AppVolume 501→401（三个 COM 会话枚举收进 `forEachSession`），VlcEngine.cpp 569→555（`beginPlayback` 合并 playPath/playUrl 的播放器启动尾段；header +1 行净 −13），AudioSpectrum.cpp 368→359（`fail()` lambda 合并 10 个 cleanup/return）。
- C++ 累计 **11,779 → 11,160（−619，−5.25%）**。`build.ps1` exit 0。
- 注意：`VlcEngine::playUrl` 原有一处 `applyDeviceMediaOptions()` 缩进在 `if (!userAgent.empty())` 里的既有行为，本轮没改。

### 7.3 ui（续作第 4 轮，进行中）

- Components.cpp 568→537（−31）：6 个 Text* 包装共用 `textWithFont`；删掉 PrimaryButton 未使用的 font 局部变量。**用户可见 UI 不变**。
- C++ 累计 **11,779 → 11,129（−650，−5.52%）**；`build.ps1` exit 0；现有 C++ drag_scroll_test 重跑通过。
