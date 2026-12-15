// Unit tests for the picker's pure logic (no GTK). Build:
//   g++ -std=c++20 -I.. tests/test_logic.cpp -o /tmp/opencode/test_logic && /tmp/opencode/test_logic
#include "pick_logic.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

static int failures = 0;

static void check(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

static bool near(double a, double b) { return std::fabs(a - b) < 1e-9; }

int main() {
    using namespace pick;

    // wrap_index
    check(wrap_index(0, -1, 5) == 4, "wrap backwards from 0");
    check(wrap_index(4, 1, 5) == 0, "wrap forwards past end");
    check(wrap_index(2, 0, 5) == 2, "wrap zero delta");
    check(wrap_index(0, 1, 0) == 0, "wrap empty pool");
    check(wrap_index(3, -7, 5) == 1, "wrap large negative delta");

    // smoothstep / eased progress
    check(near(smoothstep(0.0), 0.0), "smoothstep(0)=0");
    check(near(smoothstep(1.0), 1.0), "smoothstep(1)=1");
    check(near(smoothstep(0.5), 0.5), "smoothstep(0.5)=0.5");
    check(near(smoothstep(-1.0), 0.0), "smoothstep clamps below");
    check(near(smoothstep(2.0), 1.0), "smoothstep clamps above");
    check(near(eased_progress(0, 600), 0.0), "eased_progress start");
    check(near(eased_progress(600, 600), 1.0), "eased_progress end");
    check(near(eased_progress(1200, 600), 1.0), "eased_progress overdue clamps");
    check(eased_progress(300, 600) > 0.49 && eased_progress(300, 600) < 0.51,
          "eased_progress midpoint");

    // pane_scale: cover fills and crops overflow, centred
    {
        auto s = pane_scale("cover", 200, 100, 400, 400);  // scale to height 100 -> width 100? no: max(0.5,0.25)=0.5
        check(near(s.scale, 0.5), "cover scale");
        check(near(s.x, 0.0), "cover x centred");
        check(near(s.y, -50.0), "cover y centred crop");
    }
    // contain fits whole texture
    {
        auto s = pane_scale("contain", 200, 100, 400, 400);
        check(near(s.scale, 0.25), "contain scale");
        check(near(s.x, 50.0), "contain x centred");
        check(near(s.y, 0.0), "contain y");
    }
    // right-half: fill pane with right half of texture -> texture shifted left by half its drawn width
    {
        auto s = pane_scale("right-half", 100, 100, 400, 400);
        check(near(s.scale, 0.5), "right-half scale");
        check(near(s.x, -100.0), "right-half x");
        check(near(s.y, -50.0), "right-half y (cover-crops vertically like cover)");
    }
    // left-half: no x shift
    {
        auto s = pane_scale("left-half", 100, 100, 400, 400);
        check(near(s.x, 0.0), "left-half x");
    }
    // degenerate sizes
    {
        auto s = pane_scale("cover", 0, 100, 400, 400);
        check(near(s.scale, 0.0) && near(s.x, 0.0) && near(s.y, 0.0), "pane_scale degenerate pane");
        auto t = pane_scale("cover", 100, 100, 0, 400);
        check(near(t.scale, 0.0), "pane_scale degenerate texture");
    }

    // image-list parsing (subprocess fallback format)
    {
        auto v = parse_image_list_output("# 3 images\n/a.jpg\n\n# comment\n/b.png \n  /c.webp\n");
        check(v.size() == 3 && v[0] == "/a.jpg" && v[1] == "/b.png" && v[2] == "/c.webp",
              "parse_image_list_output filters comments/blanks and trims");
    }

    // start index from history
    {
        std::vector<std::string> imgs = {"/a.jpg", "/b.jpg", "/c.jpg"};
        check(start_index_from_history(imgs, {"/b.jpg"}) == 1, "start at last history");
        check(start_index_from_history(imgs, {"/gone.jpg"}) == 0, "start 0 when history not in pool");
        check(start_index_from_history(imgs, {}) == 0, "start 0 empty history");
        check(start_index_from_history(imgs, {"/a.jpg", "/c.jpg"}) == 2, "start uses last line");
        check(start_index_from_history({}, {"/a.jpg"}) == 0, "start 0 empty pool");
    }

    // has_image_extension
    check(has_image_extension("/x/y.JPG"), "ext jpg upper");
    check(has_image_extension("/x/y.jxl"), "ext jxl");
    check(!has_image_extension("/x/y.txt"), "ext txt rejected");
    check(!has_image_extension("/x/noext"), "ext missing rejected");
    check(!has_image_extension("/x/.hidden"), "ext dotfile rejected");

    // conf parsing + enabled folders (mirrors wallcycle.conf semantics)
    {
        const char* text =
            "clock_enabled = True\n"
            "favorites_folder = ~/Pictures/favs\n"
            "\n"
            "[sources]\n"
            "src1 = True|folder|~/Pictures/walls\n"
            "src2 = False|folder|~/Pictures/disabled\n"
            "src3 = true|favorites|ignored\n"
            "bad-entry\n"
            "\n"
            "[filters]\n"
            "filter1 = True|Keep original|\n";
        auto conf = parse_conf_text(text);
        check(conf.top.count("clock_enabled") && conf.top.at("clock_enabled") == "True",
              "conf top value");
        check(conf.sources.count("src1"), "conf sources section");
        auto folders = enabled_folders(conf, "/home/tester");
        check(folders.size() == 2, "enabled folders count (disabled skipped)");
        if (folders.size() == 2) {
            check(folders[0] == "/home/tester/Pictures/walls", "folder kind expands ~");
            check(folders[1] == "/home/tester/Pictures/favs", "favorites kind uses top key");
        }
    }

    // expand_user tilde handling
    check(expand_user("~", "/home/tester") == "/home/tester", "expand bare ~");
    check(expand_user("~/a/b", "/home/tester") == "/home/tester/a/b", "expand ~/");
    check(expand_user("/abs/path", "/home/tester") == "/abs/path", "expand leaves abs");
    check(expand_user("rel/path", "/home/tester") == "rel/path", "expand leaves relative");

    // cache key: stable for same inputs, changes with mtime/size/dims
    {
        auto k1 = cache_key("/pics/a.png", 12345, 999, 1400, 860);
        auto k2 = cache_key("/pics/a.png", 12345, 999, 1400, 860);
        auto k3 = cache_key("/pics/a.png", 12345, 1000, 1400, 860);
        auto k4 = cache_key("/pics/a.png", 54321, 999, 1400, 860);
        auto k5 = cache_key("/pics/a.png", 12345, 999, 800, 450);
        check(!k1.empty() && k1 == k2, "cache key stable");
        check(k1 != k3, "cache key changes with mtime");
        check(k1 != k4, "cache key changes with size");
        check(k1 != k5, "cache key changes with thumb dims");
        check(k1.find('/') == std::string::npos, "cache key is a bare filename");
    }

    // signed_delta: shortest signed step between indices (wrapping)
    check(signed_delta(64, 1, 65) == 2, "signed_delta wraps forward");
    check(signed_delta(1, 64, 65) == -2, "signed_delta wraps backward");
    check(signed_delta(10, 10, 65) == 0, "signed_delta same index");
    check(signed_delta(3, 9, 65) == 6, "signed_delta plain forward");
    check(signed_delta(9, 3, 65) == -6, "signed_delta plain backward");
    check(signed_delta(0, 1, 0) == 0, "signed_delta empty pool");

    // NavReducer: rapid presses accumulate, never discarded.
    {
        NavReducer nav{65, 49, 0};
        nav.press(1); nav.press(1); nav.press(1); nav.press(1); nav.press(1);
        nav.press(-1); nav.press(-1);
        check(nav.net_delta == 3, "rapid 5R2L net is +3");
        check(nav.target_index() == 52, "rapid 5R2L target is start+3");
    }
    {
        // Segment 49->50 starts (net=+1). User presses L,L mid-slide:
        // net becomes -1 relative to base 49; reversing back to base
        // must preserve net so the picker then steps to 48.
        NavReducer nav{65, 49, 0};
        nav.press(1);            // start segment to 50
        nav.press(-1); nav.press(-1);
        check(nav.target_index() == 48, "mid-slide reversal target is base-1");
        nav.reversed_at_base();  // segment animates back to 49
        check(nav.base_index == 49 && nav.net_delta == -1 && nav.target_index() == 48,
              "reversed_at_base preserves net");
        nav.landed_at(48);       // follow-up segment lands on desired target
        check(nav.net_delta == 0 && nav.target_index() == 48, "landed_at settles net to 0");
    }
    {
        // Overshoot: base 49, net +5 (target 54), but the running segment
        // only lands on 50 first. Residual must remain +4 from 50.
        NavReducer nav{65, 49, 0};
        for (int i = 0; i < 5; ++i) nav.press(1);
        nav.landed_at(50);
        check(nav.base_index == 50 && nav.net_delta == 4 && nav.target_index() == 54,
              "landed_at keeps residual delta to desired target");
    }
    {
        NavReducer nav{65, 49, 0};
        nav.press(1); nav.press(-1);
        check(nav.net_delta == 0 && nav.target_index() == 49, "R then L returns to base");
    }
    {
        NavReducer nav{0, 0, 0};
        nav.press(1);
        check(nav.target_index() == 0, "empty pool target stays 0");
    }

    // --- search matching ---
    check(name_matches_query("/pics/lit-up-sky.png", ""), "search empty matches all");
    check(name_matches_query("/pics/lit-up-sky.png", "SKY"), "search case-insensitive");
    check(name_matches_query("/pics/lit-up-sky (1).png", "lit-up"), "search substring");
    check(name_matches_query("/pics/mountain-landscape-scenery.jpg", "mountain landscape"),
          "search multi-token matches hyphenated name");
    check(name_matches_query("/pics/mountain-landscape-scenery.jpg", "landscape mountain"),
          "search token order-independent");
    check(!name_matches_query("/pics/mountain-landscape-scenery.jpg", "mountain ocean"),
          "search fails when a token absent");
    check(!name_matches_query("/pics/backgrounds/cat.jpg", "backgrounds"),
          "search matches basename only, not folders");
    check(name_matches_query("/pics/cat.jpg", "  cat  "), "search query trimmed");
    check(name_matches_query("/pics/a.b.c.png", "b.c"), "search dots are literal");

    {
        std::vector<std::string> imgs = {"/p/alpha.jpg", "/p/beta-sky.jpg", "/p/gamma.jpg", "/p/delta-sky.png"};
        auto v = filter_indices(imgs, "sky");
        check(v.size() == 2 && v[0] == 1 && v[1] == 3, "filter_indices preserves order");
        check(filter_indices(imgs, "").size() == 4, "filter_indices empty query = all");
        check(filter_indices(imgs, "zzz").empty(), "filter_indices no matches empty");
        check(index_of(v, 3) == 1, "index_of finds position");
        check(index_of(v, 0) == -1, "index_of absent = -1");
    }

    // UTF-8 query editing helpers
    {
        std::string s = "caf\xc3\xa9";  // café
        pop_last_utf8_char(s);
        check(s == "caf", "pop_last_utf8_char multibyte");
        pop_last_utf8_char(s);
        check(s == "ca", "pop_last_utf8_char ascii");
        std::string empty;
        pop_last_utf8_char(empty);
        check(empty.empty(), "pop_last_utf8_char empty safe");
        std::string t;
        append_utf8_unichar(t, 'a');
        append_utf8_unichar(t, 0xE9);
        append_utf8_unichar(t, 0x1F600);
        check(t == std::string("a\xc3\xa9\xf0\x9f\x98\x80"), "append_utf8_unichar encodes 1/2/4-byte");
    }

    if (failures == 0) {
        std::printf("all logic tests passed\n");
        return 0;
    }
    std::fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
}
