#include "ui/PlayBar.h"

#include <cmath>
#include <cstdio>
#include <string>

#include "ui/Components.h"
#include "ui/ImageCache.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

namespace Ui {

namespace {

std::string formatTime(double ms) {
    if (ms <= 0.0) return "0:00";
    const long long totalSeconds = (long long)(ms / 1000.0);
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%lld:%02lld", totalSeconds / 60, totalSeconds % 60);
    return buffer;
}

uint32_t modeIcon(int mode) {
    switch (mode) {
        case 0: return Icons::PlaylistPlay;
        case 2: return Icons::RepeatOne;
        case 3: return Icons::Shuffle;
        default: return Icons::Repeat;
    }
}

const char* modeName(int mode) {
    switch (mode) {
        case 0: return "顺序播放";
        case 2: return "单曲循环";
        case 3: return "随机播放";
        default: return "列表循环";
    }
}

std::string speedLabel(float rate) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%g×", (double)rate);
    return buffer;
}

}  // namespace

void DrawPlayBar(const PlayBarData& data, PlayBarActions* actions, float width, float height) {
    const ImVec2 windowPos = ImGui::GetWindowPos();
    auto abs = [&](float x, float y) { return ImVec2(windowPos.x + x, windowPos.y + y); };
    ImDrawList* draw = ImGui::GetWindowDrawList();

    // ---------------- 左：当前曲目 ----------------
    // 点击播放条封面进入沉浸模式
    ImGui::SetCursorPos(ImVec2(18.0f, (height - Dimens::CoverPlayer) / 2.0f));
    if (ImGui::InvisibleButton("##cover_immersive", ImVec2(Dimens::CoverPlayer, Dimens::CoverPlayer))) {
        actions->toggleImmersive = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::BeginTooltip()) {
            ImGui::TextUnformatted("点击进入沉浸模式");
            ImGui::EndTooltip();
        }
    }
    if (!data.hasMedia) {
        // 空闲时显示 BM 应用图标（对齐 Java 版默认封面）
        const ImTextureID appIcon = Ui::AppIconTexture();
        if (appIcon != 0) {
            const ImVec2 iconMin = abs(18.0f, (height - Dimens::CoverPlayer) / 2.0f);
            ImGui::GetWindowDrawList()->AddImageRounded(
                appIcon, iconMin,
                ImVec2(iconMin.x + Dimens::CoverPlayer, iconMin.y + Dimens::CoverPlayer),
                ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, 255), 9.0f);
        } else {
            CoverImage(data.title, abs(18.0f, (height - Dimens::CoverPlayer) / 2.0f),
                       Dimens::CoverPlayer, 9.0f, data.coverUrl, data.coverPath);
        }
    } else {
        CoverImage(data.title, abs(18.0f, (height - Dimens::CoverPlayer) / 2.0f),
                   Dimens::CoverPlayer, 9.0f, data.coverUrl, data.coverPath);
    }
    TextEllipsis(data.title, 236.0f, GetFonts().body, Colors::Text, abs(80.0f, 20.0f));
    TextEllipsis(data.artist, 236.0f, GetFonts().small, Colors::Text3, abs(80.0f, 39.0f));
    // 与右侧音量条同一水平中心线（用户反馈：原来偏高，下移与音量条齐平）
    ImGui::SetCursorPos(ImVec2(18.0f + 330.0f - 32.0f, 22.0f));
    if (IconButton("download_current", Icons::Download, 32.0f, 17.0f, Colors::Text2, false,
                   data.hasMedia, "下载当前曲目（M3）")) {
        actions->download = true;
    }

    // ---------------- 中：控制 + 进度 ----------------
    const float centerX = width / 2.0f;
    const float controlsWidth = 244.0f;
    const float controlsLeft = centerX - controlsWidth / 2.0f;
    // 图标按钮的字形在行框里偏上（字体 ascent），所以命中框要比播放键的 y 再往下挪一点，
    // 视觉上才和其它元素同一条水平中心线（用户反馈的「除播放键外按钮偏上」）。
    ImGui::SetCursorPos(ImVec2(controlsLeft, 11.0f));
    if (IconButton("mode", modeIcon(data.mode), 32.0f, 17.0f, Colors::Text2, false, true, modeName(data.mode))) {
        actions->cycleMode = true;
    }
    ImGui::SetCursorPos(ImVec2(controlsLeft + 50.0f, 11.0f));
    if (IconButton("prev", Icons::SkipPrevious, 32.0f, 20.0f, Colors::Text, false, data.hasMedia, "上一首")) {
        actions->previous = true;
    }
    ImGui::SetCursorPos(ImVec2(controlsLeft + 100.0f, 8.0f));
    if (PlayCircleButton("playpause", data.playing, 38.0f)) actions->togglePlay = true;
    ImGui::SetCursorPos(ImVec2(controlsLeft + 156.0f, 11.0f));
    if (IconButton("next", Icons::SkipNext, 32.0f, 20.0f, Colors::Text, false, data.hasMedia, "下一首")) {
        actions->next = true;
    }

    // 倍速：紧凑胶囊显示当前倍速，点开选档位；保持音调开关放在同一个菜单里，默认开。
    const std::string speedText = speedLabel(data.playbackRate);
    const float speedLabelWidth = MeasureText(GetFonts().small, FontSize::Small, speedText);
    const float speedWidth = speedLabelWidth + 16.0f;
    const float speedX = controlsLeft + controlsWidth - speedWidth;
    const float speedY = 15.0f;
    ImGui::PushID("speed_chip");
    ImGui::SetCursorPos(ImVec2(speedX, speedY));
    const bool speedClicked = ImGui::InvisibleButton("##speed", ImVec2(speedWidth, 24.0f));
    const bool speedHovered = ImGui::IsItemHovered();
    if (speedHovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::BeginTooltip()) {
            ImGui::Text("倍速 %s · %s", speedText.c_str(),
                        data.preservePitch ? "保持音调" : "随速度变调");
            ImGui::EndTooltip();
        }
    }
    draw->AddRectFilled(abs(speedX, speedY), abs(speedX + speedWidth, speedY + 24.0f),
                        speedHovered ? Colors::Hover : Colors::TagBg, 11.0f);
    draw->AddText(GetFonts().small, FontSize::Small,
                  abs(speedX + (speedWidth - speedLabelWidth) * 0.5f, speedY + 3.0f),
                  Colors::Text2, speedText.c_str());
    if (speedClicked) ImGui::OpenPopup("speed_menu");
    ImGui::PushStyleColor(ImGuiCol_PopupBg, Ui::Vec4(Ui::Colors::Dialog));
    ImGui::PushStyleColor(ImGuiCol_Text, Ui::Vec4(Ui::Colors::Text));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 10.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 6.0f));
    if (ImGui::BeginPopup("speed_menu")) {
        for (float option : kPlaybackRateOptions) {
            std::string label = speedLabel(option);
            if (option == 1.0f) label += "（正常）";
            if (ImGui::Selectable(label.c_str(), std::fabs(option - data.playbackRate) < 0.001f)) {
                actions->playbackRateSelected = true;
                actions->playbackRate = option;
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::Separator();
        bool preserve = data.preservePitch;
        if (ImGui::Checkbox("保持音调（不变调）", &preserve)) {
            actions->preservePitchChanged = true;
            actions->preservePitch = preserve;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("取消勾选后，变速会同时改变音调");
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(2);
    ImGui::PopID();

    // 进度条（拖动中只改预览，松手才 seek；和 Java 版 BmSlider 的行为一致）
    static bool seeking = false;
    static float seekDraft = 0.0f;
    const float progressLeft = 18.0f + 330.0f + 18.0f;
    const float progressRight = width - 18.0f - 350.0f - 18.0f;
    const float progressWidth = progressRight - progressLeft;
    const float ratio = data.durationMs > 0.0 ? (float)(data.positionMs / data.durationMs) : 0.0f;
    const std::string posText = formatTime(seeking ? seekDraft * data.durationMs : data.positionMs);
    const std::string durText = data.durationMs > 0.0 ? formatTime(data.durationMs) : "--:--";
    draw->AddText(GetFonts().small, 15.0f, abs(progressLeft, 49.0f), Colors::Text3, posText.c_str());
    ImGui::SetCursorPos(ImVec2(progressLeft + 38.0f, 50.0f));
    float sliderValue = seeking ? seekDraft : (ratio < 0.0f ? 0.0f : (ratio > 1.0f ? 1.0f : ratio));
    const SliderResult seekResult =
        ThinSlider("seek", &sliderValue, progressWidth - 76.0f, 14.0f, 4.0f, Colors::Brand);
    if (seekResult.changed) {
        seeking = true;
        seekDraft = sliderValue;
    }
    if (seekResult.finished) {
        seeking = false;
        actions->seekFinished = true;
        actions->seekMs = (double)seekDraft * data.durationMs;
    }
    const float durationWidth = MeasureText(GetFonts().small, 15.0f, durText);
    draw->AddText(GetFonts().small, 15.0f,
                  abs(progressRight - durationWidth, 49.0f), Colors::Text3, durText.c_str());

    // ---------------- 右：音量 / 输出设备 / 定时 / 队列 ----------------
    const float rightWidth = 290.0f;
    const float rightLeft = width - 18.0f - rightWidth;
    // 音量组
    const std::string volumeIcon =
        Icons::Utf8(data.volume <= 0 ? Icons::VolumeOff
                                     : (data.volume < 50 ? Icons::VolumeDown : Icons::VolumeUp));
    // 右侧音量组和三个图标放在「播放键中心」与「进度条中心」之间（取中间线）：
    // 既不会像之前那样贴着播放键显得偏上，也不会沉到最底部和进度条挤在一起。
    const float controlsCenterY = 8.0f + 19.0f;       // 播放键 / 控制行中心（局部 y=27）
    const float progressCenterY = 50.0f + 7.0f;       // 进度条中心（局部 y=57）
    const float rightCenterY = (controlsCenterY + progressCenterY) * 0.5f - 4.0f;  // 38（用户要求再上移一点）

    // 音质胶囊：在线曲目可点开档位菜单；本地/缓存曲目只读显示自动识别的音质。
    if (data.showQuality) {
        const bool local = data.qualityLocal;
        const std::string label = local ? (data.qualityLabel.empty() ? "本地" : data.qualityLabel)
                                        : data.qualityLabel;
        // 胶囊宽度按文字自适应（之前固定 66px，短档位会多出一截空白）
        const float labelWidth = MeasureText(GetFonts().small, FontSize::Small, label);
        float chipWidth = 14.0f + labelWidth + 14.0f;
        const float maxChipWidth = rightLeft - (progressRight + 8.0f) - 6.0f;
        if (chipWidth > maxChipWidth) chipWidth = maxChipWidth;
        const float chipHeight = 24.0f;
        const float chipX = progressRight + 8.0f;
        const float chipY = rightCenterY - chipHeight / 2.0f;
        ImGui::PushID("quality_chip");
        ImGui::SetCursorPos(ImVec2(chipX, chipY));
        const bool qualityClicked = ImGui::InvisibleButton("##quality", ImVec2(chipWidth, chipHeight));
        const bool qualityHovered = ImGui::IsItemHovered();
        if (!local && qualityHovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        draw->AddRectFilled(abs(chipX, chipY), abs(chipX + chipWidth, chipY + chipHeight),
                            qualityHovered ? Colors::Hover : Colors::TagBg, 11.0f);
        // 文字水平居中（不再画下拉三角，右侧不会再多出一块空白）
        TextEllipsis(label, labelWidth + 1.0f, GetFonts().small, Colors::Text2,
                     abs(chipX + (chipWidth - labelWidth) * 0.5f, chipY + 3.0f));
        if (local) {
            // 本地音质只展示：悬停看编码/码率/采样率/位深，不弹出在线档位菜单。
            if (qualityHovered && !data.qualityTooltip.empty()) {
                ImGui::BeginTooltip();
                ImGui::PushTextWrapPos(ImGui::GetFontSize() * 24.0f);
                ImGui::TextUnformatted(data.qualityTooltip.c_str());
                ImGui::PopTextWrapPos();
                ImGui::EndTooltip();
            }
        } else {
            if (qualityClicked) ImGui::OpenPopup("quality_menu");
            ImGui::PushStyleColor(ImGuiCol_PopupBg, Ui::Vec4(Ui::Colors::Dialog));
            ImGui::PushStyleColor(ImGuiCol_Text, Ui::Vec4(Ui::Colors::Text));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 10.0f));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 6.0f));
            if (ImGui::BeginPopup("quality_menu")) {
                struct QualityOption {
                    int id;
                    const char* label;
                };
                const QualityOption options[] = {
                    {0, "自动（推荐）"}, {30280, "192K"},   {30232, "132K"},
                    {30216, "64K"},      {30251, "Hi-Res 无损"}, {30250, "杜比全景声"},
                };
                for (const QualityOption& option : options) {
                    const bool selected = option.id == data.qualityId;
                    if (ImGui::Selectable(option.label, selected)) {
                        actions->qualitySelected = true;
                        actions->qualityId = option.id;
                        ImGui::CloseCurrentPopup();
                    }
                }
                ImGui::EndPopup();
            }
            ImGui::PopStyleVar(3);
            ImGui::PopStyleColor(2);
        }
        ImGui::PopID();
    }

    // 与右侧「11%」文字的视觉中心对齐（实测图标字体在 em 框里偏上）
    draw->AddText(GetFonts().body, 18.0f, abs(rightLeft, rightCenterY - 3.0f), Colors::Text2,
                  volumeIcon.c_str());
    static bool volumeDragging = false;
    static float volumeDraft = 0.8f;
    if (!volumeDragging) volumeDraft = data.volume / 100.0f;
    ImGui::SetCursorPos(ImVec2(rightLeft + 24.0f, rightCenterY - 4.5f));
    float volumeValue = volumeDraft;
    const SliderResult volumeResult = ThinSlider("volume", &volumeValue, 110.0f, 14.0f, 4.0f, Colors::Text2);
    if (volumeResult.changed) {
        volumeDragging = true;
        volumeDraft = volumeValue;
        actions->volume = (int)std::lround(volumeValue * 100.0f);
        actions->volumeChanged = true;
    }
    if (volumeResult.finished) {
        volumeDragging = false;
        actions->volumeFinished = true;
        actions->volume = (int)std::lround(volumeDraft * 100.0f);
    }
    const std::string volumeText =
        (int)std::lround(volumeValue * 100.0f) == 0 ? "静音" :
        std::to_string((int)std::lround(volumeValue * 100.0f)) + "%";
    const float volumeTextWidth = MeasureText(GetFonts().small, 15.0f, volumeText);
    draw->AddText(GetFonts().small, 15.0f, abs(rightLeft + 24.0f + 110.0f + 6.0f + 34.0f - volumeTextWidth, rightCenterY - 5.0f),
                  Colors::Text3, volumeText.c_str());
    // 滚轮微调音量：鼠标在音量组（图标+滑条+百分比）上时，滚轮 ±2%
    {
        const ImVec2 volumeMin = abs(rightLeft - 2.0f, rightCenterY - 16.0f);
        const ImVec2 volumeMax = abs(rightLeft + 174.0f, rightCenterY + 16.0f);
        if (ImGui::IsMouseHoveringRect(volumeMin, volumeMax)) {
            const float wheel = ImGui::GetIO().MouseWheel;
            if (wheel != 0.0f) actions->volumeWheelDelta = wheel;
        }
    }

    ImGui::SetCursorPos(ImVec2(rightLeft + 182.0f, rightCenterY - 14.0f));
    if (IconButton("output_device", Icons::Headset, 28.0f, 16.0f, Colors::Text2, false, true, "输出设备（M4）")) {
        actions->openOutputDevice = true;
    }
    ImGui::SetCursorPos(ImVec2(rightLeft + 220.0f, rightCenterY - 14.0f));
    if (IconButton("sleep_timer", Icons::Bedtime, 28.0f, 16.0f, Colors::Text2, false, true, "定时关闭（M4）")) {
        actions->openSleepTimer = true;
    }
    ImGui::SetCursorPos(ImVec2(rightLeft + 258.0f, rightCenterY - 14.0f));
    if (IconButton("queue", Icons::PlaylistPlay, 28.0f, 16.0f, Colors::Text2, false, true, "播放队列")) {
        actions->openQueue = true;
    }
}

}  // namespace Ui
