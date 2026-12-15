// wallcycle-pick (C++/GTK4): centered, chrome-free wallpaper picker card.
//
// Rebuild of the original Python picker. Design points:
//  * No polling: texture arrivals are callbacks, animation is frame-clock
//    driven, navigation never blocks on decoding. Side panes fade in when
//    their texture lands instead of gating the slide.
//  * Snappy: each pane (rounded corners + soft shadow included) is baked to
//    a texture ONCE per image/role via Gsk.CairoRenderer and cached; per
//    frame the stage only composites a handful of textures with
//    transform/opacity nodes.
//  * Disk thumbnail cache (~/.cache/wallcycle-pick/v1) so repeat views skip
//    the ~1s full-size decode of 4K PNGs entirely. Thread pool sized to
//    cores-1 so decoding never starves compositing.
//  * Interruptible slide: pressing an arrow mid-transition reverses or
//    accelerates the current segment instead of dropping keys.
//
// CLI contract is unchanged from the Python version:
//  invoked as `wallcycle --pick` (which execve()s this binary with
//  WALLCYCLE_BIN set), or directly. Images are read from
//  ~/.config/wallcycle/wallcycle.conf sources (falling back to
//  `wallcycle --list`), start index from wallcycle-history, applying a
//  choice spawns `wallcycle --image <path>` detached.

#include <gtk/gtk.h>

#include <spawn.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <queue>
#include <set>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "pick_logic.hpp"

extern char** environ;

namespace {

constexpr const char* kAppId = "org.mish.WallcyclePicker";
constexpr int kTransitionMs = 600;
constexpr double kSlideDistance = 44.0;
constexpr int kOpenFadeMs = 260;
constexpr int kCloseFadeMs = 220;
constexpr double kOpenScale = 0.965;
constexpr double kCloseScale = 0.97;
constexpr int kShadowMargin = 36;
constexpr int kCardMaxW = 1400;
constexpr int kCardMaxH = 860;
constexpr double kPaneRadius = 16.0;
constexpr double kCornerK = 0.5522847498307936;
constexpr std::size_t kSrcCacheMax = 12;
constexpr std::size_t kBakedCacheMax = 24;
constexpr int64_t kAppearanceFadeUs = 200000;

std::string home_dir() {
    const char* h = g_get_home_dir();
    return h ? h : "";
}

std::string wallcycle_bin() {
    if (const char* e = std::getenv("WALLCYCLE_BIN"); e && *e) return e;
    return home_dir() + "/.local/bin/wallcycle";
}

int64_t now_us() { return g_get_monotonic_time(); }

bool spawn_detached(const std::vector<std::string>& argv) {
    if (argv.empty()) return false;
    std::vector<char*> args;
    args.reserve(argv.size() + 1);
    for (const auto& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) return false;
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    pid_t pid = 0;
    int rc = posix_spawn(&pid, argv[0].c_str(), &actions, nullptr, args.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    return rc == 0;
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::vector<std::string> read_lines_trimmed(const std::string& path) {
    std::vector<std::string> out;
    std::istringstream ss(read_file(path));
    std::string line;
    while (std::getline(ss, line)) {
        std::string t = pick::trim(line);
        if (!t.empty()) out.push_back(t);
    }
    return out;
}

// ---------------------------------------------------------------
// Image list: parse wallcycle.conf directly (fast, no subprocess on the
// normal path); fall back to `wallcycle --list` only if that yields nothing.
// ---------------------------------------------------------------
std::vector<std::string> load_images_from_conf() {
    std::string home = home_dir();
    std::string conf_path;
    if (const char* e = std::getenv("WALLCYCLE_CONF"); e && *e) conf_path = e;
    else conf_path = home + "/.config/wallcycle/wallcycle.conf";
    auto conf = pick::parse_conf_text(read_file(conf_path));
    auto folders = pick::enabled_folders(conf, home);

    std::vector<std::string> images;
    std::error_code ec;
    for (const auto& folder : folders) {
        auto canon = std::filesystem::canonical(folder, ec);
        if (ec) continue;
        ec.clear();
        std::filesystem::recursive_directory_iterator it(canon, std::filesystem::directory_options::skip_permission_denied, ec);
        if (ec) continue;
        for (const auto& entry : it) {
            std::error_code tec;
            if (!entry.is_regular_file(tec) || tec) continue;
            std::string p = entry.path().string();
            if (pick::has_image_extension(p)) images.push_back(p);
        }
    }
    std::sort(images.begin(), images.end());
    images.erase(std::unique(images.begin(), images.end()), images.end());
    return images;
}

std::vector<std::string> load_images_via_subprocess() {
    std::string bin = wallcycle_bin();
    const char* argv[] = {bin.c_str(), "--list", nullptr};
    gchar* out = nullptr;
    gchar* err = nullptr;
    gint status = 0;
    GError* gerr = nullptr;
    gboolean ok = g_spawn_sync(nullptr, const_cast<char**>(argv), nullptr, G_SPAWN_SEARCH_PATH,
                               nullptr, nullptr, &out, &err, &status, &gerr);
    std::vector<std::string> images;
    if (ok && out) images = pick::parse_image_list_output(out);
    g_free(out);
    g_free(err);
    if (gerr) g_error_free(gerr);
    return images;
}

std::vector<std::string> load_images() {
    auto images = load_images_from_conf();
    if (images.empty()) images = load_images_via_subprocess();
    return images;
}

void screen_size(int& w, int& h) {
    w = 1280;
    h = 720;
    GdkDisplay* display = gdk_display_get_default();
    if (!display) return;
    GListModel* monitors = gdk_display_get_monitors(display);
    if (!monitors || g_list_model_get_n_items(monitors) == 0) return;
    GdkMonitor* mon = GDK_MONITOR(g_list_model_get_item(monitors, 0));  // transfer full
    if (mon) {
        GdkRectangle geo{};
        gdk_monitor_get_geometry(mon, &geo);
        if (geo.width > 0 && geo.height > 0) {
            w = geo.width;
            h = geo.height;
        }
        g_object_unref(mon);
    }
}

// ---------------------------------------------------------------
// Decode worker pool with priorities + disk thumbnail cache.
// Workers produce GdkPixbuf*; completion is posted to the main loop.
// ---------------------------------------------------------------
class Loader {
  public:
    using Callback = std::function<void(const std::string&, GdkPixbuf*)>;

    Loader(std::string cache_dir, int thumb_w, int thumb_h, Callback cb)
        : cache_dir_(std::move(cache_dir)), thumb_w_(thumb_w), thumb_h_(thumb_h), cb_(std::move(cb)) {
        std::error_code ec;
        std::filesystem::create_directories(cache_dir_, ec);
        unsigned hc = std::thread::hardware_concurrency();
        int n = hc > 1 ? static_cast<int>(std::min(2u, hc - 1)) : 1;
        for (int i = 0; i < n; ++i) workers_.emplace_back([this] { worker_loop(); });
    }

    ~Loader() { stop(true); }

    void submit(const std::string& path, int priority) {
        {
            std::lock_guard<std::mutex> lk(m_);
            if (stop_) return;
            if (inflight_.count(path)) return;
            auto it = queued_.find(path);
            if (it != queued_.end()) {
                if (priority >= it->second.first) return;  // already queued at least as urgent
                queued_.erase(it);
            }
            uint64_t seq = next_seq_++;
            queued_[path] = {priority, seq};
            queue_.push({priority, seq, path});
        }
        cv_.notify_one();
    }

    // Stop accepting work. Join workers unless `join` is false (close path:
    // detach so quitting never waits on a multi-second decode; the process
    // is about to exit anyway and the owning state intentionally outlives).
    void stop(bool join) {
        {
            std::lock_guard<std::mutex> lk(m_);
            if (stop_) return;
            stop_ = true;
        }
        cv_.notify_all();
        for (auto& t : workers_) {
            if (!t.joinable()) continue;
            if (join) t.join();
            else t.detach();
        }
        workers_.clear();
    }

  private:
    struct Task {
        int priority;
        uint64_t seq;
        std::string path;
    };
    struct TaskCmp {
        bool operator()(const Task& a, const Task& b) const {
            if (a.priority != b.priority) return a.priority > b.priority;
            return a.seq > b.seq;
        }
    };
    struct Completion {
        Callback cb;
        std::string path;
        GdkPixbuf* pix = nullptr;
    };

    static gboolean completion_idle(gpointer data) {
        std::unique_ptr<Completion> c(static_cast<Completion*>(data));
        c->cb(c->path, c->pix);  // callback takes ownership of pix
        return G_SOURCE_REMOVE;
    }

    void worker_loop() {
        for (;;) {
            Task task;
            {
                std::unique_lock<std::mutex> lk(m_);
                cv_.wait(lk, [this] { return stop_ || !queue_.empty(); });
                if (queue_.empty()) {
                    if (stop_) return;
                    continue;
                }
                // Pop the most urgent task that is still current for its path.
                bool found = false;
                while (!queue_.empty()) {
                    Task t = queue_.top();
                    queue_.pop();
                    auto it = queued_.find(t.path);
                    if (it == queued_.end() || it->second.second != t.seq) continue;  // stale duplicate
                    queued_.erase(it);
                    task = std::move(t);
                    found = true;
                    break;
                }
                if (!found) continue;
                inflight_.insert(task.path);
            }
            GdkPixbuf* pix = load_pixbuf(task.path);
            {
                std::lock_guard<std::mutex> lk(m_);
                inflight_.erase(task.path);
            }
            auto* comp = new Completion{cb_, task.path, pix};
            g_idle_add(completion_idle, comp);
        }
    }

    std::string thumb_path_for(const std::string& path, bool& valid) {
        std::error_code ec;
        auto size = std::filesystem::file_size(path, ec);
        if (ec) { valid = false; return {}; }
        auto mtime = std::filesystem::last_write_time(path, ec);
        if (ec) { valid = false; return {}; }
        int64_t ns = static_cast<int64_t>(mtime.time_since_epoch().count());
        valid = true;
        return cache_dir_ + "/" + pick::cache_key(path, size, ns, thumb_w_, thumb_h_);
    }

    GdkPixbuf* load_pixbuf(const std::string& path) {
        bool valid = false;
        std::string thumb = thumb_path_for(path, valid);
        GError* err = nullptr;
        if (valid && std::filesystem::exists(thumb)) {
            GdkPixbuf* pix = gdk_pixbuf_new_from_file(thumb.c_str(), &err);
            if (pix) return pix;
            if (err) g_error_free(err);
            err = nullptr;
        }
        GdkPixbuf* pix = gdk_pixbuf_new_from_file_at_scale(path.c_str(), thumb_w_, thumb_h_, TRUE, &err);
        if (!pix) {
            if (err) g_error_free(err);
            return nullptr;
        }
        if (GdkPixbuf* oriented = gdk_pixbuf_apply_embedded_orientation(pix)) {
            g_object_unref(pix);
            pix = oriented;
        }
        if (valid) {
            std::string tmp = thumb + ".tmp" + std::to_string(static_cast<long long>(getpid()));
            gchar* buf = nullptr;
            gsize buf_size = 0;
            GError* serr = nullptr;
            bool saved = gdk_pixbuf_save_to_buffer(pix, &buf, &buf_size, "jpeg", &serr, "quality", "88", nullptr);
            if (saved && buf) {
                std::ofstream out(tmp, std::ios::binary);
                out.write(buf, static_cast<std::streamsize>(buf_size));
                out.close();
                if (out) {
                    std::error_code rec;
                    std::filesystem::rename(tmp, thumb, rec);
                }
            }
            if (serr) g_error_free(serr);
            g_free(buf);
            std::error_code rec;
            std::filesystem::remove(tmp, rec);  // no-op if renamed
        }
        return pix;
    }

    std::string cache_dir_;
    int thumb_w_, thumb_h_;
    Callback cb_;
    std::vector<std::thread> workers_;
    std::mutex m_;
    std::condition_variable cv_;
    std::priority_queue<Task, std::vector<Task>, TaskCmp> queue_;
    std::map<std::string, std::pair<int, uint64_t>> queued_;
    std::unordered_set<std::string> inflight_;
    uint64_t next_seq_ = 1;
    bool stop_ = false;
};

// ---------------------------------------------------------------
// Picker state (all logic; the GtkWidget is a thin shell over this)
// ---------------------------------------------------------------
struct PickerState {
    struct Page {
        std::array<std::string, 3> paths;  // left, center, right
    };
    struct SrcEntry {
        GdkTexture* tex = nullptr;
        uint64_t last = 0;
    };
    struct BakedEntry {
        GdkTexture* tex = nullptr;
        std::string path;
        int64_t baked_us = 0;
        uint64_t last = 0;
    };
    enum class Mode { Opening, Idle, PendingSlide, Sliding, Closing, Done };

    GtkApplication* app = nullptr;
    GtkWindow* window = nullptr;
    GtkWidget* stage = nullptr;
    std::vector<std::string> images;
    std::vector<int> view;   // indices into images matching `query` (all when empty)
    std::string query;
    int index = 0;           // position within `view`
    int card_w = 1400, card_h = 860;
    std::unique_ptr<Loader> loader;
    GskRenderer* renderer = nullptr;

    Mode mode = Mode::Idle;
    Page current_page;
    Page from_page, to_page;
    int from_index = 0, to_index = 0, slide_dir = 1;
    double seg_from = 0.0, seg_to = 1.0;
    int64_t seg_start_us = 0, seg_dur_us = kTransitionMs * 1000LL;
    double slide_eased = 0.0;
    pick::NavReducer nav;       // desired index relative to segment base; presses never dropped
    bool seg_accelerated = false;  // deadline shortened at most once per retarget
    double scroll_accum = 0.0;     // wheel/touchpad scroll leftover toward next step

    Page pending_from, pending_to;
    int pending_from_index = 0, pending_target_index = 0, pending_delta = 0;

    int64_t open_start_us = 0;
    double open_eased = 0.0;
    int64_t close_start_us = 0;
    double close_opacity = 1.0, close_scale = 1.0;
    bool closing_was_sliding = false;
    Page close_from_page, close_to_page;
    double close_slide_eased = 0.0;
    int close_slide_dir = 1;
    bool has_selected = false;
    std::string selected;
    bool done = false;

    guint tick_id = 0;
    bool debug = std::getenv("WALLCYCLE_PICKER_DEBUG") != nullptr;
    uint64_t use_counter = 0;
    std::unordered_map<std::string, SrcEntry> src_cache;
    std::unordered_map<std::string, BakedEntry> baked_cache;

    // ---- geometry ----
    struct RectF { double x, y, w, h; };
    RectF pane_rect(int role) const {
        double left_w = card_w * 21 / 100.0;
        double gap_w = card_w * 1 / 100.0;
        double center_w = card_w * 56 / 100.0;
        double right_w = card_w * 21 / 100.0;
        double x = kShadowMargin, w = left_w;
        if (role == 1) { x += left_w + gap_w; w = center_w; }
        else if (role == 2) { x += left_w + gap_w + center_w + gap_w; w = right_w; }
        return {x, kShadowMargin, w, static_cast<double>(card_h)};
    }
    static const char* role_mode(int role) {
        return role == 0 ? "right-half" : role == 1 ? "cover" : "left-half";
    }
    // Panes for a position in `view` (previous, this, next — wrapping).
    Page triplet(int view_pos) const {
        if (view.empty()) return Page{};
        int n = static_cast<int>(view.size());
        auto at = [&](int off) { return images[static_cast<std::size_t>(view[static_cast<std::size_t>(pick::wrap_index(view_pos, off, n))])]; };
        return Page{{at(-1), at(0), at(1)}};
    }

    std::unordered_set<std::string> protected_paths() const {
        std::unordered_set<std::string> s;
        auto add = [&](const Page& p) { for (const auto& x : p.paths) s.insert(x); };
        add(current_page);
        if (mode == Mode::Sliding) { add(from_page); add(to_page); }
        if (mode == Mode::PendingSlide) { add(pending_from); add(pending_to); }
        return s;
    }

    // ---- texture sources ----
    GdkTexture* src_texture(const std::string& path) {
        auto it = src_cache.find(path);
        if (it == src_cache.end()) return nullptr;
        it->second.last = ++use_counter;
        return it->second.tex;
    }

    static GdkTexture* texture_from_pixbuf(GdkPixbuf* pix) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
        return gdk_texture_new_for_pixbuf(pix);
#pragma GCC diagnostic pop
    }

    void insert_src(const std::string& path, GdkPixbuf* pix) {
        if (!pix) return;
        GdkTexture* tex = texture_from_pixbuf(pix);
        g_object_unref(pix);
        if (auto it = src_cache.find(path); it != src_cache.end()) {
            if (it->second.tex) g_object_unref(it->second.tex);
            it->second = {tex, ++use_counter};
        } else {
            src_cache[path] = {tex, ++use_counter};
        }
        evict_src();
    }

    void evict_src() {
        auto prot = protected_paths();
        while (src_cache.size() > kSrcCacheMax) {
            auto victim = src_cache.end();
            uint64_t oldest = UINT64_MAX;
            for (auto it = src_cache.begin(); it != src_cache.end(); ++it) {
                if (prot.count(it->first)) continue;
                if (it->second.last < oldest) { oldest = it->second.last; victim = it; }
            }
            if (victim == src_cache.end()) break;
            std::string path = victim->first;
            if (victim->second.tex) g_object_unref(victim->second.tex);
            src_cache.erase(victim);
            // Baked panes derived from it are stale too.
            std::vector<std::string> dead;
            for (auto& [k, e] : baked_cache) if (e.path == path) dead.push_back(k);
            for (const auto& k : dead) {
                if (baked_cache[k].tex) g_object_unref(baked_cache[k].tex);
                baked_cache.erase(k);
            }
        }
    }

    bool ensure_renderer() {
        if (renderer) return true;
        GdkDisplay* display = gdk_display_get_default();
        if (!display) return false;
        renderer = gsk_cairo_renderer_new();
        GError* err = nullptr;
        if (!gsk_renderer_realize_for_display(renderer, display, &err)) {
            if (err) g_error_free(err);
            g_object_unref(renderer);
            renderer = nullptr;
            return false;
        }
        return true;
    }

    static GskPath* rounded_path(double x, double y, double w, double h, double radius) {
        double r = std::max(0.0, std::min(radius, std::min(w, h) / 2.0));
        GskPathBuilder* b = gsk_path_builder_new();
        gsk_path_builder_move_to(b, static_cast<float>(x + r), static_cast<float>(y));
        gsk_path_builder_line_to(b, static_cast<float>(x + w - r), static_cast<float>(y));
        gsk_path_builder_cubic_to(b, static_cast<float>(x + w - r + kCornerK * r), static_cast<float>(y),
                                  static_cast<float>(x + w), static_cast<float>(y + r - kCornerK * r),
                                  static_cast<float>(x + w), static_cast<float>(y + r));
        gsk_path_builder_line_to(b, static_cast<float>(x + w), static_cast<float>(y + h - r));
        gsk_path_builder_cubic_to(b, static_cast<float>(x + w), static_cast<float>(y + h - r + kCornerK * r),
                                  static_cast<float>(x + w - r + kCornerK * r), static_cast<float>(y + h),
                                  static_cast<float>(x + w - r), static_cast<float>(y + h));
        gsk_path_builder_line_to(b, static_cast<float>(x + r), static_cast<float>(y + h));
        gsk_path_builder_cubic_to(b, static_cast<float>(x + r - kCornerK * r), static_cast<float>(y + h),
                                  static_cast<float>(x), static_cast<float>(y + h - r + kCornerK * r),
                                  static_cast<float>(x), static_cast<float>(y + h - r));
        gsk_path_builder_line_to(b, static_cast<float>(x), static_cast<float>(y + r));
        gsk_path_builder_cubic_to(b, static_cast<float>(x), static_cast<float>(y + r - kCornerK * r),
                                  static_cast<float>(x + r - kCornerK * r), static_cast<float>(y),
                                  static_cast<float>(x + r), static_cast<float>(y));
        gsk_path_builder_close(b);
        return gsk_path_builder_free_to_path(b);
    }

    // Baked pane texture (shadow + rounded mask rendered in), or nullptr.
    GdkTexture* baked_texture(const std::string& path, int role, int64_t* baked_us_out = nullptr) {
        std::string key = path + "#" + std::to_string(role);
        if (auto it = baked_cache.find(key); it != baked_cache.end()) {
            it->second.last = ++use_counter;
            if (baked_us_out) *baked_us_out = it->second.baked_us;
            return it->second.tex;
        }
        GdkTexture* src = src_texture(path);
        if (!src || !ensure_renderer()) return nullptr;
        RectF pane = pane_rect(role);
        double tw = gdk_texture_get_width(src), th = gdk_texture_get_height(src);
        auto ps = pick::pane_scale(role_mode(role), pane.w, pane.h, tw, th);

        GtkSnapshot* img_snap = gtk_snapshot_new();
        graphene_point_t off{static_cast<float>(kShadowMargin + ps.x), static_cast<float>(kShadowMargin + ps.y)};
        gtk_snapshot_translate(img_snap, &off);
        graphene_rect_t trect;
        graphene_rect_init(&trect, 0, 0, static_cast<float>(tw * ps.scale), static_cast<float>(th * ps.scale));
        gtk_snapshot_append_texture(img_snap, src, &trect);
        GskRenderNode* image = gtk_snapshot_free_to_node(img_snap);

        GdkRGBA white{1, 1, 1, 1};
        graphene_rect_t mrect;
        graphene_rect_init(&mrect, kShadowMargin, kShadowMargin, static_cast<float>(pane.w), static_cast<float>(pane.h));
        GskRenderNode* mask = gsk_fill_node_new(gsk_color_node_new(&white, &mrect),
                                                rounded_path(kShadowMargin, kShadowMargin, pane.w, pane.h, kPaneRadius),
                                                GSK_FILL_RULE_WINDING);
        GskRenderNode* masked = gsk_mask_node_new(image, mask, GSK_MASK_MODE_ALPHA);
        GskShadow shadow{{0, 0, 0, 0.55f}, 0, 10, 24};
        GskRenderNode* root = gsk_shadow_node_new(masked, &shadow, 1);

        graphene_rect_t viewport;
        graphene_rect_init(&viewport, 0, 0, static_cast<float>(pane.w + 2 * kShadowMargin),
                           static_cast<float>(pane.h + 2 * kShadowMargin));
        GdkTexture* tex = gsk_renderer_render_texture(renderer, root, &viewport);
        gsk_render_node_unref(root);
        if (!tex) return nullptr;

        int64_t bt = now_us();
        baked_cache[key] = {tex, path, bt, ++use_counter};
        if (baked_us_out) *baked_us_out = bt;
        evict_baked();
        return tex;
    }

    void evict_baked() {
        auto prot = protected_paths();
        while (baked_cache.size() > kBakedCacheMax) {
            auto victim = baked_cache.end();
            uint64_t oldest = UINT64_MAX;
            for (auto it = baked_cache.begin(); it != baked_cache.end(); ++it) {
                if (prot.count(it->second.path)) continue;
                if (it->second.last < oldest) { oldest = it->second.last; victim = it; }
            }
            if (victim == baked_cache.end()) break;
            if (victim->second.tex) g_object_unref(victim->second.tex);
            baked_cache.erase(victim);
        }
    }

    // ---- requests / prefetch ----
    void request(const std::string& path, int priority) {
        if (!loader || src_cache.count(path)) return;
        loader->submit(path, priority);
    }
    void prefetch(int view_pos) {
        int n = static_cast<int>(view.size());
        if (n == 0) return;
        const std::array<std::pair<int, int>, 7> order{{{0, 0}, {1, 1}, {-1, 1}, {2, 2}, {-2, 2}, {3, 3}, {-3, 3}}};
        for (auto [off, prio] : order) {
            int img = view[static_cast<std::size_t>(pick::wrap_index(view_pos, off, n))];
            request(images[static_cast<std::size_t>(img)], prio);
        }
    }

    // ---- tick driver ----
    void ensure_tick() {
        if (tick_id == 0 && stage) tick_id = gtk_widget_add_tick_callback(stage, &PickerState::on_tick_cb, this, nullptr);
    }
    void remove_tick() {
        if (tick_id && stage) gtk_widget_remove_tick_callback(stage, tick_id);
        tick_id = 0;
    }
    void queue_draw() {
        if (stage) gtk_widget_queue_draw(stage);
    }
    static gboolean on_tick_cb(GtkWidget*, GdkFrameClock* clock, gpointer data) {
        auto* self = static_cast<PickerState*>(data);
        int64_t now = clock ? gdk_frame_clock_get_frame_time(clock) : now_us();
        self->on_tick(now);
        // Continue while anything is still animating.
        bool cont = self->mode == Mode::Opening || self->mode == Mode::Sliding ||
                    self->mode == Mode::Closing || self->appearance_needed(now);
        if (!cont) self->tick_id = 0;
        return cont ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
    }

    bool appearance_needed(int64_t now) const {
        if (mode != Mode::Idle && mode != Mode::Opening) return false;
        for (int role = 0; role < 3; ++role) {
            auto it = baked_cache.find(current_page.paths[role] + "#" + std::to_string(role));
            if (it != baked_cache.end() && now - it->second.baked_us < kAppearanceFadeUs) return true;
        }
        return false;
    }

    double segment_raw_at(int64_t now) const {
        double t = seg_dur_us > 0 ? static_cast<double>(now - seg_start_us) / static_cast<double>(seg_dur_us) : 1.0;
        t = std::clamp(t, 0.0, 1.0);
        return seg_from + (seg_to - seg_from) * t;
    }

    void on_tick(int64_t now) {
        switch (mode) {
            case Mode::Opening: {
                double t = std::clamp(static_cast<double>(now - open_start_us) / (kOpenFadeMs * 1000.0), 0.0, 1.0);
                open_eased = pick::smoothstep(t);
                if (t >= 1.0) { mode = Mode::Idle; open_eased = 1.0; }
                queue_draw();
                break;
            }
            case Mode::Sliding: {
                double raw = segment_raw_at(now);
                slide_eased = pick::smoothstep(raw);
                queue_draw();
                double t = seg_dur_us > 0 ? static_cast<double>(now - seg_start_us) / static_cast<double>(seg_dur_us) : 1.0;
                if (t >= 1.0) finish_segment(now);
                break;
            }
            case Mode::Closing: {
                double t = std::clamp(static_cast<double>(now - close_start_us) / (kCloseFadeMs * 1000.0), 0.0, 1.0);
                double e = pick::smoothstep(t);
                close_opacity = 1.0 - e;
                close_scale = 1.0 + (kCloseScale - 1.0) * e;
                queue_draw();
                if (t >= 1.0) {
                    // Destroying the window inside its own tick callback is
                    // unsafe; finish from idle instead.
                    g_idle_add([](gpointer d) -> gboolean {
                        static_cast<PickerState*>(d)->finish_close();
                        return G_SOURCE_REMOVE;
                    }, this);
                    mode = Mode::Done;
                }
                break;
            }
            case Mode::Idle:
                if (appearance_needed(now)) queue_draw();
                break;
            default:
                break;
        }
    }

    // ---- navigation ----
    void finish_opening_instant() {
        if (mode == Mode::Opening) { mode = Mode::Idle; open_eased = 1.0; }
    }

    void start_segment(const Page& to, int target, int dir, int64_t now,
                       double from_raw = 0.0, double to_raw = 1.0, int64_t dur_us = kTransitionMs * 1000LL) {
        from_page = current_page;
        from_index = index;
        to_page = to;
        to_index = target;
        slide_dir = dir >= 0 ? 1 : -1;
        seg_from = from_raw;
        seg_to = to_raw;
        seg_start_us = now;
        seg_dur_us = dur_us;
        seg_accelerated = false;
        nav.base_index = from_index;  // net_delta (desired offset from here) is preserved
        mode = Mode::Sliding;
        slide_eased = pick::smoothstep(from_raw);
        if (debug) std::fprintf(stderr, "[pick %lld] start_segment %d->%d dir=%d raw %.2f->%.2f dur=%lld\n",
                                (long long)(now / 1000), from_index, to_index, slide_dir, from_raw, to_raw,
                                (long long)(dur_us / 1000));
        (void)baked_texture(to.paths[1], 1);  // bake centre now; sides join in later
        ensure_tick();
        queue_draw();
    }

    void begin_to_target(int target, int delta_accum, int64_t now) {
        Page to = triplet(target);
        request(to.paths[1], 0);
        request(to.paths[0], 1);
        request(to.paths[2], 1);
        if (src_texture(to.paths[1])) {
            start_segment(to, target, delta_accum >= 0 ? 1 : -1, now);
        } else {
            pending_from = current_page;
            pending_from_index = index;
            pending_to = to;
            pending_target_index = target;
            pending_delta = delta_accum;
            mode = Mode::PendingSlide;
            queue_draw();
        }
    }

    // Re-anchor the running segment at its current raw progress heading to
    // `to` (0 or 1) over a fresh short duration. Used at most once per
    // direction change; later presses only update the NavReducer.
    void retarget_segment(double to, int64_t now, int64_t dur_us) {
        seg_from = segment_raw_at(now);
        seg_to = to;
        seg_start_us = now;
        seg_dur_us = dur_us;
        seg_accelerated = true;
    }
    void accelerate_segment(int64_t now, int64_t dur_us) {
        if (!seg_accelerated) retarget_segment(seg_to, now, dur_us);
    }

    void navigate(int delta) {
        if (debug) std::fprintf(stderr, "[pick %lld] navigate(%d) mode=%d index=%d net=%d target=%d seg_to=%.2f\n",
                                (long long)(now_us() / 1000), delta, (int)mode, index, nav.net_delta,
                                nav.target_index(), seg_to);
        if (done || mode == Mode::Closing || mode == Mode::Done || view.size() <= 1) return;
        int64_t now = now_us();
        finish_opening_instant();
        nav.press(delta);  // accumulate relative to the segment base; never discard
        if (mode == Mode::Sliding) {
            int desired = nav.target_index();
            if (desired == to_index) {
                if (seg_to < 0.5) retarget_segment(1.0, now, 160000);  // was reversing: head back
                else accelerate_segment(now, 90000);
            } else if (desired == from_index) {
                if (seg_to > 0.5) retarget_segment(0.0, now, 160000);  // reverse out
                else accelerate_segment(now, 90000);
            } else {
                int rel = pick::signed_delta(from_index, desired, static_cast<int>(view.size()));
                bool rel_same_dir = (rel > 0 && slide_dir > 0) || (rel < 0 && slide_dir < 0);
                if (seg_to > 0.5 && !rel_same_dir) retarget_segment(0.0, now, 160000);
                else if (seg_to < 0.5 && rel_same_dir) retarget_segment(1.0, now, 160000);
                else accelerate_segment(now, 90000);  // finish segment; residual applied in finish_segment
            }
            ensure_tick();
            queue_draw();
            return;
        }
        if (mode == Mode::PendingSlide) {
            pending_delta = nav.net_delta;
            if (pending_delta == 0) {
                mode = Mode::Idle;
                queue_draw();
                return;
            }
            pending_target_index = nav.target_index();
            pending_to = triplet(pending_target_index);
            request(pending_to.paths[1], 0);
            request(pending_to.paths[0], 1);
            request(pending_to.paths[2], 1);
            if (src_texture(pending_to.paths[1])) {
                int d = pending_delta;
                mode = Mode::Idle;
                current_page = pending_from;
                index = pending_from_index;
                start_segment(pending_to, pending_target_index, d >= 0 ? 1 : -1, now);
            }
            return;
        }
        // Idle (invariant: nav.net_delta == delta, nav.base_index == index)
        begin_to_target(nav.target_index(), nav.net_delta, now);
    }

    void finish_segment(int64_t now) {
        if (debug) std::fprintf(stderr, "[pick %lld] finish_segment seg_to=%.2f from=%d to=%d net=%d\n",
                                (long long)(now / 1000), seg_to, from_index, to_index, nav.net_delta);
        if (seg_to > 0.5) {
            current_page = to_page;
            index = to_index;
            nav.landed_at(index);  // re-base here; net = residual to desired target
        } else {
            current_page = from_page;
            index = from_index;
            nav.reversed_at_base();  // net (offset from base) preserved
        }
        mode = Mode::Idle;
        slide_eased = 0.0;
        for (int role = 0; role < 3; ++role) (void)baked_texture(current_page.paths[role], role);
        prefetch(index);
        if (nav.net_delta != 0) {
            begin_to_target(nav.target_index(), nav.net_delta, now);
        } else if (appearance_needed(now)) {
            ensure_tick();
        }
        queue_draw();
    }

    // Re-filter the view for a new query. Snaps (no slide) so typing feels
    // instant: keep the desired image if it still matches, else first match.
    // Cancels any running slide/pending navigation.
    void set_query(const std::string& new_query) {
        if (new_query == query) return;
        int desired_image = -1;
        if (!view.empty()) {
            int pos = (mode == Mode::Sliding || mode == Mode::PendingSlide) ? nav.target_index() : index;
            pos = std::clamp(pos, 0, static_cast<int>(view.size()) - 1);
            desired_image = view[static_cast<std::size_t>(pos)];
        }
        query = new_query;
        view = pick::filter_indices(images, query);
        finish_opening_instant();
        closing_was_sliding = false;
        slide_eased = 0.0;
        if (view.empty()) {
            nav = pick::NavReducer{0, 0, 0};
            index = 0;
            mode = Mode::Idle;
            queue_draw();
            if (debug) std::fprintf(stderr, "[pick] set_query '%s' -> 0 results\n", query.c_str());
            return;
        }
        int pos = pick::index_of(view, desired_image);
        if (pos < 0) pos = 0;
        index = pos;
        nav = pick::NavReducer{static_cast<int>(view.size()), pos, 0};
        mode = Mode::Idle;
        current_page = triplet(index);
        prefetch(index);
        queue_draw();
        if (appearance_needed(now_us())) ensure_tick();
        if (debug) std::fprintf(stderr, "[pick] set_query '%s' -> %zu results at %d\n", query.c_str(), view.size(), pos);
    }

    void on_texture_loaded(const std::string& path, GdkPixbuf* pix) {
        if (done) {
            if (pix) g_object_unref(pix);
            return;
        }
        if (!pix) {
            if (mode == Mode::PendingSlide && path == pending_to.paths[1]) {
                mode = Mode::Idle;
                pending_delta = 0;
                nav.net_delta = 0;  // abandon the failed pending desire; restore idle invariant
            }
            queue_draw();
            return;
        }
        insert_src(path, pix);
        int64_t now = now_us();
        if (mode == Mode::PendingSlide && path == pending_to.paths[1]) {
            Page to = pending_to;
            int target = pending_target_index;
            int dir = pending_delta >= 0 ? 1 : -1;
            mode = Mode::Idle;  // current_page still holds pending_from
            start_segment(to, target, dir, now);
            queue_draw();
            return;
        }
        if (mode == Mode::Sliding) {
            for (int role = 0; role < 3; ++role)
                if (to_page.paths[role] == path) (void)baked_texture(path, role);
        } else {
            for (int role = 0; role < 3; ++role)
                if (current_page.paths[role] == path) (void)baked_texture(path, role);
        }
        queue_draw();
        if (mode == Mode::Idle && appearance_needed(now)) ensure_tick();
    }

    // ---- closing / applying ----
    void begin_close(bool apply) {
        if (done || mode == Mode::Closing) return;
        finish_opening_instant();
        // Freeze the composite if we are closing mid-slide so the fade-out
        // starts from what is on screen instead of jumping to the base page.
        closing_was_sliding = (mode == Mode::Sliding);
        if (closing_was_sliding) {
            close_from_page = from_page;
            close_to_page = to_page;
            close_slide_eased = slide_eased;
            close_slide_dir = slide_dir;
        }
        if (apply && !view.empty()) {
            has_selected = true;
            // Mid-slide/pending, the user's desired page is the reducer target.
            int sel_pos = (mode == Mode::Sliding || mode == Mode::PendingSlide) ? nav.target_index() : index;
            sel_pos = std::clamp(sel_pos, 0, static_cast<int>(view.size()) - 1);
            selected = images[static_cast<std::size_t>(view[static_cast<std::size_t>(sel_pos)])];
        } else {
            has_selected = false;
            selected.clear();
        }
        nav.net_delta = 0;
        mode = Mode::Closing;
        close_start_us = now_us();
        close_opacity = 1.0;
        close_scale = 1.0;
        ensure_tick();
        queue_draw();
    }

    static void notify_switching() {
        const char* dunstify = g_find_program_in_path("dunstify");
        if (!dunstify) return;
        std::vector<std::string> argv = {dunstify, "-u", "low", "-r", "9999", "-h",
                                         "string:x-dunst-stack-tag:wallcycle"};
        std::string icon = "/usr/share/archcraft/icons/dunst/themes.png";
        if (std::filesystem::exists(icon)) argv.push_back("-i"), argv.push_back(icon);
        argv.push_back("Switching wallpaper\xe2\x80\xa6");
        spawn_detached(argv);
    }

    void finish_close() {
        if (done) return;
        done = true;
        mode = Mode::Done;
        remove_tick();
        std::string sel = has_selected ? selected : std::string();
        if (loader) loader->stop(false);  // detach: never wait on decode while quitting
        queue_draw();
        // Release GL/GPU textures while the display is still alive.
        if (renderer) {
            gsk_renderer_unrealize(renderer);
            g_object_unref(renderer);
            renderer = nullptr;
        }
        for (auto& [k, e] : baked_cache) { (void)k; if (e.tex) g_object_unref(e.tex); }
        baked_cache.clear();
        for (auto& [k, e] : src_cache) { (void)k; if (e.tex) g_object_unref(e.tex); }
        src_cache.clear();
        if (!sel.empty()) {
            notify_switching();
            spawn_detached({wallcycle_bin(), "--image", sel});
        }
        if (window) gtk_window_destroy(window);
        if (app) g_application_quit(G_APPLICATION(app));
        // NOTE: this state intentionally leaks on close. Detached decode
        // workers may still post completions referencing it; `done` makes
        // those harmless, and the process exits right after quit.
    }

    // ---- rendering ----
    bool append_page(GtkSnapshot* root, const Page& page, double opacity, double dx,
                     const std::array<double, 3>* factors) {
        if (opacity <= 0.002) return false;
        GtkSnapshot* ps = gtk_snapshot_new();
        bool appended = false;
        int64_t now = now_us();
        for (int role = 0; role < 3; ++role) {
            int64_t baked_us = 0;
            GdkTexture* tex = baked_texture(page.paths[role], role, &baked_us);
            if (!tex) continue;
            double factor = factors ? (*factors)[static_cast<std::size_t>(role)] : 1.0;
            if (factors && now - baked_us < kAppearanceFadeUs) {
                factor = pick::smoothstep(static_cast<double>(now - baked_us) / static_cast<double>(kAppearanceFadeUs));
            }
            if (opacity * factor <= 0.002) continue;
            RectF pr = pane_rect(role);
            graphene_rect_t dst;
            graphene_rect_init(&dst, static_cast<float>(pr.x + dx - kShadowMargin),
                               static_cast<float>(pr.y - kShadowMargin),
                               static_cast<float>(pr.w + 2 * kShadowMargin),
                               static_cast<float>(pr.h + 2 * kShadowMargin));
            if (factor < 0.998) {
                GtkSnapshot* one = gtk_snapshot_new();
                gtk_snapshot_append_texture(one, tex, &dst);
                GskRenderNode* n = gtk_snapshot_free_to_node(one);
                n = gsk_opacity_node_new(n, static_cast<float>(factor));
                gtk_snapshot_append_node(ps, n);
            } else {
                gtk_snapshot_append_texture(ps, tex, &dst);
            }
            appended = true;
        }
        if (!appended) {
            // free_to_node on an empty snapshot yields NULL; drop it.
            (void)gtk_snapshot_free_to_node(ps);
            return false;
        }
        GskRenderNode* node = gtk_snapshot_free_to_node(ps);
        if (opacity < 0.998) node = gsk_opacity_node_new(node, static_cast<float>(opacity));
        gtk_snapshot_append_node(root, node);
        return true;
    }

    // Small pill at the top centre showing the typed query + match position.
    void draw_search_bar(GtkSnapshot* snapshot, int stage_w) {
        if (query.empty() || !stage) return;
        int pos = (mode == Mode::Sliding || mode == Mode::PendingSlide) ? nav.target_index() : index;
        std::string text;
        if (view.empty()) {
            text = query + "  \xc2\xb7  0 results";
        } else {
            pos = std::clamp(pos, 0, static_cast<int>(view.size()) - 1);
            text = query + "  \xc2\xb7  " + std::to_string(pos + 1) + "/" + std::to_string(view.size());
        }
        PangoLayout* layout = gtk_widget_create_pango_layout(stage, text.c_str());
        PangoFontDescription* font = pango_font_description_from_string("Sans 13");
        pango_layout_set_font_description(layout, font);
        pango_font_description_free(font);
        PangoAttrList* attrs = pango_attr_list_new();
        pango_attr_list_insert(attrs, pango_attr_foreground_new(65535, 65535, 65535));
        pango_layout_set_attributes(layout, attrs);
        pango_attr_list_unref(attrs);
        int max_w = std::max(80, stage_w - 48);
        pango_layout_set_width(layout, max_w * PANGO_SCALE);
        pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
        int tw = 0, th = 0;
        pango_layout_get_pixel_size(layout, &tw, &th);
        int bar_w = tw + 28;
        int bar_h = std::max(34, th + 14);
        int x = (stage_w - bar_w) / 2;
        int y = 10;
        GdkRGBA bg{0.04f, 0.04f, 0.06f, 0.85f};
        graphene_rect_t rect;
        graphene_rect_init(&rect, static_cast<float>(x), static_cast<float>(y),
                           static_cast<float>(bar_w), static_cast<float>(bar_h));
        GskRenderNode* bg_node = gsk_fill_node_new(
            gsk_color_node_new(&bg, &rect),
            rounded_path(x, y, bar_w, bar_h, bar_h / 2.0), GSK_FILL_RULE_WINDING);
        gtk_snapshot_append_node(snapshot, bg_node);
        graphene_point_t pt{static_cast<float>(x + 14), static_cast<float>(y + (bar_h - th) / 2)};
        gtk_snapshot_translate(snapshot, &pt);
        GdkRGBA text_color{1, 1, 1, 1};
        gtk_snapshot_append_layout(snapshot, layout, &text_color);
        g_object_unref(layout);
    }

    void render(GtkSnapshot* snapshot) {
        if (done || !stage) return;
        int w = gtk_widget_get_width(stage), h = gtk_widget_get_height(stage);
        if (w <= 0 || h <= 0) return;
        GtkSnapshot* root = gtk_snapshot_new();
        double global_opacity = 1.0, global_scale = 1.0;
        bool any = false;
        bool closing_slide = (mode == Mode::Closing && closing_was_sliding);
        if (mode == Mode::Sliding || closing_slide) {
            const Page& fp = closing_slide ? close_from_page : from_page;
            const Page& tp = closing_slide ? close_to_page : to_page;
            double eased = closing_slide ? close_slide_eased : slide_eased;
            int dir = closing_slide ? close_slide_dir : slide_dir;
            any = append_page(root, fp, 1.0, 0.0, nullptr) || any;
            double dx = dir * kSlideDistance * (1.0 - eased);
            any = append_page(root, tp, eased, dx, nullptr) || any;
        } else if (!view.empty()) {
            std::array<double, 3> factors{1.0, 1.0, 1.0};
            any = append_page(root, current_page, 1.0, 0.0, mode == Mode::Idle ? &factors : nullptr);
        }
        if (!any) {
            // Nothing to draw (e.g. search with zero results); still show the bar.
            (void)gtk_snapshot_free_to_node(root);
        } else {
            if (mode == Mode::Opening) {
                global_opacity = open_eased;
                global_scale = kOpenScale + (1.0 - kOpenScale) * open_eased;
            } else if (mode == Mode::Closing) {
                global_opacity = close_opacity;
                global_scale = close_scale;
            }
            GskRenderNode* node = gtk_snapshot_free_to_node(root);
            if (std::fabs(global_scale - 1.0) > 0.0001) {
                graphene_point_t c{static_cast<float>(w / 2.0), static_cast<float>(h / 2.0)};
                GskTransform* tr = gsk_transform_new();
                tr = gsk_transform_translate(tr, &c);
                tr = gsk_transform_scale(tr, static_cast<float>(global_scale), static_cast<float>(global_scale));
                graphene_point_t nc{-c.x, -c.y};
                tr = gsk_transform_translate(tr, &nc);
                node = gsk_transform_node_new(node, tr);
            }
            if (global_opacity < 0.998) node = gsk_opacity_node_new(node, static_cast<float>(global_opacity));
            gtk_snapshot_append_node(snapshot, node);
        }
        draw_search_bar(snapshot, w);
    }
};

// ---------------------------------------------------------------
// Stage widget: thin GtkWidget shell holding a PickerState.
// ---------------------------------------------------------------
struct PickerStage {
    GtkWidget parent;
    PickerState* state = nullptr;
};
struct PickerStageClass {
    GtkWidgetClass parent_class;
};

G_DEFINE_TYPE(PickerStage, picker_stage, GTK_TYPE_WIDGET)

static void picker_stage_snapshot(GtkWidget* widget, GtkSnapshot* snapshot) {
    auto* self = reinterpret_cast<PickerStage*>(widget);
    if (self->state) self->state->render(snapshot);
}

static void picker_stage_measure(GtkWidget*, GtkOrientation, int, int* minimum, int* natural,
                                 int* min_baseline, int* nat_baseline) {
    if (minimum) *minimum = 0;
    if (natural) *natural = kCardMaxW + 2 * kShadowMargin;
    if (min_baseline) *min_baseline = -1;
    if (nat_baseline) *nat_baseline = -1;
}

static void picker_stage_finalize(GObject* obj) {
    auto* self = reinterpret_cast<PickerStage*>(obj);
    if (self->state && !self->state->done) delete self->state;
    self->state = nullptr;
    G_OBJECT_CLASS(picker_stage_parent_class)->finalize(obj);
}

static void picker_stage_class_init(PickerStageClass* klass) {
    GtkWidgetClass* wc = GTK_WIDGET_CLASS(klass);
    wc->snapshot = picker_stage_snapshot;
    wc->measure = picker_stage_measure;
    GObjectClass* oc = G_OBJECT_CLASS(klass);
    oc->finalize = picker_stage_finalize;
}

static void picker_stage_init(PickerStage* self) {
    self->state = new PickerState();
    gtk_widget_set_hexpand(GTK_WIDGET(self), TRUE);
    gtk_widget_set_vexpand(GTK_WIDGET(self), TRUE);
    gtk_widget_set_focusable(GTK_WIDGET(self), TRUE);
}

struct AppCtx {
    GtkApplication* app = nullptr;
    GtkWindow* window = nullptr;
    PickerStage* stage = nullptr;
    PickerState* state = nullptr;
};

static gboolean on_key_pressed(GtkEventControllerKey*, guint keyval, guint, GdkModifierType state, gpointer data) {
    auto* ctx = static_cast<AppCtx*>(data);
    PickerState* st = ctx->state;
    if (!st || st->done) return TRUE;
    switch (keyval) {
        case GDK_KEY_Return:
        case GDK_KEY_KP_Enter:
            if (st->mode != PickerState::Mode::Closing && !st->view.empty()) st->begin_close(true);
            return TRUE;
        case GDK_KEY_Escape:
            if (st->mode == PickerState::Mode::Closing) return TRUE;
            if (!st->query.empty()) st->set_query("");  // first Esc leaves search, second closes
            else st->begin_close(false);
            return TRUE;
        case GDK_KEY_Left:
        case GDK_KEY_KP_Left:
            st->navigate(-1);
            return TRUE;
        case GDK_KEY_Right:
        case GDK_KEY_KP_Right:
            st->navigate(1);
            return TRUE;
        case GDK_KEY_BackSpace: {
            if (st->query.empty() || st->mode == PickerState::Mode::Closing) return TRUE;
            std::string q = st->query;
            pick::pop_last_utf8_char(q);
            st->set_query(q);
            return TRUE;
        }
        default:
            break;
    }
    // Printable characters type into the search query (unless a command
    // modifier is held, so e.g. Ctrl+letter shortcuts are untouched).
    if (st->mode == PickerState::Mode::Closing) return TRUE;
    if (state & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK | GDK_META_MASK)) return FALSE;
    gunichar uc = gdk_keyval_to_unicode(keyval);
    if (uc >= 32 && uc != 127) {
        std::string q = st->query;
        pick::append_utf8_unichar(q, static_cast<std::uint32_t>(uc));
        st->set_query(q);
        return TRUE;
    }
    return FALSE;
}

static gboolean on_scroll(GtkEventControllerScroll* ctrl, gdouble dx, gdouble dy, gpointer data) {
    auto* ctx = static_cast<AppCtx*>(data);
    PickerState* st = ctx->state;
    if (!st || st->done || st->mode == PickerState::Mode::Closing) return TRUE;
    double v = std::fabs(dx) >= std::fabs(dy) ? dx : dy;
    if (v == 0.0) return TRUE;
    if (st->scroll_accum != 0.0 && ((v > 0) != (st->scroll_accum > 0))) st->scroll_accum = 0.0;
    st->scroll_accum += v;
    double threshold = gtk_event_controller_scroll_get_unit(ctrl) == GDK_SCROLL_UNIT_SURFACE ? 40.0 : 1.0;
    while (st->scroll_accum >= threshold) {
        st->navigate(1);
        st->scroll_accum -= threshold;
    }
    while (st->scroll_accum <= -threshold) {
        st->navigate(-1);
        st->scroll_accum += threshold;
    }
    return TRUE;
}

static gboolean on_close_request(GtkWindow*, gpointer data) {
    auto* ctx = static_cast<AppCtx*>(data);
    if (ctx->state && !ctx->state->done) ctx->state->begin_close(false);
    return TRUE;  // we destroy the window ourselves when the fade finishes
}

static gboolean focus_idle(gpointer data) {
    auto* ctx = static_cast<AppCtx*>(data);
    if (ctx->stage && gtk_widget_get_visible(GTK_WIDGET(ctx->stage))) gtk_widget_grab_focus(GTK_WIDGET(ctx->stage));
    return G_SOURCE_REMOVE;
}

static gboolean autoquit_cb(gpointer data) {
    auto* ctx = static_cast<AppCtx*>(data);
    if (ctx->state) ctx->state->begin_close(false);
    return G_SOURCE_REMOVE;
}

static void on_activate(GtkApplication* app, gpointer data) {
    auto* ctx = static_cast<AppCtx*>(data);
    if (ctx->window) {
        gtk_window_present(ctx->window);
        g_idle_add(focus_idle, ctx);
        return;
    }
    ctx->app = app;

    std::vector<std::string> images = load_images();
    if (images.empty()) {
        std::fprintf(stderr, "wallcycle-pick: no images found (check ~/.config/wallcycle/wallcycle.conf)\n");
        g_application_quit(G_APPLICATION(app));
        return;
    }
    auto history = read_lines_trimmed(home_dir() + "/.local/state/wallcycle/wallcycle-history");
    int start_index = pick::start_index_from_history(images, history);

    int sw = 1280, sh = 720;
    screen_size(sw, sh);
    int card_w = std::min(static_cast<int>(sw * 0.80), kCardMaxW);
    int card_h = std::min(static_cast<int>(sh * 0.76), kCardMaxH);

    ctx->window = GTK_WINDOW(gtk_application_window_new(app));
    gtk_window_set_title(ctx->window, "Wallpaper Picker");
    gtk_window_set_decorated(ctx->window, FALSE);
    gtk_window_set_resizable(ctx->window, FALSE);
    gtk_window_set_default_size(ctx->window, card_w + 2 * kShadowMargin, card_h + 2 * kShadowMargin);

    auto* stage = reinterpret_cast<PickerStage*>(g_object_new(picker_stage_get_type(), nullptr));
    ctx->stage = stage;
    PickerState* st = stage->state;
    ctx->state = st;
    st->app = app;
    st->window = ctx->window;
    st->stage = GTK_WIDGET(stage);
    st->images = std::move(images);
    st->view = pick::filter_indices(st->images, "");
    st->index = start_index;  // identity view: position == image index
    st->nav.count = static_cast<int>(st->view.size());
    st->nav.base_index = start_index;
    st->nav.net_delta = 0;
    st->card_w = card_w;
    st->card_h = card_h;
    st->current_page = st->triplet(start_index);

    GtkCssProvider* css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, "window { background-color: transparent; }");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    gtk_window_set_child(ctx->window, GTK_WIDGET(stage));

    GtkEventControllerKey* keys = GTK_EVENT_CONTROLLER_KEY(gtk_event_controller_key_new());
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(keys), GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key_pressed), ctx);
    gtk_widget_add_controller(GTK_WIDGET(ctx->window), GTK_EVENT_CONTROLLER(keys));

    GtkEventController* scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
    g_signal_connect(scroll, "scroll", G_CALLBACK(on_scroll), ctx);
    gtk_widget_add_controller(GTK_WIDGET(ctx->stage), scroll);

    g_signal_connect(ctx->window, "close-request", G_CALLBACK(on_close_request), ctx);

    std::string cache_dir = std::string(g_get_user_cache_dir()) + "/wallcycle-pick/v1";
    st->loader = std::make_unique<Loader>(cache_dir, card_w, card_h,
                                          [st](const std::string& p, GdkPixbuf* pix) { st->on_texture_loaded(p, pix); });

    // Queue the starting triplet immediately so decoding runs under the
    // opening fade; centre first, then neighbours, then ±2/±3 prefetch.
    st->request(st->current_page.paths[1], 0);
    st->request(st->current_page.paths[0], 1);
    st->request(st->current_page.paths[2], 1);
    st->prefetch(start_index);

    gtk_window_present(ctx->window);
    g_idle_add(focus_idle, ctx);

    st->mode = PickerState::Mode::Opening;
    st->open_start_us = now_us();
    st->open_eased = 0.0;
    st->ensure_tick();
    st->queue_draw();

    // Automated smoke runs: WALLCYCLE_PICKER_AUTOQUIT_MS=2000 closes (no
    // apply) after the delay. Unset in normal use.
    if (const char* e = std::getenv("WALLCYCLE_PICKER_AUTOQUIT_MS"); e && *e) {
        int ms = std::atoi(e);
        if (ms > 0) g_timeout_add(ms, autoquit_cb, ctx);
    }
}

}  // namespace

int main(int argc, char** argv) {
    // No accessible widgets in the picker; skipping a11y activation avoids a
    // slow/failing D-Bus bus probe on this machine (respect a preset value).
    setenv("GTK_A11Y", "none", 0);
    AppCtx ctx;
    GtkApplication* app = gtk_application_new(kAppId, G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), &ctx);
    int status = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return status;
}
