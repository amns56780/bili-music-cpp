#pragma once

struct GLFWwindow;
struct ImDrawData;

// 二级菜单景深后处理：整帧先渲染到离屏纹理；有弹出菜单/对话框或登记的菜单矩形时，
// 矩形外做可分离高斯模糊并略微压暗，矩形内保持清晰，再合成到屏幕。
namespace Ui {

// 每帧在 App::draw() 之前调用：清空手绘菜单登记的清晰矩形。
void MenuBlurBeginFrame();
// 手绘二级菜单（不是 ImGui popup 窗口）打开时登记矩形，坐标为 ImGui 屏幕坐标（左上原点）。
void MenuBlurAddRect(float x, float y, float width, float height, float radius);
// 主循环在 ImGui::Render() 之后调用；返回 false 表示后处理不可用，调用方应直接绘制界面。
bool MenuBlurRender(GLFWwindow* window, ImDrawData* drawData);
void MenuBlurShutdown();

}  // namespace Ui
