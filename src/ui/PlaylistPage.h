#pragma once

#include <cstdint>
#include <set>
#include <vector>

#include "data/LibraryStore.h"

namespace Ui {

// 「歌单页」：大封面 + 歌单信息 + 操作按钮 + 曲目表（对应 Java 版 PlaylistPage.kt）。
// M1.5 阶段只实现视觉/交互骨架：播放全部对本地曲目生效，重命名/删除等菜单项等 M3。
struct PlaylistPageActions {
    bool playAll = false;
    bool shufflePlay = false;  // 随机播放：模式切随机 + 首曲也从歌单里随机挑
    bool sharePlaylist = false;  // 分享歌单：生成 bm://pl/v1/… 链接
    bool selectMode = false;
    bool openMenu = false;
    bool requestRename = false;
    bool requestDelete = false;
    bool pickCoverFromSong = false;
    bool pickCoverFromFile = false;
    bool scanLocalMusic = false;
    bool requestCacheSettings = false;

    // 多选
    bool toggleSelectMode = false;
    bool toggleSong = false;
    long long toggleSongId = -1;
    bool selectAll = false;
    bool clearSelection = false;
    bool copySelected = false;
    bool moveSelected = false;
    bool deleteSelected = false;
    // 单曲右键菜单：从歌单删除（App 弹确认框）
    bool requestRemoveSong = false;
    long long removeSongId = -1;
    // 拖动排序：把歌单内第 reorderSongId 首拖到 reorderSongIndex（0 基）
    bool reorderSong = false;
    long long reorderSongId = -1;
    int reorderSongIndex = -1;
    // 不用拖动的替代路径：菜单项或 Alt+↑/↓ 把该曲目上移/下移一位
    bool nudgeSong = false;
    long long nudgeSongId = -1;
    int nudgeSongDelta = 0;
    // 「更多」菜单里的撤销上一步（由 App 调 undoLastOperation）
    bool undoLast = false;
    // 框选：一次性设置选中集合（空集合 = 清空）
    bool setSelection = false;
    std::vector<long long> selectionIds;
    long long playSongId = -1;
    bool showMenuAboutEdit = false;
};

void DrawPlaylistPage(const LibraryStore& store, const StoredPlaylist* playlist,
                      const std::vector<const StoredSong*>& songs, long long playingSongId,
                      bool selectMode, const std::set<long long>& selectedSongIds,
                      float contentWidth, float contentHeight, PlaylistPageActions* actions,
                      const char* statusText, bool statusIsError, char* searchText,
                      int searchCapacity, bool* searchFocusRequested = nullptr);

}  // namespace Ui
