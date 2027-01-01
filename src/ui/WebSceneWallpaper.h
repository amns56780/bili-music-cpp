#pragma once

#include <imgui.h>

#include <cstdint>
#include <string>
#include <vector>

// 第二阶段原型：WebView2 承载 MIT 的 WebWallGL 渲染本机 Scene 壁纸，
// 通过 CDP Page.startScreencast 抓帧 → JPEG 解码 → GL 纹理。
namespace Ui {

bool WebSceneProtoStart(const std::string& projectDir);
bool WebSceneProtoActive();
void WebSceneProtoTick();
ImTextureID WebSceneProtoTexture(int* outWidth = nullptr, int* outHeight = nullptr);
bool WebSceneProtoLatestFrame(std::vector<unsigned char>* rgba, int* width, int* height,
                              uint64_t* seq);
std::string WebSceneProtoStats();
void WebSceneProtoSetVisible(bool visible);
void WebSceneProtoShutdown();

}  // namespace Ui
