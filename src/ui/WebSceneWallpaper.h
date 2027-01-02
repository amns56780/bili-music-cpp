#pragma once

#include <imgui.h>

#include <cstdint>
#include <string>
#include <vector>

// 第二阶段正式接入：WebView2 + WebWallGL 渲染本机 Wallpaper Engine 的 Scene 与 Web 壁纸。
// 流程：只读 loopback 静态服务 → 隐藏宿主 WebView2（位于主窗口正下方）→ CDP Page.startScreencast
//   → JPEG 解码 → GL 纹理；约 30fps 上限、三档抓帧尺寸；窗口隐藏/最小化时冻结并暂停抓帧。
namespace Ui {

// 每帧调用：wantedDir / kind("scene"|"web") / entryFile(web 入口，scene 可空) 指定要渲染的壁纸。
// 传空目录、或 kind 非 scene/web 时释放当前实例并返回 0（调用方回退封面氛围）。
// 返回 0 表示加载中/失败/未切换；outWidth/outHeight 为纹理尺寸。
ImTextureID WebWallpaperTexture(const std::string& wantedDir, const std::string& kind,
                                const std::string& entryFile, int* outWidth = nullptr,
                                int* outHeight = nullptr);

// 窗口隐藏/最小化时暂停 WebView2（冻结页面、停止抓帧、隐藏宿主窗口），恢复显示时继续。
void WebWallpaperSetSuspended(bool suspended);
// 目标显示尺寸（实际渲染区域像素）：WebView2 宿主与 CDP 抓帧跟随该尺寸（防抖后在同一实例内调整，不重建 WebView2）。
void WebWallpaperSetTargetSize(int width, int height);
// 前台/后台状态：前台按档位约 24/30fps；窗口失焦时降到约 12/15fps，隐藏/最小化时暂停。
void WebWallpaperSetForeground(bool foreground);
// 性能/画质档位："saver"（省电）、"balanced"（均衡，默认）、"high"（高清）。
// 切换后当前场景/网页壁纸会在防抖后重载使档位生效。
void WebWallpaperSetPerformance(const std::string& profile);
std::string WebWallpaperPerformance();
// 新画面淡入期间返回上一帧纹理与 alpha（0..1）；无过渡时返回 0。
ImTextureID WebWallpaperPreviousTexture(int* outWidth, int* outHeight, float* alpha);
// 最近显示过的纹理（即使当前加载中/已停止），供跨类型切换占位。
ImTextureID WebWallpaperLastTexture(int* outWidth, int* outHeight);

bool WebWallpaperActive();
// 供壁纸库页脚/设置显示的当前状态（加载中/运行中/失败原因）；空闲时为空。
std::string WebWallpaperStatusText();
std::string WebWallpaperLastError();
std::string WebWallpaperStats();

// 调试/测试工具用：取最新一帧 RGBA 与帧序号。
bool WebWallpaperLatestFrame(std::vector<unsigned char>* rgba, int* width, int* height,
                             uint64_t* seq);
// 应用退出时释放 WebView2 实例与 GL 纹理（GL 上下文仍有效时调用）。
void WebWallpaperShutdown();

}  // namespace Ui
