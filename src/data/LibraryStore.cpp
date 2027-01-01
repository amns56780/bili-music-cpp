#include "data/LibraryStore.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <set>

#include <nlohmann/json.hpp>

#include "util/AppLog.h"

namespace {

using nlohmann::json;

std::string wideToUtf8(const std::wstring& text) {
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out((size_t)size, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), size, nullptr, nullptr);
    return out;
}

void appendError(std::string* error, const std::string& text) {
    if (error != nullptr) *error += (error->empty() ? "" : "\n") + text;
}

std::string readString(const json& node, const char* key) {
    const auto it = node.find(key);
    return it != node.end() && it->is_string() ? it->get<std::string>() : std::string();
}

int64_t readInt64(const json& node, const char* key) {
    const auto it = node.find(key);
    if (it == node.end() || it->is_null()) return 0;
    if (it->is_number_integer()) return it->get<int64_t>();
    if (it->is_number_unsigned()) return (int64_t)it->get<uint64_t>();
    return 0;
}

json nullable(const std::string& value) { return value.empty() ? json(nullptr) : json(value); }

std::string trim(const std::string& text) {
    const size_t begin = text.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    const size_t end = text.find_last_not_of(" \t\r\n");
    return text.substr(begin, end - begin + 1);
}

std::string trimEnd(const std::string& text) {
    const size_t end = text.find_last_not_of(" \t\r\n");
    return end == std::string::npos ? std::string() : text.substr(0, end + 1);
}

bool allDigits(const std::string& text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

std::string stripSuffix(const std::string& title) {
    const std::string trimmed = trim(title);
    if (trimmed.empty()) return {};
    const size_t closePos = trimmed.size() - 1;
    if (trimmed[closePos] != ')' && trimmed[closePos] != '\xEF') return {};
    size_t closeLen = 1;
    if (trimmed.size() >= 3 && trimmed.compare(trimmed.size() - 3, 3, "\xEF\xBC\x89") == 0) closeLen = 3;
    else if (trimmed[closePos] != ')') return {};
    const size_t contentEnd = trimmed.size() - closeLen;
    size_t openPos = std::string::npos, openLen = 1;
    for (size_t i = contentEnd; i > 0; --i) {
        if (i >= 3 && trimmed.compare(i - 3, 3, "\xEF\xBC\x88") == 0) { openPos = i - 3; openLen = 3; break; }
        if (trimmed[i - 1] == '(') { openPos = i - 1; break; }
    }
    if (openPos == std::string::npos) return {};
    if (!allDigits(trimmed.substr(openPos + openLen, contentEnd - (openPos + openLen)))) return {};
    const std::string root = trimEnd(trimmed.substr(0, openPos));
    return root.empty() ? std::string() : root;
}

int64_t nowEpochMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

template <class T>
T* findById(std::vector<T>& items, int64_t id) {
    for (T& item : items) if (item.id == id) return &item;
    return nullptr;
}

template <class T, class F>
size_t eraseIf(std::vector<T>& items, F pred) {
    const size_t before = items.size();
    items.erase(std::remove_if(items.begin(), items.end(), pred), items.end());
    return before - items.size();
}

int dropTarget(int from, int newIndex, int size) {
    int target = std::clamp(newIndex, 0, size);
    if (from < target) --target;
    return std::clamp(target, 0, size - 1);
}

}  // namespace

std::wstring LibraryStore::dataDir() {
    wchar_t buffer[32768] = {};
    const DWORD len = GetEnvironmentVariableW(L"USERPROFILE", buffer, 32768);
    return len == 0 ? L".bilimusic" : std::wstring(buffer, len) + L"\\.bilimusic";
}

std::wstring LibraryStore::playlistsFile() { return dataDir() + L"\\playlists.json"; }

bool LibraryStore::load(std::string* error) {
    playlists_.clear();
    songs_.clear();
    nextPlaylistId_ = nextSongId_ = 1;
    titleMigrationVersion_ = 0;
    loaded_ = false;

    std::FILE* file = _wfopen(playlistsFile().c_str(), L"rb");
    if (!file) {
        appendError(error, "没有找到歌单文件：" + wideToUtf8(playlistsFile()));
        return false;
    }
    std::string content;
    if (std::fseek(file, 0, SEEK_END) == 0) {
        const long size = std::ftell(file);
        if (size > 0) {
            content.resize((size_t)size);
            std::rewind(file);
            content.resize(std::fread(content.data(), 1, content.size(), file));
        }
    }
    std::fclose(file);

    json document;
    try {
        document = json::parse(content);
    } catch (const std::exception& exception) {
        appendError(error, std::string("playlists.json 解析失败：") + exception.what());
        return false;
    }
    if (document.contains("playlists") && document["playlists"].is_array()) {
        for (const auto& node : document["playlists"]) {
            StoredPlaylist p;
            p.id = readInt64(node, "id");
            p.createdAt = readInt64(node, "createdAt");
            p.title = readString(node, "title");
            p.sourceType = readString(node, "sourceType");
            p.sourceTitle = readString(node, "sourceTitle");
            p.coverUrl = readString(node, "coverUrl");
            p.coverPath = readString(node, "coverPath");
            playlists_.push_back(std::move(p));
        }
    }
    if (document.contains("songs") && document["songs"].is_array()) {
        for (const auto& node : document["songs"]) {
            StoredSong s;
            s.id = readInt64(node, "id");
            s.playlistId = readInt64(node, "playlistId");
            s.cid = readInt64(node, "cid");
            s.durationMs = readInt64(node, "durationMs");
            s.sortOrder = (int)readInt64(node, "sortOrder");
            s.bvid = readString(node, "bvid");
            s.title = readString(node, "title");
            s.artist = readString(node, "artist");
            s.coverUrl = readString(node, "coverUrl");
            s.localPath = readString(node, "localPath");
            songs_.push_back(std::move(s));
        }
    }
    nextPlaylistId_ = document.value("nextPlaylistId", (int64_t)1);
    nextSongId_ = document.value("nextSongId", (int64_t)1);
    titleMigrationVersion_ = (int)document.value("titleMigrationVersion", 0);
    if (nextPlaylistId_ <= 0) nextPlaylistId_ = 1;
    if (nextSongId_ <= 0) nextSongId_ = 1;
    std::sort(songs_.begin(), songs_.end(), [](const StoredSong& a, const StoredSong& b) {
        return a.playlistId != b.playlistId ? a.playlistId < b.playlistId : a.sortOrder < b.sortOrder;
    });
    loaded_ = true;
    return true;
}

bool LibraryStore::save(std::string* error) {
    json playlists = json::array(), songs = json::array();
    for (const auto& p : playlists_) {
        playlists.push_back({{"id", p.id}, {"title", p.title}, {"sourceType", p.sourceType.empty() ? "MANUAL" : p.sourceType},
                             {"createdAt", p.createdAt}, {"coverUrl", nullable(p.coverUrl)},
                             {"coverPath", nullable(p.coverPath)}, {"sourceTitle", nullable(p.sourceTitle)}});
    }
    for (const auto& s : songs_) {
        songs.push_back({{"id", s.id}, {"playlistId", s.playlistId}, {"bvid", s.bvid}, {"cid", s.cid}, {"title", s.title},
                         {"artist", s.artist}, {"coverUrl", nullable(s.coverUrl)}, {"durationMs", s.durationMs},
                         {"sortOrder", s.sortOrder}, {"localPath", nullable(s.localPath)}});
    }
    const json document{{"playlists", playlists}, {"songs", songs}, {"nextPlaylistId", nextPlaylistId_},
                        {"nextSongId", nextSongId_}, {"titleMigrationVersion", titleMigrationVersion_}};
    std::string content;
    try {
        content = document.dump(2);
    } catch (const std::exception& exception) {
        appendError(error, std::string("playlists.json 序列化失败：") + exception.what());
        return false;
    }
    CreateDirectoryW(dataDir().c_str(), nullptr);
    const std::wstring target = playlistsFile(), temporary = target + L".tmp";
    std::FILE* file = _wfopen(temporary.c_str(), L"wb");
    if (!file) return appendError(error, "无法写入临时文件：" + wideToUtf8(temporary)), false;
    const size_t written = std::fwrite(content.data(), 1, content.size(), file);
    std::fclose(file);
    if (written != content.size()) {
        appendError(error, "写入 playlists.json.tmp 不完整");
        _wremove(temporary.c_str());
        return false;
    }
    if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        _wremove(target.c_str());
        if (!MoveFileExW(temporary.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            appendError(error, "替换 playlists.json 失败");
            _wremove(temporary.c_str());
            return false;
        }
    }
    return true;
}

std::vector<const StoredSong*> LibraryStore::songsOf(int64_t playlistId) const {
    std::vector<const StoredSong*> result;
    for (const auto& song : songs_) if (song.playlistId == playlistId) result.push_back(&song);
    return result;
}

int LibraryStore::songCount(int64_t playlistId) const {
    int count = 0;
    for (const auto& song : songs_) if (song.playlistId == playlistId) ++count;
    return count;
}

std::string LibraryStore::normalizeTitle(const std::string& rawTitle) {
    const std::string trimmed = trim(rawTitle);
    if (trimmed.empty()) return {};
    const std::string root = stripSuffix(trimmed);
    if (root.empty()) return trimmed;
    const size_t digitEnd = trimmed.size() - (trimmed.size() >= 3 && trimmed.compare(trimmed.size() - 3, 3, "\xEF\xBC\x89") == 0 ? 3 : 1);
    size_t digitStart = digitEnd;
    while (digitStart > 0 && trimmed[digitStart - 1] >= '0' && trimmed[digitStart - 1] <= '9') --digitStart;
    return root + " (" + trimmed.substr(digitStart, digitEnd - digitStart) + ")";
}

std::string LibraryStore::stripTitleSuffix(const std::string& title) { return stripSuffix(title); }

std::string LibraryStore::uniqueTitle(const std::string& desired, const std::vector<std::string>& existingTitles) {
    std::vector<std::string> normalized;
    for (const std::string& title : existingTitles) {
        const std::string value = normalizeTitle(title);
        if (!value.empty()) normalized.push_back(value);
    }
    auto taken = [&](const std::string& title) { return std::find(normalized.begin(), normalized.end(), title) != normalized.end(); };
    std::string base = normalizeTitle(desired);
    if (base.empty()) base = "未命名歌单";
    if (!taken(base)) return base;
    std::string root = stripSuffix(base);
    if (root.empty()) root = base;
    int index = 2;
    while (taken(root + " (" + std::to_string(index) + ")")) ++index;
    return root + " (" + std::to_string(index) + ")";
}

const StoredPlaylist* LibraryStore::findByTitle(const std::string& title, int64_t exceptId) const {
    const std::string desired = normalizeTitle(title);
    if (desired.empty()) return nullptr;
    for (const auto& playlist : playlists_) {
        if ((exceptId < 0 || playlist.id != exceptId) && normalizeTitle(playlist.title) == desired) return &playlist;
    }
    return nullptr;
}

const StoredPlaylist* LibraryStore::findBySource(const std::string& sourceType, const std::string& title) const {
    const std::string desired = normalizeTitle(title);
    if (desired.empty()) return nullptr;
    for (const auto& playlist : playlists_) {
        if (playlist.sourceType == sourceType &&
            normalizeTitle(playlist.sourceTitle.empty() ? playlist.title : playlist.sourceTitle) == desired) return &playlist;
    }
    return nullptr;
}

std::vector<std::string> LibraryStore::titles() const {
    std::vector<std::string> result;
    for (const auto& playlist : playlists_) result.push_back(playlist.title);
    return result;
}

bool LibraryStore::findConflict(const std::string& desired, int64_t exceptId, PlaylistNameConflict* conflict) const {
    if (conflict == nullptr) return false;
    const std::string normalized = normalizeTitle(desired);
    if (normalized.empty()) return false;
    const StoredPlaylist* matched = findByTitle(normalized, exceptId);
    if (matched == nullptr) return false;
    conflict->desiredTitle = normalized;
    conflict->existingTitle = matched->title;
    conflict->existingSongCount = songCount(matched->id);
    conflict->suggestedTitle = uniqueTitle(normalized, titles());
    return true;
}

int64_t LibraryStore::createPlaylist(const std::string& title, const std::string& sourceType,
                                     const std::string& sourceTitle) {
    std::string normalized = normalizeTitle(title);
    if (normalized.empty()) normalized = "未命名歌单";
    StoredPlaylist playlist;
    playlist.id = nextPlaylistId_++;
    playlist.title = normalized;
    playlist.sourceType = sourceType.empty() ? "MANUAL" : sourceType;
    playlist.sourceTitle = normalizeTitle(sourceTitle);
    playlist.createdAt = nowEpochMs();
    playlists_.push_back(std::move(playlist));
    save(nullptr);
    return playlists_.back().id;
}

int64_t LibraryStore::createPlaylistOverwriting(const std::string& title, const std::string& sourceType,
                                                const std::string& sourceTitle) {
    deletePlaylistByTitle(title);
    return createPlaylist(title, sourceType, sourceTitle);
}

bool LibraryStore::renamePlaylist(int64_t id, const std::string& title) {
    const std::string normalized = normalizeTitle(title);
    if (normalized.empty()) return false;
    StoredPlaylist* playlist = findById(playlists_, id);
    if (playlist == nullptr) return false;
    playlist->title = normalized;
    save(nullptr);
    return true;
}

bool LibraryStore::deletePlaylist(int64_t id) {
    if (eraseIf(playlists_, [id](const StoredPlaylist& p) { return p.id == id; }) == 0) return false;
    eraseIf(songs_, [id](const StoredSong& s) { return s.playlistId == id; });
    save(nullptr);
    return true;
}

int LibraryStore::deletePlaylistByTitle(const std::string& title, int64_t exceptId) {
    const std::string desired = normalizeTitle(title);
    if (desired.empty()) return 0;
    std::vector<int64_t> ids;
    for (const auto& playlist : playlists_) {
        if ((exceptId < 0 || playlist.id != exceptId) && normalizeTitle(playlist.title) == desired)
            ids.push_back(playlist.id);
    }
    for (const int64_t id : ids) {
        eraseIf(playlists_, [id](const StoredPlaylist& p) { return p.id == id; });
        eraseIf(songs_, [id](const StoredSong& s) { return s.playlistId == id; });
    }
    if (!ids.empty()) save(nullptr);
    return (int)ids.size();
}

int LibraryStore::addSongs(int64_t playlistId, const std::vector<StoredSong>& incoming) {
    std::vector<std::pair<std::string, int64_t>> existingKeys;
    std::vector<std::string> existingLocalPaths;
    int maxOrder = -1;
    for (const auto& song : songs_) {
        if (song.playlistId != playlistId) continue;
        if (song.bvid.empty()) existingLocalPaths.push_back(song.localPath);
        else existingKeys.emplace_back(song.bvid, song.cid);
        maxOrder = std::max(maxOrder, song.sortOrder);
    }
    int order = maxOrder + 1, added = 0;
    for (const auto& song : incoming) {
        if (song.bvid.empty()) {
            if (song.localPath.empty() || std::find(existingLocalPaths.begin(), existingLocalPaths.end(), song.localPath) != existingLocalPaths.end()) continue;
            existingLocalPaths.push_back(song.localPath);
        } else {
            const std::pair<std::string, int64_t> key(song.bvid, song.cid);
            if (std::find(existingKeys.begin(), existingKeys.end(), key) != existingKeys.end()) continue;
            existingKeys.push_back(key);
        }
        StoredSong stored = song;
        stored.id = nextSongId_++;
        stored.playlistId = playlistId;
        stored.sortOrder = order++;
        songs_.push_back(std::move(stored));
        ++added;
    }
    if (added > 0) {
        std::sort(songs_.begin(), songs_.end(), [](const StoredSong& a, const StoredSong& b) {
            return a.playlistId != b.playlistId ? a.playlistId < b.playlistId : a.sortOrder < b.sortOrder;
        });
        save(nullptr);
    }
    return added;
}

int LibraryStore::removeSongs(const std::vector<int64_t>& songIds) {
    if (songIds.empty()) return 0;
    const std::set<int64_t> ids(songIds.begin(), songIds.end());
    const int removed = (int)eraseIf(songs_, [&ids](const StoredSong& s) { return ids.count(s.id) != 0; });
    if (removed > 0) save(nullptr);
    return removed;
}

int LibraryStore::copySongsTo(int64_t targetPlaylistId, const std::vector<int64_t>& songIds) {
    const std::set<int64_t> ids(songIds.begin(), songIds.end());
    std::vector<StoredSong> picked;
    for (const auto& song : songs_) {
        if (ids.count(song.id) == 0) continue;
        StoredSong copy = song;
        copy.id = copy.playlistId = copy.sortOrder = 0;
        picked.push_back(std::move(copy));
    }
    return picked.empty() ? 0 : addSongs(targetPlaylistId, picked);
}

int LibraryStore::moveSongsTo(int64_t targetPlaylistId, const std::vector<int64_t>& songIds) {
    const int added = copySongsTo(targetPlaylistId, songIds);
    removeSongs(songIds);
    return added;
}

bool LibraryStore::setSongLocalPath(int64_t songId, const std::string& localPath) {
    StoredSong* song = findById(songs_, songId);
    if (song == nullptr) return false;
    song->localPath = localPath;
    save(nullptr);
    return true;
}

LibraryStore::Snapshot LibraryStore::snapshot() const {
    return Snapshot{playlists_, songs_, nextPlaylistId_, nextSongId_};
}

bool LibraryStore::restore(const Snapshot& snap) {
    playlists_ = snap.playlists;
    songs_ = snap.songs;
    nextPlaylistId_ = snap.nextPlaylistId;
    nextSongId_ = snap.nextSongId;
    return save(nullptr);
}

bool LibraryStore::setSongCover(int64_t songId, const std::string& coverUrl) {
    StoredSong* song = findById(songs_, songId);
    if (song == nullptr) return false;
    if (song->coverUrl == coverUrl) return true;
    song->coverUrl = coverUrl;
    save(nullptr);
    return true;
}

int LibraryStore::setSongDurations(const std::vector<std::pair<int64_t, int64_t>>& updates) {
    int changed = 0;
    for (const auto& update : updates) {
        if (update.second <= 0) continue;
        StoredSong* song = findById(songs_, update.first);
        if (song == nullptr || song->localPath.empty() || song->durationMs == update.second) continue;
        song->durationMs = update.second;
        ++changed;
    }
    if (changed > 0) save(nullptr);
    return changed;
}

bool LibraryStore::setPlaylistCover(int64_t id, const std::string& coverUrl, const std::string& coverPath) {
    StoredPlaylist* playlist = findById(playlists_, id);
    if (playlist == nullptr) return false;
    playlist->coverUrl = coverUrl;
    playlist->coverPath = coverPath;
    save(nullptr);
    return true;
}

bool LibraryStore::moveSongWithinPlaylist(int64_t songId, int newIndex) {
    const StoredSong* found = nullptr;
    for (const auto& song : songs_) if (song.id == songId) { found = &song; break; }
    if (found == nullptr) return false;
    const int64_t playlistId = found->playlistId;
    std::vector<StoredSong*> ordered;
    for (auto& song : songs_) if (song.playlistId == playlistId) ordered.push_back(&song);
    std::sort(ordered.begin(), ordered.end(), [](const StoredSong* a, const StoredSong* b) { return a->sortOrder < b->sortOrder; });
    const auto it = std::find_if(ordered.begin(), ordered.end(), [songId](const StoredSong* s) { return s->id == songId; });
    if (it == ordered.end()) return false;
    const int from = (int)(it - ordered.begin());
    const int target = dropTarget(from, newIndex, (int)ordered.size());
    if (target == from) return false;
    StoredSong* moving = *it;
    ordered.erase(it);
    ordered.insert(ordered.begin() + target, moving);
    for (int i = 0; i < (int)ordered.size(); ++i) ordered[(size_t)i]->sortOrder = i;
    std::sort(songs_.begin(), songs_.end(), [](const StoredSong& a, const StoredSong& b) {
        return a.playlistId != b.playlistId ? a.playlistId < b.playlistId : a.sortOrder < b.sortOrder;
    });
    save(nullptr);
    return true;
}

bool LibraryStore::movePlaylist(int64_t playlistId, int newIndex) {
    const auto it = std::find_if(playlists_.begin(), playlists_.end(), [playlistId](const StoredPlaylist& p) { return p.id == playlistId; });
    if (it == playlists_.end()) return false;
    const int from = (int)(it - playlists_.begin());
    const int target = dropTarget(from, newIndex, (int)playlists_.size());
    if (target == from) return false;
    StoredPlaylist moving = *it;
    playlists_.erase(it);
    playlists_.insert(playlists_.begin() + target, moving);
    save(nullptr);
    return true;
}
