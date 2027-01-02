#pragma once

#include <imgui.h>

#include <string>
#include <vector>

// 封面图纹理缓存：
// - 本地文件（coverPath）同步加载
// - 网络图片（coverUrl）后台线程下载，下一帧在主线程上传成 GL 纹理
// 没准备好时返回 0，调用方退化成渐变占位。
namespace Ui {

ImTextureID CoverTextureFor(const std::string& coverUrl, const std::string& coverPath);

// 壁纸库预览缩略图：后台线程读图、居中裁剪并缩放到 width×height；主线程只上传小纹理。
// 未就绪返回 0，调用方显示占位，不阻塞 UI 线程。
ImTextureID ThumbnailTextureFor(const std::string& path, int width, int height);

// 最近一次显示过的 WE 壁纸画面缓存（RGB，最大 1600 宽），用于启动/切换时占位，
// 避免先闪默认背景。key 标识壁纸（类型/目录/入口），不匹配时不会使用旧缓存。
bool WallpaperLastFrameLoad(const std::string& key, std::vector<unsigned char>* rgb, int* width, int* height);
void WallpaperLastFrameSaveAsync(const std::string& key, const unsigned char* rgb, int width, int height);

// 查询纹理原始像素尺寸（用于按 Java 版 ContentScale.Crop 居中裁切）
bool CoverTextureSize(ImTextureID texture, int* width, int* height);

// BM 应用图标纹理（底部播放条空闲时显示）
ImTextureID AppIconTexture();

// 封面主色：a 主色 / b 辅色 / c 对比色 / d 暗底；封面未就绪或没有封面时按 seed 返回稳定备用配色。
struct ColorPalette {
    unsigned char a[3];
    unsigned char b[3];
    unsigned char c[3];
    unsigned char d[3];
};
ColorPalette PaletteForCover(const std::string& coverUrl, const std::string& coverPath,
                             const std::string& seed);

// 封面取色的程序化氛围背景纹理（style: "silk" / "mist" / "aurora"）。
ImTextureID AmbienceTexture(const ColorPalette& palette, const std::string& style);

// 背景图片纹理（带模糊，失败返回 0）：
// - 桌面壁纸：读取当前 Windows 壁纸，并在路径/文件变化时自动刷新
// - 本地图片：读取指定路径，并在文件变化时刷新
ImTextureID WallpaperBackgroundTexture();
ImTextureID ImageBackgroundTexture(const std::string& path);

// 旧接口保留（等价于新的带刷新版本）
ImTextureID BlurredWallpaperTexture();
ImTextureID BlurredImageTexture(const std::string& path);

// 主线程每帧调用：把后台下载完成的字节上传成 OpenGL 纹理
void PumpImageCache();

void ClearImageCache();

}  // namespace Ui
