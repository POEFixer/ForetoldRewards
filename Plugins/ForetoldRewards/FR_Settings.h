// FR_Settings.h — what the plugin keeps under config/ and how: small text files a player may also edit
// by hand (pure: the Windows API only, no PluginSDK.h; test/test_settings.cpp).
//   excluded_maps.txt    MapNameList, one entry per line
//   excluded_biomes.txt  FR_Biomes.h
//   search.txt           the search box
//   prefs.txt            Prefs, "key number" per line
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <share.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <vector>

namespace FR {

inline std::string_view TrimText(std::string_view s) {
    const size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string_view::npos) return {};
    return s.substr(b, s.find_last_not_of(" \t\r\n") - b + 1);
}

// ---- the files ---------------------------------------------------------------------------------------
enum class ReadStatus { Ok, Missing, Unreadable };

// The whole file: CRLF read as LF, a UTF-8 byte order mark (Notepad) dropped. Missing = there is no
// such file; Unreadable = it is there and could not be read now (another program holds it, access
// denied, an I/O error), which is never a first start.
inline ReadStatus ReadTextFile(const std::filesystem::path& path, std::string& out) {
    out.clear();
    FILE* f = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);
    if (!f) {
        if (::GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) return ReadStatus::Unreadable;
        const DWORD err = ::GetLastError();
        return err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND ? ReadStatus::Missing : ReadStatus::Unreadable;
    }
    char buf[4096];
    size_t n = 0;
    while (out.size() <= (1u << 20) && (n = std::fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    const bool ok = std::ferror(f) == 0 && out.size() <= (1u << 20);   // no list is this large
    std::fclose(f);
    if (!ok) { out.clear(); return ReadStatus::Unreadable; }
    if (out.rfind("\xEF\xBB\xBF", 0) == 0) out.erase(0, 3);
    out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
    return ReadStatus::Ok;
}

// Replaces the whole file (LF written as CRLF): a crash or a full disk leaves the old one.
inline bool WriteTextFile(const std::filesystem::path& path, const std::string& text) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::filesystem::path tmp = path;
    tmp += L".tmp";
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"w") != 0 || !f) return false;
    const bool written = std::fwrite(text.data(), 1, text.size(), f) == text.size();
    const bool flushed = std::fflush(f) == 0;
    const bool closed = std::fclose(f) == 0;
    if (written && flushed && closed &&
        ::MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    ::DeleteFileW(tmp.c_str());
    return false;
}

// One of the files. A save writes only a change; what could not be written is kept for Flush; and a
// file that is there but could not be read is never replaced: it is moved aside first, or left alone.
class SettingsFile {
public:
    ReadStatus Load(const std::filesystem::path& path, std::string& text) {
        m_path = path;
        const ReadStatus st = ReadTextFile(path, text);
        m_held = st == ReadStatus::Unreadable;
        if (m_held) return st;
        m_known = st == ReadStatus::Ok;
        m_onDisk = text;
        m_unsaved = false;
        return st;
    }
    // There, but it could not be read: the plugin runs on something else than the file says.
    bool Held() const { return m_held; }
    // Something waits for Flush.
    bool Unsaved() const { return m_unsaved; }

    bool Save(std::string text) {
        m_unsaved = m_held || !m_known || text != m_onDisk;
        m_wanted = std::move(text);
        return Flush();
    }
    // True when nothing is left to write.
    bool Flush() {
        if (!m_unsaved) return true;
        if (m_held) {
            std::filesystem::path aside = m_path;
            aside += L".unreadable";
            if (!::MoveFileExW(m_path.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                const DWORD err = ::GetLastError();
                if (err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND) return false;   // gone meanwhile: nothing to keep
            }
            m_held = false;
        }
        if (!WriteTextFile(m_path, m_wanted)) return false;
        m_onDisk = m_wanted;
        m_known = true;
        m_unsaved = false;
        return true;
    }

private:
    std::filesystem::path m_path;
    std::string m_onDisk;     // the content last read or written, when m_known
    std::string m_wanted;     // the content to write, when m_unsaved
    bool m_known = false;
    bool m_held = false;
    bool m_unsaved = false;
};

// ---- excluded maps -----------------------------------------------------------------------------------
// Exact names, and parts of names written *part*.
struct MapNameList {
    std::unordered_set<std::string> exact;
    std::vector<std::string>        contains;

    bool Excludes(const std::string& name) const {
        if (name.empty()) return false;
        if (exact.count(name)) return true;
        for (const auto& part : contains) if (name.find(part) != std::string::npos) return true;
        return false;
    }
    // An entry as the file and the settings tab write it. False when it says nothing (blank, "**", or
    // a '#': the file could not hold it) or is there already.
    bool Add(std::string_view entry) {
        entry = TrimText(entry);
        if (entry.empty() || entry.front() == '#') return false;
        if (!IsPart(entry)) return exact.insert(std::string(entry)).second;
        const std::string part(entry.substr(1, entry.size() - 2));
        if (part.empty() || std::find(contains.begin(), contains.end(), part) != contains.end()) return false;
        contains.push_back(part);
        return true;
    }
    bool Remove(std::string_view entry) {
        if (!IsPart(entry)) return exact.erase(std::string(entry)) != 0;
        const auto it = std::find(contains.begin(), contains.end(), entry.substr(1, entry.size() - 2));
        if (it == contains.end()) return false;
        contains.erase(it);
        return true;
    }
    // Every entry as Add takes it: the names sorted, then the parts in the order they were added.
    std::vector<std::string> Entries() const {
        std::vector<std::string> out(exact.begin(), exact.end());
        std::sort(out.begin(), out.end());
        for (const auto& part : contains) out.push_back("*" + part + "*");
        return out;
    }

private:
    static bool IsPart(std::string_view e) { return e.size() >= 2 && e.front() == '*' && e.back() == '*'; }
};

inline MapNameList ParseMapNames(const std::string& text) {
    MapNameList list;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) list.Add(line);
    return list;
}
inline std::string FormatMapNames(const MapNameList& list) {
    std::string out = "# ForetoldRewards excluded maps. One entry per line. '#' starts a comment.\n"
                      "# Exact name (e.g. The Iron Citadel) or *substring* (e.g. *Hideout*).\n";
    for (const auto& e : list.Entries()) out += e + "\n";
    return out;
}

// ---- preferences -------------------------------------------------------------------------------------
struct Prefs {
    float alpha = 1.0f;        // the window's background opacity, 0.2..1
    bool  showWindow = true;
    bool  hoverMode = true;
    bool  liveSearch = true;
    int   currency = 0;        // values in 0 = Divine, 2 = Chaos
    int   throttleMs = 120;    // the update throttle, 16..500
    bool operator==(const Prefs&) const = default;
};

// `onto` with what the player changed: the settings in which `now` differs from `base`.
inline Prefs CarryChanges(const Prefs& base, const Prefs& now, Prefs onto) {
    const auto carry = [&](auto field) { if (now.*field != base.*field) onto.*field = now.*field; };
    carry(&Prefs::alpha);
    carry(&Prefs::showWindow);
    carry(&Prefs::hoverMode);
    carry(&Prefs::liveSearch);
    carry(&Prefs::currency);
    carry(&Prefs::throttleMs);
    return onto;
}

// "key number" per line. A key it does not know (another version's) and a damaged line are skipped,
// so an older and a newer build read each other's file; a value out of range is clamped.
inline Prefs ParsePrefs(const std::string& text) {
    Prefs p;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        std::istringstream fields(line);
        fields.imbue(std::locale::classic());
        std::string key;
        double v = 0.0;
        if (!(fields >> key >> v)) continue;
        if (key == "alpha") p.alpha = static_cast<float>(std::clamp(v, 0.20, 1.0));
        else if (key == "show_window") p.showWindow = v != 0.0;
        else if (key == "hover_mode") p.hoverMode = v != 0.0;
        else if (key == "live_search") p.liveSearch = v != 0.0;
        else if (key == "currency") { if (v == 0.0 || v == 2.0) p.currency = static_cast<int>(v); }
        else if (key == "throttle_ms") p.throttleMs = static_cast<int>(std::clamp(v, 16.0, 500.0));
    }
    return p;
}
inline std::string FormatPrefs(const Prefs& p) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "alpha " << p.alpha << "\nshow_window " << (p.showWindow ? 1 : 0) << "\nhover_mode " << (p.hoverMode ? 1 : 0)
        << "\nlive_search " << (p.liveSearch ? 1 : 0) << "\ncurrency " << p.currency << "\nthrottle_ms " << p.throttleMs << "\n";
    return out.str();
}

}  // namespace FR
