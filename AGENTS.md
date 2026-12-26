# cpp/ · C++ 桌面版 · Agent 入口

- **最新交接（2026-12-26）**：`docs/HANDOVER-2026-12-26.md`（当前状态 / 待办 / 20,819 项卸载残留调查）
- 长期总纲（整个项目）：`docs/PROJECT-MASTER.md`
- C++ 详细交接：`docs/HANDOVER-AI.md`
- 版本唯一来源：`CMakeLists.txt` 的 `project(bilimusic_cpp VERSION …)`（当前 1.1.9）
- 构建：`scripts/build.ps1`；打包：`scripts/package.ps1`（NSIS setup + portable zip）
- 安装位置 `D:/bilimusic`；用户数据 `C:/Users/amns2333/.bilimusic`（别动）
- 发布顺序：push main → tag → gh release（细节见总纲 §4；顺序错了 tag 指到旧 commit）
- 约定：中文 UI；改 exe 前备份；不主动发版。
- 默认不主动跑自动测试（单测 / 冒烟 / UI 自动化）；改完只做必要编译、打包（`package.ps1 -SkipRuntime` 跳过冒烟），交用户自己启动实测；用户明确要求才跑测试（2026-12-20）。
