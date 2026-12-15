// Pure helpers for the wallcycle picker: no GTK, unit-testable.
// Mirrors semantics of the original Python picker / wallcycle.conf handling.
#pragma once

#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace pick {

inline int wrap_index(int index, int delta, int count) {
    if (count <= 0) return 0;
    int r = (index + delta) % count;
    return r < 0 ? r + count : r;
}

// Shortest signed step from `from` to `to` on a ring of `count` indices,
// in (-count/2, count/2].
inline int signed_delta(int from, int to, int count) {
    if (count <= 0) return 0;
    int d = wrap_index(to, -from, count);
    if (d > count / 2) d -= count;
    return d;
}

// Accumulates navigation presses relative to a base index so rapid presses
// during an animation are never dropped. `base_index` is the page a segment
// started from (or the page currently displayed when idle); `net_delta` is
// the user's desired offset from that base.
struct NavReducer {
    int count = 0;
    int base_index = 0;
    int net_delta = 0;

    int target_index() const { return wrap_index(base_index, net_delta, count); }
    void press(int delta) { net_delta += delta; }
    // A segment finished at its destination `idx`: re-base there and keep
    // only the residual delta to the (unchanged) desired target.
    void landed_at(int idx) {
        int desired = target_index();
        base_index = idx;
        net_delta = signed_delta(idx, desired, count);
    }
    // A segment reversed back to base_index: net_delta is preserved so any
    // overshoot past base becomes the next segment's delta.
    void reversed_at_base() {}
};

inline double smoothstep(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

// Eased animation progress in [0,1] for elapsed/duration in ms.
inline double eased_progress(long long elapsed_ms, long long duration_ms) {
    if (duration_ms <= 0) return 1.0;
    double t = static_cast<double>(elapsed_ms) / static_cast<double>(duration_ms);
    return smoothstep(t);
}

struct PaneScale {
    double scale = 0.0;
    double x = 0.0;
    double y = 0.0;
};

// Modes: "contain"/"full" fit whole texture centred; "cover" fills the pane
// cropping overflow; "right-half"/"left-half" fill with that half (for the
// panoramic flanking panes).
inline PaneScale pane_scale(std::string_view mode, double pane_w, double pane_h,
                            double tex_w, double tex_h) {
    if (pane_w <= 0 || pane_h <= 0 || tex_w <= 0 || tex_h <= 0) return {};
    double scale = 0.0;
    if (mode == "right-half" || mode == "left-half") {
        scale = std::max(pane_w / (tex_w / 2.0), pane_h / tex_h);
    } else if (mode == "cover") {
        scale = std::max(pane_w / tex_w, pane_h / tex_h);
    } else {
        scale = std::min(pane_w / tex_w, pane_h / tex_h);
    }
    double x = 0.0;
    if (mode == "right-half") {
        x = -(tex_w * scale) / 2.0;
    } else if (mode == "left-half") {
        x = 0.0;
    } else {
        x = (pane_w - tex_w * scale) / 2.0;
    }
    double y = (pane_h - tex_h * scale) / 2.0;
    return {scale, x, y};
}

inline std::string trim(std::string_view s) {
    auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string_view::npos) return {};
    auto e = s.find_last_not_of(" \t\r\n");
    return std::string(s.substr(b, e - b + 1));
}

inline std::vector<std::string> parse_image_list_output(std::string_view text) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        auto nl = text.find('\n', pos);
        auto line = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
        std::string t = trim(line);
        if (!t.empty() && t[0] != '#') out.push_back(t);
        if (nl == std::string_view::npos) break;
        pos = nl + 1;
    }
    return out;
}

inline int start_index_from_history(const std::vector<std::string>& images,
                                    const std::vector<std::string>& history) {
    if (images.empty() || history.empty()) return 0;
    auto it = std::find(images.begin(), images.end(), history.back());
    return it == images.end() ? 0 : static_cast<int>(it - images.begin());
}

inline std::string lower_ascii(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

inline bool has_image_extension(std::string_view path) {
    auto dot = path.find_last_of('.');
    if (dot == std::string_view::npos || dot == 0) return false;
    if (path.find_last_of('/') > dot) return false;  // dot in a directory name
    std::string ext = lower_ascii(path.substr(dot));
    static const char* kExts[] = {".jpg", ".jpeg", ".png", ".gif", ".bmp", ".tif", ".tiff",
                                  ".webp", ".jxl", ".j2k", ".jp2", ".ppm", ".pgm", ".pbm", ".pnm"};
    for (const char* e : kExts) {
        if (ext == e) return true;
    }
    return false;
}

// --- search ---
inline std::string basename_of(std::string_view path) {
    auto slash = path.find_last_of('/');
    return slash == std::string_view::npos ? std::string(path) : std::string(path.substr(slash + 1));
}

// Case-insensitive match of the query against the file's basename. The query
// is split on whitespace into tokens; every token must appear in the
// (lower-cased) basename. Empty/whitespace-only query matches everything.
inline bool name_matches_query(std::string_view path, std::string_view query) {
    std::string name = lower_ascii(basename_of(path));
    std::string q = trim(query);
    if (q.empty()) return true;
    std::size_t pos = 0;
    while (pos < q.size()) {
        auto sp = q.find_first_of(" \t", pos);
        if (sp == std::string::npos) sp = q.size();
        if (sp > pos) {
            std::string tok = lower_ascii(std::string_view(q).substr(pos, sp - pos));
            if (name.find(tok) == std::string::npos) return false;
        }
        pos = sp + 1;
    }
    return true;
}

inline std::vector<int> filter_indices(const std::vector<std::string>& images, std::string_view query) {
    std::vector<int> out;
    for (int i = 0; i < static_cast<int>(images.size()); ++i) {
        if (name_matches_query(images[static_cast<std::size_t>(i)], query)) out.push_back(i);
    }
    return out;
}

inline int index_of(const std::vector<int>& view, int value) {
    for (int i = 0; i < static_cast<int>(view.size()); ++i) {
        if (view[static_cast<std::size_t>(i)] == value) return i;
    }
    return -1;
}

// Query editing helpers (typed characters arrive as Unicode codepoints).
inline void append_utf8_unichar(std::string& out, std::uint32_t cp) {
    if (cp <= 0x7F) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

inline void pop_last_utf8_char(std::string& s) {
    while (!s.empty()) {
        unsigned char last = static_cast<unsigned char>(s.back());
        s.pop_back();
        if ((last & 0xC0) != 0x80) break;  // popped a lead/ASCII byte
    }
}

struct Conf {
    std::map<std::string, std::string> top;
    std::map<std::string, std::string> sources;
    std::map<std::string, std::string> filters;
};

// Hand-rolled INI reader mirroring wallcycle.parse_conf (configparser would
// choke on literal %...% sequences in clock_filter).
inline Conf parse_conf_text(std::string_view text) {
    Conf conf;
    std::string section;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        auto nl = text.find('\n', pos);
        auto raw = text.substr(pos, nl == std::string_view::npos ? std::string_view::npos : nl - pos);
        std::string line = trim(raw);
        if (nl == std::string_view::npos && pos > text.size()) break;
        pos = (nl == std::string_view::npos) ? text.size() + 1 : nl + 1;
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line.size() >= 2 && line.front() == '[' && line.back() == ']') {
            section = lower_ascii(trim(std::string_view(line).substr(1, line.size() - 2)));
            continue;
        }
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(std::string_view(line).substr(0, eq));
        std::string value = trim(std::string_view(line).substr(eq + 1));
        if (value.size() >= 2 && value.front() == value.back() &&
            (value.front() == '"' || value.front() == '\'')) {
            value = value.substr(1, value.size() - 2);
        }
        std::map<std::string, std::string>* bucket = &conf.top;
        if (section == "sources") bucket = &conf.sources;
        else if (section == "filters") bucket = &conf.filters;
        (*bucket)[key] = value;
    }
    return conf;
}

inline std::vector<std::string> split_pipe(std::string_view s, int max_parts) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (static_cast<int>(out.size()) < max_parts - 1) {
        auto p = s.find('|', pos);
        if (p == std::string_view::npos) break;
        out.emplace_back(trim(s.substr(pos, p - pos)));
        pos = p + 1;
    }
    out.emplace_back(trim(s.substr(pos)));
    return out;
}

inline std::string expand_user(std::string_view path, std::string_view home) {
    if (path == "~") return std::string(home);
    if (path.size() >= 2 && path[0] == '~' && path[1] == '/') {
        return std::string(home) + std::string(path.substr(1));
    }
    return std::string(path);
}

// Enabled source folders from conf, ~ expanded against home. Mirrors
// wallcycle.enabled_sources for the "folder"/"favorites"/"fetched" kinds.
inline std::vector<std::string> enabled_folders(const Conf& conf, std::string_view home) {
    std::vector<std::string> out;
    for (const auto& [key, value] : conf.sources) {
        (void)key;
        auto parts = split_pipe(value, 3);
        if (parts.size() < 3) continue;
        if (lower_ascii(parts[0]) != "true") continue;
        const std::string& kind = parts[1];
        std::string folder;
        if (kind == "favorites") {
            auto it = conf.top.find("favorites_folder");
            folder = it == conf.top.end() ? "~/.config/wallcycle/Favorites" : it->second;
        } else if (kind == "fetched") {
            auto it = conf.top.find("fetched_folder");
            folder = it == conf.top.end() ? "~/.config/wallcycle/Fetched" : it->second;
        } else if (kind == "folder") {
            folder = parts[2];
        } else {
            continue;
        }
        out.push_back(expand_user(folder, home));
    }
    return out;
}

// Stable disk-thumbnail filename for a source file + requested thumb size.
inline std::string cache_key(std::string_view path, std::uint64_t size_bytes,
                             std::int64_t mtime_ns, int thumb_w, int thumb_h) {
    // FNV-1a 64 over a canonical string.
    std::string canon;
    canon.reserve(path.size() + 64);
    canon.append(path);
    canon.push_back('\0');
    canon.append(std::to_string(size_bytes));
    canon.push_back('\0');
    canon.append(std::to_string(mtime_ns));
    canon.push_back('\0');
    canon.append(std::to_string(thumb_w));
    canon.push_back('x');
    canon.append(std::to_string(thumb_h));
    std::uint64_t h = 1469598103934665603ULL;
    for (unsigned char c : canon) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%016llx.jpg", static_cast<unsigned long long>(h));
    return buf;
}

}  // namespace pick
