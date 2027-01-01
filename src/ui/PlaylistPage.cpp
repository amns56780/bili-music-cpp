#include "ui/PlaylistPage.h"

#include <algorithm>
#include <cmath>
#include <ctime>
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

std::string formatDate(int64_t epochMs) {
    if (epochMs <= 0) return {};
    const std::time_t seconds = (std::time_t)(epochMs / 1000);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d", local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
    return buffer;
}

std::string formatDuration(int64_t ms) {
    if (ms <= 0) return "--:--";
    const int64_t totalSeconds = ms / 1000;
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%lld:%02lld", (long long)(totalSeconds / 60),
                  (long long)(totalSeconds % 60));
    return buffer;
}

}  // namespace

void DrawPlaylistPage(const LibraryStore& store, const StoredPlaylist* playlist,
                      const std::vector<const StoredSong*>& songs, long long playingSongId,
                      bool selectMode, const std::set<long long>& selectedSongIds,
                      float contentWidth, float contentHeight, PlaylistPageActions* actions,
                      const char* statusText, bool statusIsError, char* searchText,
                      int searchCapacity, bool* searchFocusRequested) {
    const ImVec2 windowPos = ImGui::GetWindowPos();
    auto abs = [&](float x, float y) { return ImVec2(windowPos.x + x, windowPos.y + y); };
    ImDrawList* draw = ImGui::GetWindowDrawList();

    if (playlist == nullptr) {
        draw->AddText(GetFonts().xl, 38.0f, abs(34.0f, 34.0f), Colors::Text3, "还没有选中的歌单");
        draw->AddText(GetFonts().small, 15.0f, abs(34.0f, 80.0f), Colors::Text3,
                      "左侧挑一个歌单；数据来自 Java 版共用的 playlists.json。");
        return;
    }

    const float coverX = Dimens::ContentPaddingX;
    const float coverY = 30.0f;
    CoverImage(playlist->title, abs(coverX, coverY), Dimens::CoverBig, Dimens::RadiusCard,
               playlist->coverUrl, playlist->coverPath);

    const float infoX = coverX + Dimens::CoverBig + Dimens::GapLg;
    const float infoWidth = contentWidth - infoX - Dimens::ContentPaddingX;
    const float coverBottom = coverY + Dimens::CoverBig;

    // 来源标签
    TagChip(sourceLabel(playlist->sourceType), abs(infoX, coverY));
    // 标题
    TextEllipsis(playlist->title, infoWidth - 40.0f, GetFonts().xl, Colors::Text,
                 abs(infoX, coverY + 32.0f));
    // 数量 / 创建日期
    const std::string created = formatDate(playlist->createdAt);
    std::string meta = std::to_string(store.songCount(playlist->id)) + " 首";
    if (!created.empty()) meta += " · " + created + " 创建";
    meta += " · " + sourceLabel(playlist->sourceType);
    draw->AddText(GetFonts().small, 15.0f, abs(infoX, coverY + 78.0f), Colors::Text2, meta.c_str());
    // 标签行
    TagChip("手动新建", abs(infoX, coverY + 104.0f));
    TagChip("B站音源", abs(infoX + 74.0f, coverY + 104.0f));

    // 操作按钮（底对齐到封面底部）
    const float buttonY = coverBottom - 34.0f;
    // 按钮按实际宽度顺排，避免写死坐标后加按钮就挤在一起
    float buttonX = infoX;
    ImGui::SetCursorPos(ImVec2(buttonX, buttonY));
    if (PrimaryButton("play_all", "播放全部", Icons::PlayArrow)) actions->playAll = true;
    buttonX += ImGui::GetItemRectSize().x + 12.0f;
    ImGui::SetCursorPos(ImVec2(buttonX, buttonY));
    if (GhostButton("shuffle_play", "随机播放", Icons::Shuffle)) actions->shufflePlay = true;
    buttonX += ImGui::GetItemRectSize().x + 8.0f;
    ImGui::SetCursorPos(ImVec2(buttonX, buttonY));
    if (GhostButton("select_mode", "多选")) actions->toggleSelectMode = true;
    buttonX += ImGui::GetItemRectSize().x + 4.0f;
    const bool filtering = searchText != nullptr && searchText[0] != '\0';
    const size_t totalSongs = store.songCount(playlist->id);
    // 歌单内搜索：右对齐在按钮行末尾。窗口变窄时按剩余空间收缩，
    // 再窄（< 160px）就干脆不画，避免压住「多选 / 更多」按钮（缩放适配问题）。
    float searchWidth = 0.0f;
    if (searchText != nullptr && searchCapacity > 0) {
        const float room = infoX + infoWidth - (buttonX + 34.0f + 12.0f);
        const std::string countText =
            filtering ? "匹配 " + std::to_string(songs.size()) + " / " +
                            std::to_string(totalSongs) + " 首"
                      : std::string();
        const float countWidth = filtering ? MeasureText(GetFonts().small, 15.0f, countText) : 0.0f;
        const float clearButtonWidth =
            filtering ? MeasureText(GetFonts().body, 18.0f, "清空") + 26.0f : 0.0f;
        const float extras = filtering ? countWidth + 12.0f + clearButtonWidth + 8.0f : 0.0f;
        searchWidth = std::min(240.0f, room - 8.0f - extras);
        // 未搜索时沿用 <160 就隐藏的自适应；已搜索必须保留输入框，
        // 否则窄窗口里刚打完字搜索框消失、连「清空」都点不到。
        if (searchWidth < (filtering ? 60.0f : 160.0f)) {
            searchWidth = 0.0f;
        } else {
            const float searchX = infoX + infoWidth - searchWidth;
            if (searchFocusRequested != nullptr && *searchFocusRequested) {
                ImGui::SetKeyboardFocusHere();
                *searchFocusRequested = false;
            }
            ImGui::SetCursorPos(ImVec2(searchX, buttonY + 1.0f));
            ImGui::PushStyleColor(ImGuiCol_FrameBg, Colors::TagBg);
            ImGui::PushStyleColor(ImGuiCol_TextDisabled, IM_COL32(232, 226, 220, 190));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 7.0f));
            ImGui::SetNextItemWidth(searchWidth);
            ImGui::InputTextWithHint("##playlist_search", "搜索歌曲 / UP 主（Ctrl+F）", searchText,
                                     (size_t)searchCapacity);
            ImGui::PopStyleVar();
            ImGui::PopStyleColor();
            ImGui::PopStyleColor();
            if (filtering) {
                // 结果计数 + 一键清空，紧贴在搜索框左边。
                const float clearX = searchX - 8.0f - clearButtonWidth;
                const float countX = clearX - 12.0f - countWidth;
                draw->AddText(GetFonts().small, 15.0f, abs(countX, buttonY + 10.0f), Colors::Text3,
                              countText.c_str());
                ImGui::SetCursorPos(ImVec2(clearX, buttonY + 3.0f));
                if (GhostButton("search_clear", "清空", 0, 28.0f)) searchText[0] = '\0';
            }
        }
    }
    // 「更多」放完后若还留出搜索空间，搜索框右对齐在末尾；否则搜索已在上方隐藏
    ImGui::SetCursorPos(ImVec2(buttonX, buttonY));
    if (IconButton("page_more", Icons::MoreHoriz, 34.0f, 20.0f, Colors::Text2, false, true,
                   "更多操作")) {
        ImGui::OpenPopup("page_menu");
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 10.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 12.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(14.0f, 8.0f));
    if (ImGui::BeginPopup("page_menu")) {
        if (ImGui::Selectable("撤销上一步（Ctrl+Z）")) actions->undoLast = true;
        ImGui::Separator();
        if (ImGui::Selectable("重命名歌单")) actions->requestRename = true;
        if (ImGui::Selectable("从歌单视频选封面")) actions->pickCoverFromSong = true;
        if (ImGui::Selectable("从本地图片选封面")) actions->pickCoverFromFile = true;
        if (ImGui::Selectable("扫描本地音乐文件夹")) actions->scanLocalMusic = true;
        if (ImGui::Selectable("分享歌单")) actions->sharePlaylist = true;
        ImGui::Separator();
        if (ImGui::Selectable("删除歌单")) actions->requestDelete = true;
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(3);

    // ---------------- 多选工具条 ----------------
    const float rowX = Dimens::ContentPaddingX - 12.0f;
    const float rowWidth = contentWidth - rowX * 2.0f;
    const float artistX = rowX + rowWidth - 66.0f - 210.0f;
    float tableTop = coverBottom + 30.0f;
    if (selectMode) {
        const float toolbarY = coverBottom + 12.0f;
        const int selectedCount = (int)selectedSongIds.size();
        const std::string selectedText = "已选 " + std::to_string(selectedCount) + " 首";
        draw->AddText(GetFonts().body, 18.0f, abs(rowX, toolbarY + 6.0f), Colors::Text2,
                      selectedText.c_str());
        ImGui::SetCursorPos(ImVec2(rowX + 120.0f, toolbarY));
        if (GhostButton("sel_all", "全选", 0, 30.0f)) actions->selectAll = true;
        ImGui::SetCursorPos(ImVec2(rowX + 200.0f, toolbarY));
        if (GhostButton("sel_none", "清空", 0, 30.0f)) actions->clearSelection = true;
        ImGui::SetCursorPos(ImVec2(rowX + 280.0f, toolbarY));
        if (GhostButton("sel_copy", "复制到…", 0, 30.0f)) actions->copySelected = true;
        ImGui::SetCursorPos(ImVec2(rowX + 390.0f, toolbarY));
        if (GhostButton("sel_move", "移动到…", 0, 30.0f)) actions->moveSelected = true;
        ImGui::SetCursorPos(ImVec2(rowX + 500.0f, toolbarY));
        if (GhostButton("sel_delete", "删除", 0, 30.0f)) actions->deleteSelected = true;
        ImGui::SetCursorPos(ImVec2(rowX + 600.0f, toolbarY));
        if (GhostButton("sel_done", "完成", 0, 30.0f)) actions->toggleSelectMode = true;
        tableTop = coverBottom + 54.0f;
    }

    // ---------------- 曲目表 ----------------
    draw->AddText(GetFonts().small, 15.0f, abs(rowX + 48.0f - 8.0f, tableTop + 9.0f), Colors::Text3,
                  selectMode ? "选择" : "#");
    draw->AddText(GetFonts().small, 15.0f, abs(rowX + 48.0f + 24.0f, tableTop + 9.0f), Colors::Text3, "音乐标题");
    // artistX 与行内 TextEllipsis 用的屏幕 x 相同；再走 abs() 会多偏一个 windowPos.x（240px）。
    draw->AddText(GetFonts().small, 15.0f, ImVec2(artistX, windowPos.y + tableTop + 9.0f),
                  Colors::Text3, "UP主");
    const float durationHeaderWidth = MeasureText(GetFonts().small, 15.0f, "时长");
    // 表头与数值同样右对齐到 rowWidth - 30（子窗口 padding 为 0，行的 pos.x 就是 rowX）
    draw->AddText(GetFonts().small, 15.0f,
                  abs(rowX + rowWidth - 30.0f - durationHeaderWidth, tableTop + 9.0f), Colors::Text3,
                  "时长");
    DividerLine(rowX, rowX + rowWidth, tableTop + Dimens::TableHeaderHeight);

    const float rowsTop = tableTop + Dimens::TableHeaderHeight + 1.0f;
    ImGui::SetCursorPos(ImVec2(rowX, rowsTop));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::BeginChild("##song_rows", ImVec2(rowWidth, contentHeight - rowsTop - 8.0f), ImGuiChildFlags_None);

    // 拖动排序 / 框选多选的状态（按歌单隔离，切歌单自动复位）
    static long long dragScopePlaylistId = -1;
    static long long dragSongId = -1;
    static bool dragSongActive = false;
    static float dragGrabOffsetY = 0.0f;
    static bool bandArmed = false;
    static bool bandActive = false;
    static ImVec2 bandStart(0.0f, 0.0f);
    static long long bandPressSongId = -1;  // 多选：按下/松手之间记住的曲目
    if (dragScopePlaylistId != playlist->id) {
        dragScopePlaylistId = playlist->id;
        dragSongId = -1;
        dragSongActive = false;
        dragGrabOffsetY = 0.0f;
        bandArmed = false;
        bandActive = false;
        bandPressSongId = -1;
    }

    struct RowHit {
        long long id = 0;
        ImVec2 min;
        ImVec2 max;
    };
    std::vector<RowHit> rowHits;
    rowHits.reserve(songs.size());
    static ImVec2 songMenuPos(0.0f, 0.0f);  // 右键菜单弹出位置

    // 行内容必须画在这个子窗口自己的 draw list 上：用外层窗口的 draw list 画，滚出视区的行不会被
    // 子窗口裁剪，会漏到表头 / 封面上（表现为「时长」列一串时间飘在表头上面）。
    ImDrawList* rowDraw = ImGui::GetWindowDrawList();
    if (songs.empty()) {
        ImGui::SetCursorPos(ImVec2(20.0f, 30.0f));
        TextBodySm(filtering ? "没有找到匹配的曲目。换个关键词，或点上方「清空」。"
                             : "这个歌单还没有曲目。");
    }
    for (size_t i = 0; i < songs.size(); ++i) {
        const StoredSong& song = *songs[i];
        ImGui::PushID((int)song.id);
        ImGui::InvisibleButton("##song", ImVec2(rowWidth, Dimens::RowHeight));
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const ImVec2 pos = ImGui::GetItemRectMin();
        const bool isPlaying = song.id == playingSongId;
        if (isPlaying) {
            rowDraw->AddRectFilled(pos, ImVec2(pos.x + rowWidth, pos.y + Dimens::RowHeight),
                                   Colors::BrandSoft, Dimens::RadiusRow);
        } else if (hovered) {
            rowDraw->AddRectFilled(pos, ImVec2(pos.x + rowWidth, pos.y + Dimens::RowHeight),
                                   Colors::Hover, Dimens::RadiusRow);
        }
        // 多选模式：选中整行加主题色底（不再只有小复选框一个信号）。
        if (selectMode && selectedSongIds.count(song.id) != 0) {
            rowDraw->AddRectFilled(pos, ImVec2(pos.x + rowWidth, pos.y + Dimens::RowHeight),
                                   Colors::BrandSoft, Dimens::RadiusRow);
        }
        // 多选模式：勾选框；普通模式：序号 / 播放中图标
        if (selectMode) {
            const bool checked = selectedSongIds.count(song.id) != 0;
            const ImVec2 box(pos.x + 22.0f, pos.y + (Dimens::RowHeight - 18.0f) * 0.5f);
            rowDraw->AddRectFilled(box, ImVec2(box.x + 18.0f, box.y + 18.0f),
                                   checked ? Colors::Brand : Colors::TagBg, 4.0f);
            rowDraw->AddRect(ImVec2(box.x + 0.5f, box.y + 0.5f),
                             ImVec2(box.x + 17.5f, box.y + 17.5f),
                             checked ? Colors::Brand : Colors::Text3, 4.0f);
            if (checked) {
                const ImU32 white = Colors::White;
                rowDraw->AddLine(ImVec2(box.x + 4.0f, box.y + 9.0f), ImVec2(box.x + 8.0f, box.y + 13.0f),
                                 white, 2.0f);
                rowDraw->AddLine(ImVec2(box.x + 8.0f, box.y + 13.0f), ImVec2(box.x + 14.0f, box.y + 5.0f),
                                 white, 2.0f);
            }
        } else if (isPlaying) {
            const std::string note = Icons::Utf8(Icons::GraphicEq);
            rowDraw->AddText(GetFonts().small, 15.0f, ImVec2(pos.x + 26.0f, pos.y + 14.0f),
                             Colors::Brand, note.c_str());
        } else {
            char index[16];
            std::snprintf(index, sizeof(index), "%d", (int)(i + 1));
            const float indexWidth = MeasureText(GetFonts().small, 15.0f, index);
            rowDraw->AddText(GetFonts().small, 15.0f, ImVec2(pos.x + 48.0f - indexWidth, pos.y + 15.0f),
                             Colors::Text3, index);
        }
        // 标题
        TextEllipsis(song.title, artistX - (pos.x + 48.0f + 24.0f) - 16.0f, GetFonts().body,
                     isPlaying ? Colors::Brand : Colors::Text, ImVec2(pos.x + 48.0f + 24.0f, pos.y + 11.0f));
        // UP主
        TextEllipsis(song.artist, 230.0f, GetFonts().small, Colors::Text2, ImVec2(artistX, pos.y + 12.0f));
        // 时长
        const std::string duration = formatDuration(song.durationMs);
        const float durationWidth = MeasureText(GetFonts().small, 15.0f, duration);
        rowDraw->AddText(GetFonts().small, 15.0f,
                         ImVec2(pos.x + rowWidth - 30.0f - durationWidth, pos.y + 15.0f), Colors::Text3,
                         duration.c_str());
        rowHits.push_back({song.id, pos, ImVec2(pos.x + rowWidth, pos.y + Dimens::RowHeight)});
        // 普通模式：按住某一行上下拖动 = 调整歌单内顺序
        if (!selectMode && ImGui::IsItemActive() &&
            ImGui::IsMouseDragging(ImGuiMouseButton_Left, 6.0f)) {
            if (!dragSongActive) {
                // 记住按下时在行内的位置，浮卡才能跟手不跳。
                dragGrabOffsetY = ImGui::GetIO().MousePos.y - pos.y;
            }
            dragSongActive = true;
            dragSongId = song.id;
        }
        // 不用拖动的替代路径：悬停某行时 Alt+↑/↓ 上移/下移一位。
        if (hovered && !selectMode && !dragSongActive && ImGui::GetIO().KeyAlt) {
            if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true) && i > 0) {
                actions->nudgeSong = true;
                actions->nudgeSongId = song.id;
                actions->nudgeSongDelta = -1;
            } else if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true) && i + 1 < songs.size()) {
                actions->nudgeSong = true;
                actions->nudgeSongId = song.id;
                actions->nudgeSongDelta = 1;
            }
        }
        if (selectMode) {
            // 按下时只记录，松手时再决定：没拖动 = 切换选中，拖动了 = 框选。
            // （旧实现用每帧重置的局部变量在松手帧判断，导致单点永远选不中。）
            if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) bandPressSongId = song.id;
        } else if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !dragSongActive) {
            actions->playSongId = song.id;
        }
        // 右键：单曲小菜单（播放 / 多选 / 从歌单删除）
        if (!selectMode && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
            songMenuPos = ImGui::GetIO().MousePos;
            ImGui::OpenPopup("song_menu");
        }
        ImGui::SetNextWindowPos(songMenuPos, ImGuiCond_Appearing);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 7.0f));
        if (ImGui::BeginPopup("song_menu")) {
            if (ImGui::Selectable("播放")) actions->playSongId = song.id;
            if (ImGui::Selectable("上移一位（Alt+↑）", false,
                                  i > 0 ? ImGuiSelectableFlags_None : ImGuiSelectableFlags_Disabled)) {
                actions->nudgeSong = true;
                actions->nudgeSongId = song.id;
                actions->nudgeSongDelta = -1;
            }
            if (ImGui::Selectable("下移一位（Alt+↓）", false,
                                  i + 1 < songs.size() ? ImGuiSelectableFlags_None
                                                       : ImGuiSelectableFlags_Disabled)) {
                actions->nudgeSong = true;
                actions->nudgeSongId = song.id;
                actions->nudgeSongDelta = 1;
            }
            ImGui::Separator();
            if (ImGui::Selectable(selectMode ? "取消多选" : "多选")) {
                if (!selectMode) actions->toggleSelectMode = true;
                actions->toggleSong = true;
                actions->toggleSongId = song.id;
            }
            ImGui::Separator();
            if (ImGui::Selectable("从歌单删除")) {
                actions->requestRemoveSong = true;
                actions->removeSongId = song.id;
            }
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar(2);
        ImGui::PopID();
    }

    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool mouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
    const bool mouseReleased = ImGui::IsMouseReleased(ImGuiMouseButton_Left);

    // 拖动/框选靠近上下边缘自动滚动：56px 热区，越靠边越快，按帧时间计速。
    auto autoScrollNearEdge = [&]() {
        const float winTop = ImGui::GetWindowPos().y;
        const float winBottom = winTop + ImGui::GetWindowSize().y;
        const float delta = DragScroll::ScrollDelta(mouse.y, winTop, winBottom,
                                                     ImGui::GetIO().DeltaTime);
        if (delta == 0.0f) return;
        const float next = std::clamp(ImGui::GetScrollY() + delta, 0.0f, ImGui::GetScrollMaxY());
        ImGui::SetScrollY(next);
    };

    // ---------- 普通模式：拖动排序，落点画一条红线 ----------
    int dragTargetIndex = -1;
    if (dragSongActive) {
        autoScrollNearEdge();
        int draggedIndex = -1;
        for (size_t i = 0; i < songs.size(); ++i) {
            if (songs[i]->id == dragSongId) {
                draggedIndex = (int)i;
                break;
            }
        }
        // 目标 = 「插入到第几行之前」，默认追加到末尾（rowHits.size()）
        dragTargetIndex = (int)rowHits.size();
        for (size_t i = 0; i < rowHits.size(); ++i) {
            if (mouse.y < (rowHits[i].min.y + rowHits[i].max.y) * 0.5f) {
                dragTargetIndex = (int)i;
                break;
            }
        }
        if (dragTargetIndex < 0) dragTargetIndex = 0;
        float lineY = rowHits.empty() ? rowsTop : rowHits.back().max.y;
        if (dragTargetIndex < (int)rowHits.size()) lineY = rowHits[(size_t)dragTargetIndex].min.y;
        const float lineX0 = rowHits.empty() ? rowX : rowHits[0].min.x;
        const float lineX1 = rowHits.empty() ? rowX + rowWidth : rowHits[0].max.x;
        rowDraw->AddLine(ImVec2(lineX0, lineY), ImVec2(lineX1, lineY), Colors::Brand, 2.0f);
        // 原位置画成空槽，被拖起的行用浮卡跟手，落点仍用上面那条插入线。
        for (const RowHit& hit : rowHits) {
            if (hit.id != dragSongId) continue;
            rowDraw->AddRectFilled(hit.min, hit.max, Colors::Bg, Dimens::RadiusRow);
            rowDraw->AddRect(hit.min, hit.max, Colors::Divider, Dimens::RadiusRow, 0, 1.0f);
            break;
        }
        const StoredSong* dragged = draggedIndex >= 0 ? songs[(size_t)draggedIndex] : nullptr;
        if (dragged != nullptr) {
            const float ghostY = mouse.y - dragGrabOffsetY;
            // 这个 drawlist 用屏幕坐标：rowX 是 content 窗口的局部 x，必须加 windowPos.x；
            // ghostY 来自 io.MousePos.y，本来就是屏幕 y，不能再加 windowPos.y。
            // 之前 x 少加 240px，浮卡左移被 child clip 切掉序号和标题。
            const ImVec2 ghostMin(windowPos.x + rowX, ghostY);
            const ImVec2 ghostMax(ghostMin.x + rowWidth, ghostMin.y + Dimens::RowHeight);
            rowDraw->AddRectFilled(ImVec2(ghostMin.x, ghostMin.y + 4.0f),
                                   ImVec2(ghostMax.x, ghostMax.y + 4.0f),
                                   IM_COL32(0, 0, 0, 90), Dimens::RadiusRow);
            rowDraw->AddRectFilled(ghostMin, ghostMax, Colors::Active, Dimens::RadiusRow);
            rowDraw->AddRect(ghostMin, ghostMax, Colors::Brand, Dimens::RadiusRow, 0, 1.5f);
            char number[16];
            std::snprintf(number, sizeof(number), "%d", (int)(draggedIndex + 1));
            const float numberWidth = MeasureText(GetFonts().small, 15.0f, number);
            rowDraw->AddText(GetFonts().small, 15.0f,
                             ImVec2(ghostMin.x + 48.0f - numberWidth, ghostY + 15.0f), Colors::Text3,
                             number);
            TextEllipsis(dragged->title, artistX - (ghostMin.x + 48.0f + 24.0f) - 16.0f,
                         GetFonts().body, Colors::Text,
                         ImVec2(ghostMin.x + 48.0f + 24.0f, ghostY + 11.0f));
            TextEllipsis(dragged->artist, 230.0f, GetFonts().small, Colors::Text2,
                         ImVec2(artistX, ghostY + 12.0f));
            const std::string duration = formatDuration(dragged->durationMs);
            const float durationWidth = MeasureText(GetFonts().small, 15.0f, duration);
            rowDraw->AddText(GetFonts().small, 15.0f,
                             ImVec2(ghostMin.x + rowWidth - 30.0f - durationWidth, ghostY + 15.0f),
                             Colors::Text2, duration.c_str());
        }
        if (draggedIndex >= 0) {
            // 用插入位算松手后的最终位置（0 基）。原位 / 原位后面都是原位。
            const int destination = DragScroll::DestinationIndex(draggedIndex, dragTargetIndex);
            const char* same = destination == draggedIndex ? "（原位）" : "";
            if (filtering) {
                ImGui::SetTooltip("目标位置：搜索结果第 %d 位%s\n原位置：第 %d 位", destination + 1, same,
                                  draggedIndex + 1);
            } else {
                ImGui::SetTooltip("目标位置：第 %d 位%s\n原位置：第 %d 位", destination + 1, same,
                                  draggedIndex + 1);
            }
        }
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (mouseReleased) {
            actions->reorderSong = true;
            actions->reorderSongId = dragSongId;
            actions->reorderSongIndex = dragTargetIndex;
            dragSongActive = false;
            dragSongId = -1;
        }
    }

    // ---------- 多选模式：按住拖动框选（类似资源管理器） ----------
    if (selectMode) {
        // 用子窗口客户区矩形判断起手位置，不依赖 IsWindowHovered（行按钮被激活时会误判）
        const ImVec2 listPos = ImGui::GetWindowPos();
        const ImVec2 listSize = ImGui::GetWindowSize();
        const bool overList = mouse.x >= listPos.x && mouse.x <= listPos.x + listSize.x &&
                              mouse.y >= listPos.y && mouse.y <= listPos.y + listSize.y;
        if (overList && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            bandStart = mouse;
            bandArmed = true;
            bandActive = false;
        }
        if (bandArmed && mouseDown) {
            if (!bandActive && (std::fabs(mouse.x - bandStart.x) > 4.0f ||
                                std::fabs(mouse.y - bandStart.y) > 4.0f)) {
                bandActive = true;
            }
            if (bandActive) {
                const ImVec2 bandMin(std::min(bandStart.x, mouse.x), std::min(bandStart.y, mouse.y));
                const ImVec2 bandMax(std::max(bandStart.x, mouse.x), std::max(bandStart.y, mouse.y));
                rowDraw->AddRectFilled(bandMin, bandMax, IM_COL32(0xEC, 0x41, 0x41, 0x30), 2.0f);
                rowDraw->AddRect(bandMin, bandMax, IM_COL32(0xEC, 0x41, 0x41, 0xCC), 2.0f);
                autoScrollNearEdge();
            }
        }
        if (bandArmed && mouseReleased) {
            if (bandActive) {
                const ImVec2 bandMin(std::min(bandStart.x, mouse.x), std::min(bandStart.y, mouse.y));
                const ImVec2 bandMax(std::max(bandStart.x, mouse.x), std::max(bandStart.y, mouse.y));
                std::vector<long long> hits;
                for (const RowHit& hit : rowHits) {
                    if (hit.max.x >= bandMin.x && hit.min.x <= bandMax.x && hit.max.y >= bandMin.y &&
                        hit.min.y <= bandMax.y) {
                        hits.push_back(hit.id);
                    }
                }
                actions->setSelection = true;
                actions->selectionIds = std::move(hits);
            } else if (bandPressSongId >= 0) {
                // 没拖动 = 单击：松手时切换选中
                actions->toggleSong = true;
                actions->toggleSongId = bandPressSongId;
            }
            bandArmed = false;
            bandActive = false;
            bandPressSongId = -1;
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleColor();

    if (statusText != nullptr && statusText[0] != '\0') {
        const ImU32 color = statusIsError ? Colors::Brand : Colors::Text3;
        TextEllipsis(statusText, contentWidth - 80.0f, GetFonts().small, color,
                     abs(Dimens::ContentPaddingX, contentHeight - 26.0f));
    }
}

}  // namespace Ui
