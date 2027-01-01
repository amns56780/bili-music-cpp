#pragma once

#include <imgui.h>

#include <string>
#include <vector>

// Wallpaper Engine 本机壁纸库（只读扫描）与第一阶段背景渲染：Video 类用 libVLC vmem 解码到纹理。
namespace Ui {

struct WeWallpaperEntry {
    std::string title;
    std::string type;        // video / scene / web / preset / picture / other
    std::string projectDir;  // UTF-8 绝对路径
    std::string entryFile;   // project.json 的 file（相对工程目录）
    std::string previewPath; // 可显示的本地预览图（jpg/png），没有则空
    std::string source;      // 工坊 / 自建 / 默认
    std::string workshopId;
    std::string hint;        // 不可用原因 / 第一阶段说明
    bool playable = false;   // 第一阶段可直接作为背景（video）
};

// 扫描本机 Wallpaper Engine 壁纸（项目目录 + 创意工坊 431960）。refresh=true 强制重扫。
const std::vector<WeWallpaperEntry>& WeWallpapers(bool refresh = false);
const WeWallpaperEntry* FindWeWallpaper(const std::string& projectDir);
std::string WeWallpaperTypeLabel(const std::string& type);

// 背景纹理同步：wantedProjectDir 为空或不是可播放的 Video 壁纸时，暂停/释放正在解码的视频。
// 返回 0 表示未就绪或失败（调用方回退封面氛围）。
ImTextureID WeWallpaperTexture(const std::string& wantedProjectDir, int* outWidth = nullptr,
                                int* outHeight = nullptr);
// 窗口隐藏/最小化时暂停视频解码；恢复显示时继续。
void WeWallpaperSetSuspended(bool suspended);
// 目标显示尺寸（逻辑/物理像素均可）：沉浸式/全屏/大窗口时提高视频输出分辨率上限（1280/1600/1920 三档）。
void WeWallpaperSetTargetSize(int width, int height);
// 应用退出时释放解码器与 GL 纹理（GL 上下文仍有效时调用）。
void WeWallpaperShutdown();

}  // namespace Ui
