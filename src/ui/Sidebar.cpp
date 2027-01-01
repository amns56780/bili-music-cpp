#include "ui/Sidebar.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "ui/Components.h"
#include "ui/DragScroll.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

namespace Ui {

namespace {

std::string sourceLabel(const std::string& sourceType) {
    if (sourceType == "FAV") return "收藏夹";
    if (sourceType == "TOVIEW" || sourceType == "TO_VIEW") return "稍后再看";
    if (sourceType == "UPLOAD" || sourceType == "SPACE") return "UP主投稿";
    if (sourceType == "SEASON") return "合集";
    if (sourceType == "LOCAL") return "本地";
    return "手动新建";
}

void drawPlaylistRow(const ImVec2& origin, const StoredPlaylist& playlist, const std::string& subtitle,
                     bool selected, float rowWidth, SidebarActions* actions,
                     std::vector<std::pair<long long, std::pair<ImVec2, ImVec2>>>* rowRects,
                     bool* dragging, long long* dragId, float* dragGrabOffsetY) {
    ImGui::PushID((int)playlist.id);
    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX(), ImGui::GetCursorPosY()));
    const bool pressed = ImGui::InvisibleButton("##row", ImVec2(rowWidth, 54.0f));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const ImVec2 pos = ImGui::GetItemRectMin();
    if (rowRects != nullptr) {
        rowRects->push_back({playlist.id, {pos, ImVec2(pos.x + rowWidth, pos.y + 54.0f)}});
    }
    if (dragging != nullptr && ImGui::IsItemActive() &&
        ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6.0f)) {
        if (!*dragging && dragGrabOffsetY != nullptr) {
            *dragGrabOffsetY = ImGui::GetIO().MousePos.y - pos.y;
        }
        *dragging = true;
        if (dragId != nullptr) *dragId = playlist.id;
    }
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (selected || hovered) {
        draw->AddRectFilled(pos, ImVec2(pos.x + rowWidth, pos.y + 54.0f),
                            selected ? Colors::Active : Colors::Hover, Dimens::RadiusRow);
    }
    if (selected) {
        draw->AddRectFilled(ImVec2(pos.x + 3.0f, pos.y + 27.0f - 12.0f),
                            ImVec2(pos.x + 6.0f, pos.y + 27.0f + 12.0f), Colors::Brand, 2.0f);
    }
    CoverImage(playlist.title.empty() ? playlist.sourceType : playlist.title,
               ImVec2(pos.x + 11.0f, pos.y + (54.0f - Dimens::CoverSide) / 2.0f),
               Dimens::CoverSide, Dimens::RadiusCoverSm, playlist.coverUrl, playlist.coverPath);
    const float textX = pos.x + 11.0f + Dimens::CoverSide + 10.0f;
    const float textWidth = rowWidth - (textX - pos.x) - 10.0f;
    TextEllipsis(playlist.title, textWidth, GetFonts().body, Colors::Text,
                 ImVec2(textX, pos.y + 10.0f));
    TextEllipsis(subtitle, textWidth, GetFonts().small, Colors::Text3,
                 ImVec2(textX, pos.y + 30.0f));
    ImGui::PopID();
    if (pressed && (dragging == nullptr || !*dragging)) {
        actions->selectPlaylist = true;
        actions->playlistId = playlist.id;
    }
}

// 底部常驻工具条布局：侧栏宽 240，左右各留 8，4 列 × 2 行。
constexpr float kToolbarSidePadding = 8.0f;
constexpr float kToolbarTopGap = 8.0f;
constexpr float kToolbarBottomMargin = 6.0f;
constexpr float kToolbarRowHeight = 48.0f;
constexpr float kToolbarRowGap = 2.0f;
constexpr float kToolbarColGap = 4.0f;

// 常驻工具块（参考设计稿 .tool-btn）：圆角 11，图标在上（19px）、标签在下（10.5px）。
// origin 是块的屏幕坐标左上角；返回是否被点击。badge < 0 时不画数量角标。
bool sidebarToolTile(const char* id, uint32_t icon, const std::string& label, ImVec2 origin,
                     float width, float height, const std::string& tooltip, int badge) {
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(origin);
    const bool pressed = ImGui::InvisibleButton("##tile", ImVec2(width, height));
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float radius = 11.0f;
    if (hovered || held) {
        // 半透明白色玻璃高亮，不用实心灰底
        draw->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height),
                            held ? Colors::Active : Colors::Hover, radius);
        draw->AddRect(origin, ImVec2(origin.x + width, origin.y + height),
                      IM_COL32(255, 255, 255, 44), radius, 0, 1.0f);
    }
    ImFont* font = GetFonts().body;
    const float iconSize = 19.0f;
    const std::string glyph = Icons::Utf8(icon);
    const float iconWidth = font->CalcTextSizeA(iconSize, FLT_MAX, 0.0f, glyph.c_str()).x;
    const std::string badgeText =
        badge < 0 ? std::string() : (badge > 99 ? std::string("99+") : std::to_string(badge));
    float badgeW = 0.0f;
    float badgeTextW = 0.0f;
    if (!badgeText.empty()) {
        badgeTextW = font->CalcTextSizeA(8.5f, FLT_MAX, 0.0f, badgeText.c_str()).x;
        badgeW = std::max(14.0f, badgeTextW + 7.0f);
    }
    // 角标比单字宽时把图标略往左让，避免两位/三位数压到图标
    const float iconShift = badgeW > 14.0f ? (badgeW - 14.0f) * 0.5f : 0.0f;
    // 图标字形视觉中心约在 textTop + 0.325 * size；按此让图标落在块内上半区
    const float iconTop = origin.y + 16.5f - iconSize * 0.325f;
    draw->AddText(font, iconSize,
                  ImVec2(origin.x + (width - iconWidth) * 0.5f - iconShift, iconTop),
                  hovered ? Colors::BrandHover : Colors::Text2, glyph.c_str());
    const float labelSize = 10.5f;
    const float labelWidth = font->CalcTextSizeA(labelSize, FLT_MAX, 0.0f, label.c_str()).x;
    draw->AddText(font, labelSize,
                  ImVec2(origin.x + (width - labelWidth) * 0.5f, origin.y + 29.5f),
                  hovered ? Colors::Text : Colors::Text2, label.c_str());
    if (!badgeText.empty()) {
        const float badgeH = 12.0f;
        const ImVec2 bMin(origin.x + width - badgeW - 3.0f, origin.y + 3.0f);
        const ImVec2 bMax(bMin.x + badgeW, bMin.y + badgeH);
        draw->AddRectFilled(bMin, bMax, Colors::BrandSoft, badgeH * 0.5f);
        draw->AddRect(bMin, bMax, IM_COL32(0xEC, 0x41, 0x41, 100), badgeH * 0.5f, 0, 1.0f);
        draw->AddText(font, 8.5f,
                      ImVec2((bMin.x + bMax.x - badgeTextW) * 0.5f, bMin.y + 1.0f),
                      Colors::Text, badgeText.c_str());
    }
    if (hovered && !tooltip.empty()) {
        ImGui::BeginTooltip();
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 18.0f);
        ImGui::TextUnformatted(tooltip.c_str());
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
    ImGui::PopID();
    return pressed;
}

}  // namespace

void DrawSidebar(const LibraryStore& store, long long selectedPlaylistId, float height,
                 const std::string& statusText, bool statusIsError, int playlistCount,
                 bool loggedIn, const std::string& userName, long long userId,
                 bool actionsExpanded, SidebarActions* actions) {
    const float width = Dimens::SidebarWidth;

    // 本函数接收到的工作区（子窗口）左上角，全部局部坐标都基于它换算
    const ImVec2 windowPos = ImGui::GetWindowPos();
    auto abs = [&](float x, float y) { return ImVec2(windowPos.x + x, windowPos.y + y); };
    ImDrawList* draw = ImGui::GetWindowDrawList();

    // ---------------- 账号卡 ----------------
    const std::string avatarSeed = loggedIn && !userName.empty() ? userName : "B";
    CoverPlaceholder(avatarSeed, abs(16.0f, 18.0f), 36.0f, 18.0f);
    const std::string displayName = loggedIn ? userName : "未登录";
    TextEllipsis(displayName, 120.0f, GetFonts().body, Colors::Text, abs(62.0f, 21.0f));
    const std::string accountSub = loggedIn ? ("UID " + std::to_string(userId)) : "本地播放可用";
    TextEllipsis(accountSub, 120.0f, GetFonts().small, Colors::Text3, abs(62.0f, 40.0f));
    ImGui::SetCursorPos(ImVec2(width - 10.0f - 64.0f, 20.0f));
    if (GhostButton("##login", loggedIn ? "退出" : "登录", 0, 28.0f)) {
        if (loggedIn) {
            actions->logout = true;
        } else {
            actions->login = true;
        }
    }

    // ---------------- 粘贴链接入口 ----------------
    ImGui::SetCursorPos(ImVec2(12.0f, 66.0f));
    ImGui::PushID("paste_link");
    const bool linkPressed = ImGui::InvisibleButton("##link", ImVec2(width - 24.0f, 32.0f));
    const bool linkHovered = ImGui::IsItemHovered();
    if (linkHovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const ImVec2 linkPos = ImGui::GetItemRectMin();
    draw->AddRectFilled(linkPos, ImVec2(linkPos.x + width - 24.0f, linkPos.y + 32.0f), Colors::Hover, 16.0f);
    const std::string linkIcon = Icons::Utf8(Icons::Link);
    // 按墨迹实测上移：图标 +7、文字 +7.5，上下留白一致
    draw->AddText(GetFonts().body, 18.0f, ImVec2(linkPos.x + 12.0f, linkPos.y + 7.0f), Colors::Text3,
                  linkIcon.c_str());
    draw->AddText(GetFonts().small, 15.0f,
                  ImVec2(linkPos.x + 12.0f + 16.0f + 8.0f, linkPos.y + 7.5f), Colors::Text3,
                  "粘贴链接 / BV 号 / 歌单分享码");
    ImGui::PopID();
    if (linkPressed) actions->pasteLink = true;

    // ---------------- 分组标题 ----------------
    draw->AddText(GetFonts().small, 15.0f, abs(18.0f, 116.0f), Colors::Text3, "我的歌单");
    ImGui::SetCursorPos(ImVec2(width - 10.0f - 28.0f, 106.0f));
    if (IconButton("##new_playlist", Icons::Add, 28.0f, 16.0f, Colors::Text2, false, true,
                   "新建歌单（M3 实现）")) {
        actions->createPlaylist = true;
    }

    // ---------------- 歌单列表 ----------------
    const float listTop = 146.0f;
    // 底部区域：常驻工具条两行高度 + 顶/底留白
    const float bottomArea = kToolbarTopGap + kToolbarRowHeight * 2.0f + kToolbarRowGap +
                             kToolbarBottomMargin;
    const float statusArea = statusText.empty() ? 0.0f : 22.0f;
    const float listHeight = height - listTop - bottomArea - statusArea;
    if (listHeight > 40.0f) {
        ImGui::SetCursorPos(ImVec2(8.0f, listTop));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
        ImGui::BeginChild("##playlist_list", ImVec2(width - 16.0f, listHeight), ImGuiChildFlags_None);
        const float rowWidth = ImGui::GetContentRegionAvail().x;
        // 拖动排序：按住歌单行上下拖动（松手后写回 playlists.json 的数组顺序）
        std::vector<std::pair<long long, std::pair<ImVec2, ImVec2>>> rowRects;
        static long long dragPlaylistId = -1;
        static bool draggingPlaylist = false;
        static float dragPlaylistGrabOffsetY = 0.0f;
        for (const StoredPlaylist& playlist : store.playlists()) {
            const std::string subtitle = sourceLabel(playlist.sourceType) + " · " +
                                         std::to_string(store.songCount(playlist.id)) + " 首";
            drawPlaylistRow(ImGui::GetWindowPos(), playlist, subtitle,
                            playlist.id == selectedPlaylistId, rowWidth, actions, &rowRects,
                            &draggingPlaylist, &dragPlaylistId, &dragPlaylistGrabOffsetY);
            ImGui::Dummy(ImVec2(1.0f, 2.0f));
        }
        if (draggingPlaylist && !rowRects.empty()) {
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            int targetIndex = (int)rowRects.size();  // 默认追加到末尾
            for (size_t i = 0; i < rowRects.size(); ++i) {
                const ImVec2& rectMin = rowRects[i].second.first;
                const ImVec2& rectMax = rowRects[i].second.second;
                if (mouse.y < (rectMin.y + rectMax.y) * 0.5f) {
                    targetIndex = (int)i;
                    break;
                }
            }
            if (targetIndex < 0) targetIndex = 0;
            float lineY = rowRects.back().second.second.y;
            if (targetIndex < (int)rowRects.size()) {
                lineY = rowRects[(size_t)targetIndex].second.first.y;
            }
            ImDrawList* dragDraw = ImGui::GetWindowDrawList();
            dragDraw->AddLine(ImVec2(rowRects[0].second.first.x, lineY),
                              ImVec2(rowRects[0].second.second.x, lineY), Colors::Brand, 2.0f);
            // 拖到上下边缘自动滚动：与曲目页共用 56px 热区、距离平方变速、按帧时间计速。
            const float winTop = ImGui::GetWindowPos().y;
            const float winBottom = winTop + ImGui::GetWindowSize().y;
            const float delta = DragScroll::ScrollDelta(mouse.y, winTop, winBottom,
                                                         ImGui::GetIO().DeltaTime);
            if (delta != 0.0f) {
                const float next = std::clamp(ImGui::GetScrollY() + delta, 0.0f,
                                               ImGui::GetScrollMaxY());
                ImGui::SetScrollY(next);
            }
            // 原位置留空槽，拖动中的歌单行用跟手浮卡画在最上。
            for (const auto& row : rowRects) {
                if (row.first == dragPlaylistId) {
                    dragDraw->AddRectFilled(row.second.first, row.second.second,
                                            Colors::BgSide, Dimens::RadiusRow);
                    dragDraw->AddRect(row.second.first, row.second.second,
                                      Colors::Divider, Dimens::RadiusRow, 0, 1.0f);
                    break;
                }
            }
            const StoredPlaylist* draggedPlaylist = nullptr;
            for (const StoredPlaylist& p : store.playlists()) {
                if (p.id == dragPlaylistId) {
                    draggedPlaylist = &p;
                    break;
                }
            }
            if (draggedPlaylist != nullptr) {
                const float ghostY = mouse.y - dragPlaylistGrabOffsetY;
                const float ghostX = rowRects[0].second.first.x;
                const float ghostW = rowRects[0].second.second.x - ghostX;
                const ImVec2 ghostMin(ghostX, ghostY);
                const ImVec2 ghostMax(ghostX + ghostW, ghostY + 54.0f);
                dragDraw->AddRectFilled(ImVec2(ghostMin.x, ghostMin.y + 4.0f),
                                        ImVec2(ghostMax.x, ghostMax.y + 4.0f),
                                        IM_COL32(0, 0, 0, 90), Dimens::RadiusRow);
                dragDraw->AddRectFilled(ghostMin, ghostMax, Colors::Active, Dimens::RadiusRow);
                dragDraw->AddRect(ghostMin, ghostMax, Colors::Brand, Dimens::RadiusRow, 0, 1.5f);
                CoverImage(
                    draggedPlaylist->title.empty() ? draggedPlaylist->sourceType : draggedPlaylist->title,
                    ImVec2(ghostMin.x + 11.0f, ghostY + (54.0f - Dimens::CoverSide) / 2.0f),
                    Dimens::CoverSide, Dimens::RadiusCoverSm, draggedPlaylist->coverUrl,
                    draggedPlaylist->coverPath);
                const float textX = ghostMin.x + 11.0f + Dimens::CoverSide + 10.0f;
                const float textWidth = ghostW - (textX - ghostMin.x) - 10.0f;
                TextEllipsis(draggedPlaylist->title, textWidth, GetFonts().body, Colors::Text,
                             ImVec2(textX, ghostY + 10.0f));
                const std::string sub = sourceLabel(draggedPlaylist->sourceType) + " · " +
                                        std::to_string(store.songCount(draggedPlaylist->id)) + " 首";
                TextEllipsis(sub, textWidth, GetFonts().small, Colors::Text3,
                             ImVec2(textX, ghostY + 30.0f));
            }
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                actions->reorderPlaylist = true;
                actions->reorderPlaylistId = dragPlaylistId;
                actions->reorderPlaylistIndex = targetIndex;
                draggingPlaylist = false;
                dragPlaylistId = -1;
            }
        }
        if (store.playlists().empty()) {
            ImGui::SetCursorPos(ImVec2(12.0f, 8.0f));
            TextLabel("还没有歌单。先用 Java 版导入歌单（数据目录共用）。");
        }
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    // ---------------- 状态行 + 分隔线 + 常驻工具条 ----------------
    const float dividerY = height - bottomArea;
    if (!statusText.empty()) {
        TextEllipsis(statusText, width - 24.0f, GetFonts().small,
                     statusIsError ? Colors::Brand : Colors::Text3, abs(12.0f, dividerY - 22.0f));
        // 状态文字被截断时，悬停显示完整内容
        ImGui::SetCursorPos(ImVec2(8.0f, dividerY - 24.0f));
        ImGui::PushID("status_hint");
        ImGui::InvisibleButton("##status_hint", ImVec2(width - 16.0f, 20.0f));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", statusText.c_str());
        ImGui::PopID();
    }
    // DividerLine 内部直接写屏幕坐标，这里用 abs() 把侧栏局部坐标换算过去。
    draw->AddLine(abs(0.0f, dividerY), abs(width, dividerY), Colors::Divider, 1.0f);

    // 常驻平铺工具条：4 列 × 2 行。actionsExpanded 是旧折叠状态的遗留参数，
    // 保留函数签名但不再影响显示（永远平铺，不再有「功能 ^」折叠头）。
    (void)actionsExpanded;
    const float tileW = (width - kToolbarSidePadding * 2.0f - kToolbarColGap * 3.0f) / 4.0f;
    const float row1Y = dividerY + kToolbarTopGap;
    const float row2Y = row1Y + kToolbarRowHeight + kToolbarRowGap;
    auto tileX = [&](int col) { return kToolbarSidePadding + (float)col * (tileW + kToolbarColGap); };

    if (sidebarToolTile("now_playing", Icons::MusicNote, "正在播放", abs(tileX(0), row1Y), tileW,
                        kToolbarRowHeight, "打开正在播放页：封面取色 / 壁纸背景 / 真实频谱", -1)) {
        actions->openNowPlaying = true;
    }
    if (sidebarToolTile("local_music", Icons::FolderOpen, "本地音乐", abs(tileX(1), row1Y), tileW,
                        kToolbarRowHeight,
                        "扫描本地音乐文件夹：点右上角「…」菜单 →「扫描本地音乐文件夹」", -1)) {
        actions->openLocalMusic = true;
    }
    if (sidebarToolTile("output_device", Icons::Headset, "输出设备", abs(tileX(2), row1Y), tileW,
                        kToolbarRowHeight,
                        "选择音乐输出到哪个设备；下一首 / 重新播放后生效", -1)) {
        actions->openOutputDevice = true;
    }
    if (sidebarToolTile("game_voice", Icons::GraphicEq, "游戏放歌", abs(tileX(3), row1Y), tileW,
                        kToolbarRowHeight,
                        "游戏内放歌：把音乐（可混入主麦）送到虚拟麦克风 BILIMUSIC，供无畏契约 / QQ / 微信语音使用",
                        -1)) {
        actions->openGameVoice = true;
    }
    if (sidebarToolTile("background", Icons::Image, "背景", abs(tileX(0), row2Y), tileW,
                        kToolbarRowHeight,
                        "背景：丝绸/烟雾/极光/桌面壁纸/本地图片/Wallpaper Engine 壁纸", -1)) {
        actions->openBackgroundPanel = true;
    }
    if (sidebarToolTile("cache_settings", Icons::Tune, "播放缓存", abs(tileX(1), row2Y), tileW,
                        kToolbarRowHeight, "网络缓存范围、整首缓存开关、清除播放缓存", -1)) {
        actions->openCacheSettings = true;
    }
    if (sidebarToolTile("import_playlist", Icons::CloudDownload, "导入歌单", abs(tileX(2), row2Y),
                        tileW, kToolbarRowHeight,
                        "从 B 站收藏夹 / UP 主投稿 / 合集 / 视频链接导入歌单（当前 " +
                            std::to_string(playlistCount) + " 个歌单）",
                        playlistCount)) {
        actions->toggleImportMenu = true;
    }
    if (sidebarToolTile("app_settings", Icons::Settings, "设置", abs(tileX(3), row2Y), tileW,
                        kToolbarRowHeight, "版本信息、数据目录、播放缓存、卸载", -1)) {
        actions->openSettings = true;
    }
}

}  // namespace Ui
