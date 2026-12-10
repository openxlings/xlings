// xdesk's interactions, headless (design 2026-10-21 §8): the desktop under
// the Luban OS window, driven through its control -- input given as the
// window gives it, where to point read from its state -- and what it did
// read back from the state. Each test is one session and several scenes.
import xlings.test.support;
import luban.test.support.xdesk;
import luban.test.support.os;
import std;
import xlings.libs.json;
import xlings.platform;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace luban_os_e2e;

namespace {

const std::string kBlueTitle = "4040c0";   // the colour client's title is its colour; blue is the newest

// Three windows there, and none still on its way.
Json settled(const XdeskSession& d) {
    (void)d.until([](const Json& s) {
        if (s["windows"].size() != 3) return false;
        return std::ranges::all_of(s["windows"], [](const Json& w) { return w.contains("rect"); });
    }, std::chrono::seconds(20));
    return d.still();
}

Json press_drag(double x0, double y0, double x1, double y1, std::string button = "left") {
    Json steps = Json::array({Json{{"move", {x0, y0}}}, Json{{"button", button}, {"down", true}}});
    for (int k = 1; k <= 4; ++k) steps.push_back(Json{{"move", {x0 + (x1 - x0) * k / 4, y0 + (y1 - y0) * k / 4}}});
    steps.push_back(Json{{"button", button}, {"down", false}});
    return steps;
}

}  // namespace

// A stacked workspace: a window dragged far off keeps its title bar on the
// screen (§8.8); a maximized one covers the others, each gets a bookmark on
// it; pointing at one lights it, clicking it raises and focuses its window (§8.4).
Suite XdeskInteraction__StackedWindowsKeepTheirTitleBarsAndCoveredOnesAreBookmarked{"XdeskInteraction.StackedWindowsKeepTheirTitleBarsAndCoveredOnesAreBookmarked", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-BOUNDS"}, clause{"WUXIAN-BOOKMARKS"}, clause{"XDESK-HEADLESS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if (!app_binary()) skip((std::ostringstream{} << "no luban-os beside the xlings under test").str());
    if (!xdesk_binary()) skip((std::ostringstream{} << "no xdesk beside luban-os (mcpp build -p xdesk-app)").str());
    auto home = tk::Home::isolated("xdesk-stacked");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    tk::write_file(home.root() / ".config" / "xdesk" / "wuxian.json", R"({"wuxian": 1, "workspaces": [{"id": 1, "rule": "stack"}]})");
    XdeskSession d(home, "classic");
    expect(fatal(static_cast<bool>(d.ready())));
    auto s = settled(d);
    expect(fatal(static_cast<bool>(s.is_object()))) << d.last_failure;
    expect(fatal(eq(s["windows"].size(), 3u))) << s.dump();
    const double out_w = s["output"]["size"][0].get<double>();
    // The newest (blue) by its title bar, far up and to the left.
    expect(fatal(static_cast<bool>(window_titled(s, kBlueTitle).is_object()))) << s["windows"].dump();
    auto blue = rect_of(window_titled(s, kBlueTitle));
    expect(fatal(static_cast<bool>(d.input(press_drag(blue[0] + 40, blue[1] + 8, -2000, -2000)))));
    s = d.still();
    expect(fatal(static_cast<bool>(window_titled(s, kBlueTitle).is_object()))) << s.dump().substr(0, 600) << "\n" << d.last_failure;   // not finish(): a message is evaluated whether or not the check holds
    blue = rect_of(window_titled(s, kBlueTitle));
    expect(ge(blue[1], 30)) << "not above the top, nor under the status bar";
    expect(ge(blue[0] + blue[2], std::min(64.0, blue[2] / 4) - 1)) << "some of its title bar on the output";
    // And far down and to the right.
    expect(fatal(static_cast<bool>(d.input(press_drag(blue[0] + 40, blue[1] + 8, 9000, 9000))))) << d.last_failure;
    s = d.still();
    blue = rect_of(window_titled(s, kBlueTitle));
    expect(le(blue[0], out_w - std::min(64.0, blue[2] / 4) + 1));
    expect(le(blue[1], s["output"]["size"][1].get<double>() - 26 + 1));
    // Maximized: the two others under it, each a bookmark on it.
    // (Taken to an edge, it may have been maximized already: the edge's snap.)
    if (rect_of(window_titled(d.still(), kBlueTitle))[2] < out_w - 20) expect(fatal(static_cast<bool>(d.key("Super+f"))));
    s = d.until([](const Json& j) { return j["bookmarks"].size() == 2; });
    expect(fatal(eq(s["bookmarks"].size(), 2u))) << s["windows"].dump();
    const auto tab = s["bookmarks"][1]["tab"];
    const double tx = tab[0].get<double>() + tab[2].get<double>() / 2, ty = tab[1].get<double>() + tab[3].get<double>() / 2;
    expect(fatal(static_cast<bool>(d.move(tx, ty))));
    s = d.still();
    expect(static_cast<bool>(s["bookmarks"][1].value("lit", false))) << "pointed at: lit";
    const double chosen = s["bookmarks"][1]["window"].get<double>();
    expect(fatal(static_cast<bool>(d.click(tx, ty))));
    s = d.until([&](const Json& j) {
        return std::ranges::any_of(j["windows"], [&](const Json& w) { return w.value("focused", false) && w["id"].get<double>() == chosen; });
    });
    expect(static_cast<bool>(std::ranges::any_of(s["windows"], [&](const Json& w) { return w.value("focused", false) && w["id"].get<double>() == chosen; })))
        << s["windows"].dump();
    const auto run = d.finish();
    expect(eq(run.exit_code, 0)) << run.transcript();
}};

// The WuXian view (§8.5-§8.7): a free window's border resizes it; a
// double-click on its title bar collapses it to the title bar and back;
// zoomed far out a window is a picture, moved by any part of it.
Suite XdeskInteraction__AFreeWindowResizesCollapsesAndMovesAsAPicture{"XdeskInteraction.AFreeWindowResizesCollapsesAndMovesAsAPicture", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-WUXIAN-REACH"}, clause{"WUXIAN-COLLAPSE"}, clause{"XDESK-HEADLESS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if (!app_binary()) skip((std::ostringstream{} << "no luban-os beside the xlings under test").str());
    if (!xdesk_binary()) skip((std::ostringstream{} << "no xdesk beside luban-os (mcpp build -p xdesk-app)").str());
    auto home = tk::Home::isolated("xdesk-free");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    XdeskSession d(home, "classic");
    expect(fatal(static_cast<bool>(d.ready())));
    auto s = settled(d);
    expect(fatal(eq(s["windows"].size(), 3u)));
    // The focused one (blue, the newest) onto the plane, then the WuXian view.
    expect(fatal(static_cast<bool>(d.key("Super+Shift+0"))));
    expect(fatal(static_cast<bool>(d.key("Super+o"))));
    s = d.until([](const Json& j) {
        const auto b = window_titled(j, kBlueTitle);
        return j["view"] == "wuxian" && b.is_object() && b.value("workspace", -1) == 0;
    });
    s = d.still();
    auto blue = rect_of(window_titled(s, kBlueTitle));
    expect(fatal(eq(s["view"], "wuxian")));
    // At 100 %, in the middle of the view: its borders within reach.
    expect(fatal(static_cast<bool>(d.key("Super+0"))));
    s = d.until([](const Json& j) { return j["camera"]["zoom"].get<double>() >= 0.99; });
    s = d.still();
    blue = rect_of(window_titled(s, kBlueTitle));
    // Its right border, 6 screen pixels: pressed there, a resize.
    expect(fatal(static_cast<bool>(d.input(Json::array({Json{{"move", {blue[0] + blue[2] - 3, blue[1] + blue[3] / 2}}}, Json{{"button", "left"}, {"down", true}}})))));
    {
        const auto pressed = d.state();
        expect(fatal(static_cast<bool>(d.input(Json::array({Json{{"button", "left"}, {"down", false}}})))));
        expect(eq(pressed["drag"], "resize")) << pressed["pointer"].dump() << " " << window_titled(pressed, kBlueTitle).dump() << d.ask(Json{{"telemetry", "recent 6"}}).dump();
    }
    // Dragged 80 to the right.
    expect(fatal(static_cast<bool>(d.input(press_drag(blue[0] + blue[2] - 3, blue[1] + blue[3] / 2, blue[0] + blue[2] - 3 + 80, blue[1] + blue[3] / 2)))));
    s = d.still();
    const auto wider = rect_of(window_titled(s, kBlueTitle));
    expect(near(wider[2], blue[2] + 80, 3)) << "its border resized it\n" << s["camera"].dump() << "\n" << s["windows"].dump();
    expect(near(wider[0], blue[0], 1));
    // Twice on its title bar: collapsed to it; twice again: back.
    const double tx = wider[0] + wider[2] / 2, ty = wider[1] + 6;
    expect(fatal(static_cast<bool>(d.click(tx, ty, 2))));
    s = d.until([](const Json& j) { return window_titled(j, kBlueTitle).value("collapsed", false); });
    auto c = window_titled(s, kBlueTitle);
    expect(fatal(static_cast<bool>(c.value("collapsed", false)))) << c.dump();
    expect(lt(rect_of(c)[3], 40)) << "its title bar only";
    expect(fatal(static_cast<bool>(d.click(tx, ty, 2))));
    s = d.until([](const Json& j) { return !window_titled(j, kBlueTitle).value("collapsed", true); });
    expect(near(rect_of(window_titled(s, kBlueTitle))[3], wider[3], 1));
    // Zoomed far out: pictures; the middle of one moves it.
    for (int k = 0; k < 12 && s["camera"]["zoom"].get<double>() >= 0.45; ++k) {
        expect(fatal(static_cast<bool>(d.key("Super+minus"))));
        s = d.still();
    }
    expect(fatal(lt(s["camera"]["zoom"].get<double>(), 0.5)));
    blue = rect_of(window_titled(s, kBlueTitle));
    const double cx = blue[0] + blue[2] / 2, cy = blue[1] + blue[3] / 2;
    expect(fatal(static_cast<bool>(d.input(press_drag(cx, cy, cx + 60, cy + 40)))));
    s = d.still();
    const auto moved = rect_of(window_titled(s, kBlueTitle));
    expect(near(moved[0], blue[0] + 60, 3));
    expect(near(moved[1], blue[1] + 40, 3));
    const auto run = d.finish();
    expect(eq(run.exit_code, 0)) << run.transcript();
}};

// The minimap (§8.9): clicking a workspace there puts it in the middle of
// the view; dragging the view's box pans; dragging a free window there moves it.
Suite XdeskInteraction__TheMinimapCentresPansAndMoves{"XdeskInteraction.TheMinimapCentresPansAndMoves", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-MINIMAP"}, clause{"XDESK-HEADLESS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if (!app_binary()) skip((std::ostringstream{} << "no luban-os beside the xlings under test").str());
    if (!xdesk_binary()) skip((std::ostringstream{} << "no xdesk beside luban-os (mcpp build -p xdesk-app)").str());
    auto home = tk::Home::isolated("xdesk-minimap");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    XdeskSession d(home, "classic");
    expect(fatal(static_cast<bool>(d.ready())));
    auto s = settled(d);
    expect(fatal(static_cast<bool>(d.key("Super+Shift+0"))));
    expect(fatal(static_cast<bool>(d.key("Super+o"))));
    // Zoomed in until the plane holds more than the view: the minimap shows.
    for (int k = 0; k < 20; ++k) {
        s = d.still();
        if (s.contains("minimap")) break;
        expect(fatal(static_cast<bool>(d.key("Super+equal"))));
    }
    expect(fatal(static_cast<bool>(s.contains("minimap")))) << s["camera"].dump();
    auto pixel = [&](const Json& st, double wx, double wy) {
        const auto& m = st["minimap"];
        const double pp = m["per_pixel"].get<double>();
        return std::pair{m["rect"][0].get<double>() + (wx - m["origin"][0].get<double>()) / pp,
                         m["rect"][1].get<double>() + (wy - m["origin"][1].get<double>()) / pp};
    };
    // The view's box dragged by its edge: the camera moves by what the box moved, in the world.
    const auto& view = s["minimap"]["view"];
    const auto at = s["camera"]["at"];
    const double pp = s["minimap"]["per_pixel"].get<double>();
    const auto [ex, ey] = pixel(s, view[0].get<double>(), view[1].get<double>() + view[3].get<double>() / 2);
    expect(fatal(static_cast<bool>(d.input(press_drag(ex, ey, ex + 12, ey + 8)))));
    s = d.still();
    expect(near(s["camera"]["at"][0].get<double>() - at[0].get<double>(), 12 * pp, 2 * pp)) << s["camera"].dump();
    expect(near(s["camera"]["at"][1].get<double>() - at[1].get<double>(), 8 * pp, 2 * pp)) << s["camera"].dump();
    // A workspace clicked there: in the middle of the view.
    const auto frame = s["workspaces"][0]["frame"];
    expect(fatal(static_cast<bool>(frame.is_array())));
    const auto cam = s["camera"];
    const double zoom = cam["zoom"].get<double>();
    // The workspace's centre on the plane, from its frame on the screen.
    const double top = 30;   // the status bar
    const double wcx = cam["at"][0].get<double>() + (frame[0].get<double>() + frame[2].get<double>() / 2) / zoom;
    const double wcy = cam["at"][1].get<double>() + (frame[1].get<double>() - top + frame[3].get<double>() / 2) / zoom;
    const auto [px, py] = pixel(s, wcx, wcy);
    expect(fatal(static_cast<bool>(d.click(px, py))));
    s = d.still();
    const auto f2 = s["workspaces"][0]["frame"];
    const double out_w = s["output"]["size"][0].get<double>(), out_h = s["output"]["size"][1].get<double>();
    expect(near(f2[0].get<double>() + f2[2].get<double>() / 2, out_w / 2, out_w * 0.1)) << "in the middle across";
    expect(near(f2[1].get<double>() + f2[3].get<double>() / 2, top + (out_h - top) / 2, out_h * 0.1)) << "and down";
    const auto run = d.finish();
    expect(eq(run.exit_code, 0)) << run.transcript();
}};

// The keys (design 2026-10-20 §12.2): in a tiled workspace the focus goes
// each way, a window moves, joins a column and leaves it, takes its column's
// widths, maximizes, goes full screen and floats; workspaces are made, gone
// to, and a window sent between them.
Suite XdeskInteraction__TheKeysMoveTheFocusTheWindowsAndTheWorkspaces{"XdeskInteraction.TheKeysMoveTheFocusTheWindowsAndTheWorkspaces", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-KEYS"}, clause{"XDESK-HEADLESS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if (!app_binary()) skip((std::ostringstream{} << "no luban-os beside the xlings under test").str());
    if (!xdesk_binary()) skip((std::ostringstream{} << "no xdesk beside luban-os (mcpp build -p xdesk-app)").str());
    auto home = tk::Home::isolated("xdesk-keys");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    XdeskSession d(home, "classic");
    expect(fatal(static_cast<bool>(d.ready())));
    auto s = settled(d);
    expect(fatal(eq(s["windows"].size(), 3u)));
    const double out_w = s["output"]["size"][0].get<double>();
    auto focused = [](const Json& j) {
        for (const auto& w : j["windows"])
            if (w.value("focused", false)) return w;
        return Json();
    };
    auto key = [&](std::string chord) {
        expect(static_cast<bool>(d.key(chord))) << chord;
        s = d.still();
        return focused(s);
    };
    expect(eq(focused(s)["title"], kBlueTitle)) << "the newest has the focus";
    expect(eq(key("Super+Left")["title"], "40c040")) << "the focus to the left";
    expect(eq(key("Super+Right")["title"], kBlueTitle));
    // Into the column on its left, and out again.
    auto in = key("Super+bracketleft");
    const auto green = window_titled(s, "40c040");
    expect(near(rect_of(in)[0], rect_of(green)[0], 1)) << "one column: the same left edge";
    expect(gt(rect_of(in)[1], rect_of(green)[1])) << "under it";
    auto out = key("Super+bracketright");
    expect(gt(rect_of(out)[0], rect_of(window_titled(s, "40c040"))[0])) << "a column of its own again";
    // Its column's width: another of the widths.
    const double before = rect_of(out)[2];
    expect(ne(rect_of(key("Super+r"))[2], before));
    // Maximized and back; full screen and back; floating and back.
    const double width = rect_of(focused(s))[2];
    expect(gt(rect_of(key("Super+f"))[2], out_w - 20)) << "maximized: the whole width";
    expect(near(rect_of(key("Super+f"))[2], width, 1)) << "and back";
    auto f = key("Super+Shift+f");
    expect(static_cast<bool>(f.value("fullscreen", false)));
    expect(eq(rect_of(f)[1], 0)) << "over the status bar too";
    expect(!static_cast<bool>(key("Super+Shift+f").value("fullscreen", true)));
    expect(static_cast<bool>(key("Super+Shift+space").value("floating", false)));
    expect(!static_cast<bool>(key("Super+Shift+space").value("floating", true)));
    // Workspace 2: made by going to it; the window sent there; back to 1.
    (void)key("Super+2");
    auto current = [&] {
        for (const auto& w : s["workspaces"])
            if (w.value("current", false)) return w["id"].get<int>();
        return 0;
    };
    expect(eq(current(), 2));
    expect(eq(s["workspaces"].size(), 2u));
    (void)key("Super+1");
    expect(eq(current(), 1));
    (void)key("Super+Shift+2");
    expect(!static_cast<bool>(window_titled(s, kBlueTitle).contains("rect"))) << "sent away: not in 1";
    (void)key("Super+2");
    expect(eq(window_titled(s, kBlueTitle).value("workspace", 0), 2)) << "in 2";
    const auto run = d.finish();
    expect(eq(run.exit_code, 0)) << run.transcript();
}};

// The WuXian view's gestures (design 2026-10-20 WuXian §3): a workspace
// moved by its label and scaled by its corner; the background dragged pans;
// Super and the wheel zoom about the pointer.
Suite XdeskInteraction__InTheWuXianViewWorkspacesMoveAndScaleAndTheViewPansAndZooms{"XdeskInteraction.InTheWuXianViewWorkspacesMoveAndScaleAndTheViewPansAndZooms", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"WUXIAN-WORKSPACES"}, clause{"WUXIAN-VIEWS"}, clause{"XDESK-HEADLESS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if (!app_binary()) skip((std::ostringstream{} << "no luban-os beside the xlings under test").str());
    if (!xdesk_binary()) skip((std::ostringstream{} << "no xdesk beside luban-os (mcpp build -p xdesk-app)").str());
    auto home = tk::Home::isolated("xdesk-wuxian");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    XdeskSession d(home, "classic");
    expect(fatal(static_cast<bool>(d.ready())));
    auto s = settled(d);
    expect(fatal(static_cast<bool>(d.key("Super+o"))));
    s = d.until([](const Json& j) { return j["view"] == "wuxian"; });
    s = d.still();
    auto frame = [&] {
        const auto& f = s["workspaces"][0]["frame"];
        return std::array<double, 4>{f[0].get<double>(), f[1].get<double>(), f[2].get<double>(), f[3].get<double>()};
    };
    auto f0 = frame();
    // Its label, above its top-left: dragged 50 right and 30 down, the frame with it.
    expect(fatal(static_cast<bool>(d.input(press_drag(f0[0] + 12, f0[1] - 14, f0[0] + 62, f0[1] + 16)))));
    s = d.still();
    auto f1 = frame();
    expect(near(f1[0] - f0[0], 50, 2));
    expect(near(f1[1] - f0[1], 30, 2));
    // Its corner: dragged inwards, smaller.
    expect(fatal(static_cast<bool>(d.input(press_drag(f1[0] + f1[2] - 4, f1[1] + f1[3] - 4, f1[0] + f1[2] * 0.7, f1[1] + f1[3] * 0.7)))));
    s = d.still();
    auto f2 = frame();
    expect(lt(f2[2], f1[2] * 0.9)) << "scaled by its corner";
    // The background (outside every workspace): dragged, the view pans.
    const auto cam = s["camera"];
    const double bx = f2[0] + f2[2] + 40, by = f2[1] + f2[3] + 40;
    expect(fatal(static_cast<bool>(d.input(press_drag(bx, by, bx - 100, by - 50)))));
    s = d.still();
    expect(near((s["camera"]["at"][0].get<double>() - cam["at"][0].get<double>()) * cam["zoom"].get<double>(), 100, 2));
    // Super and the wheel: zoomed about the pointer.
    const double z0 = s["camera"]["zoom"].get<double>();
    expect(fatal(static_cast<bool>(d.input(Json::array({Json{{"move", {400, 300}}}, Json{{"keydown", "Super"}}, Json{{"wheel", {0, 1}}},
                                     Json{{"keyup", "Super"}}})))));
    s = d.still();
    expect(near(s["camera"]["zoom"].get<double>(), z0 * 1.1, 1e-6));
    const auto run = d.finish();
    expect(eq(run.exit_code, 0)) << run.transcript();
}};

// The tour (design 2026-10-21 §8.1): the first session gives it; doing a
// step goes on to the next, a step may be skipped, the tour ended -- and it
// is given once (the state keeps that); the launcher gives it again.
Suite XdeskInteraction__TheFirstSessionGivesTheTourOnceStepsDoneByDoingThem{"XdeskInteraction.TheFirstSessionGivesTheTourOnceStepsDoneByDoingThem", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"XDESK-TOUR"}, clause{"XDESK-HEADLESS"}, only{mcpplibs::mtest::platform::linux}, cap::xlings_bin, [] {
    if (!app_binary()) skip((std::ostringstream{} << "no luban-os beside the xlings under test").str());
    if (!xdesk_binary()) skip((std::ostringstream{} << "no xdesk beside luban-os (mcpp build -p xdesk-app)").str());
    auto home = tk::Home::isolated("xdesk-tour");
    expect(fatal(eq(home.xlings({"self", "init"}).exit_code, 0)));
    {
        XdeskSession d(home, "classic", {}, true);
        expect(fatal(static_cast<bool>(d.ready())));
        auto s = settled(d);
        expect(fatal(static_cast<bool>(s.contains("tour")))) << "the first session gives the tour";
        expect(eq(s["tour"]["step"], 0));
        // Step 1, done by doing it: Super alone, the applications.
        expect(fatal(static_cast<bool>(d.input(Json::array({Json{{"keydown", "Super"}}, Json{{"keyup", "Super"}}})))));
        s = d.until([](const Json& j) { return j.contains("tour") && j["tour"]["step"] == 1; });
        expect(eq(s["tour"]["step"], 1));
        (void)d.key("Escape");   // the launcher closed
        // Skipped, then ended: given, and kept so.
        expect(static_cast<bool>(d.ask(Json{{"tour", "skip"}}).value("ok", false)));
        expect(eq(d.state()["tour"]["step"], 2));
        expect(static_cast<bool>(d.ask(Json{{"tour", "end"}}).value("ok", false)));
        s = d.state();
        expect(!static_cast<bool>(s.contains("tour")));
        expect(static_cast<bool>(s.value("toured", false)));
        expect(eq(d.finish().exit_code, 0));
    }
    // The next session: no tour; asked for, there again.
    XdeskSession d(home, "classic", {}, true);
    expect(fatal(static_cast<bool>(d.ready())));
    auto s = settled(d);
    expect(!static_cast<bool>(s.contains("tour"))) << "given once";
    expect(static_cast<bool>(d.ask(Json{{"tour", "start"}}).value("ok", false)));
    expect(eq(d.state()["tour"]["step"], 0));
    expect(eq(d.finish().exit_code, 0));
}};
