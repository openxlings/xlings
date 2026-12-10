// Luban's desktop subsystem (Luban OS architecture design §9, §14): a
// terminal's screen from the bytes a program writes, the keys it is sent, and
// opensal's wire -- a surface's frames and events across an address space.
import xlings.test.support;
import std;
import opensal;
import opensal.wire;
import openhal.audio;
import xdesk.term;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace term = xdesk::term;
namespace wire = opensal::wire;

namespace {
std::string row(const term::Screen& s, int r) {
    std::string out;
    for (int c = 0; c < s.cols(); ++c) {
        const auto& cell = s.at(r, c);
        if (cell.continuation) continue;
        const char32_t ch = cell.ch;
        if (ch < 0x80) out += static_cast<char>(ch);
        else out += '?';
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}
}  // namespace

Suite LubanTerm__AShellsOutputLandsWhereItShould{"LubanTerm.AShellsOutputLandsWhereItShould", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-TERM"}, [] {
    term::Screen s(4, 10);
    s.feed("hello\r\nwor");
    s.feed("ld");   // a sequence cut anywhere is the same
    expect(eq(row(s, 0), "hello"));
    expect(eq(row(s, 1), "world"));
    expect(eq(s.cursor_row(), 1));
    expect(eq(s.cursor_col(), 5));
    s.feed("\x1b[1;1H\x1b[2K");
    expect(eq(row(s, 0), ""));
    s.feed("\x1b[31mred\x1b[0m");
    expect(eq(s.at(0, 0).fg.kind, term::Color::Kind::Indexed));
    expect(eq(s.at(0, 0).fg.value, 1u));
    expect(eq(s.at(0, 3).fg.kind, term::Color::Kind::Default));
    s.feed("\x1b[38;2;10;20;30mX");
    expect(eq(s.at(0, 3).fg.value, 0x0A141Eu));
    expect(eq(s.unhandled, 0u));
}};

Suite LubanTerm__ItAnswersWhatAShellAsksAndScrollsIntoHistory{"LubanTerm.ItAnswersWhatAShellAsksAndScrollsIntoHistory", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-TERM"}, [] {
    term::Screen s(3, 20);
    s.feed("a\r\nb\r\nc\r\n\x1b[6n");
    expect(eq(s.take_replies(), "\x1b[3;1R")) << "the cursor position report";
    expect(eq(s.scrollback(), 1u));
    expect(eq(row(s, 0), "b"));
    s.feed("\x1b[c");
    expect(!static_cast<bool>(s.take_replies().empty())) << "device attributes";
    // The alternate screen comes back to what was there.
    s.feed("\x1b[?1049hfull screen\x1b[?1049l");
    expect(!static_cast<bool>(s.alternate()));
    expect(eq(row(s, 0), "b"));
    s.feed("\x1b]0;my title\x07\x1b[?2004h");
    expect(eq(s.title(), "my title"));
    expect(static_cast<bool>(s.bracketed_paste()));
}};

Suite LubanTerm__AWideCharacterTakesTwoColumnsAndAResizeKeepsTheCursorsLine{"LubanTerm.AWideCharacterTakesTwoColumnsAndAResizeKeepsTheCursorsLine", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-TERM"}, [] {
    term::Screen s(5, 8);
    s.feed("\xe4\xb8\xad" "a");   // 中 a
    expect(eq(s.at(0, 0).ch, U'中'));
    expect(static_cast<bool>(s.at(0, 1).continuation));
    expect(eq(s.at(0, 2).ch, U'a'));
    s.feed("\r\n\r\n\r\n\r\nlast");
    s.resize(2, 8);
    expect(eq(row(s, 1), "last")) << "the prompt stays on screen";
    expect(eq(term::width(U'中'), 2));
    expect(eq(term::width(U'́'), 0));
}};

Suite LubanTerm__AMarkedSequenceIsNotThePlainOneOfTheSameFinal{"LubanTerm.AMarkedSequenceIsNotThePlainOneOfTheSameFinal", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-TERM"}, [] {
    // What fish 4.8.1 writes when it starts (recorded from a pty), after a
    // welcome: its first `CSI ? u` asks for the kitty keyboard flags and was
    // taken for `CSI u`, restoring the cursor to the top over the welcome.
    term::Screen s(6, 40);
    s.feed("welcome 1\r\nwelcome 2\r\n");
    s.feed("\x1b[?u\x1b[>0q\x1b]11;?\x1b\\\x1b[?1049h\x1bP+q696e646e\x1b\\\x1b[?1049l\x1b[0c");
    s.feed("Welcome to fish\r\n\x1b[6n\x1b[0c\x1b[?2004h\x1b[>4;1m> ");
    expect(eq(row(s, 0), "welcome 1"));
    expect(eq(row(s, 1), "welcome 2"));
    expect(eq(row(s, 2), "Welcome to fish"));
    expect(eq(row(s, 3), ">"));
    expect(eq(s.unhandled, 0u));
    // Asked of a marked sequence, the marked answer; the plain ones as before.
    (void)s.take_replies();
    s.feed("\x1b[?6n");
    expect(eq(s.take_replies(), "\x1b[?4;3R"));
    s.feed("\x1b[2;5H\x1b[s\x1b[1;1H\x1b[u");
    expect(eq(s.cursor_row(), 1)) << "CSI s / CSI u still save and restore";
    expect(eq(s.cursor_col(), 4));
    s.feed("\x1b[>1u\x1b[<u\x1b[=1;1u");
    expect(eq(s.cursor_row(), 1)) << "the kitty keyboard push, pop and set move nothing";
    expect(eq(s.unhandled, 0u));
}};

Suite LubanTerm__KeysAreSentAsXtermSendsThem{"LubanTerm.KeysAreSentAsXtermSendsThem", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-TERM"}, [] {
    expect(eq(term::encode_key("Up", 0, false), "\x1b[A"));
    expect(eq(term::encode_key("Up", 0, true), "\x1bOA"));
    expect(eq(term::encode_key("Right", 2, false), "\x1b[1;5C")) << "ctrl";
    expect(eq(term::encode_key("c", 2, false), "\x03"));
    expect(eq(term::encode_key("F5", 0, false), "\x1b[15~"));
    expect(eq(term::encode_key("Backspace", 0, false), "\x7f"));
    expect(eq(term::encode_paste("ls", true), "\x1b[200~ls\x1b[201~"));
}};

Suite LubanTerm__AMouseReportIsXtermsInBothEncodings{"LubanTerm.AMouseReportIsXtermsInBothEncodings", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-CONSOLE-MOUSE"}, [] {
    using term::MouseEvent;
    // SGR: the button, 1-based column and row, M pressed and m let go.
    expect(eq(term::encode_mouse(MouseEvent::Press, 0, 2, 5, 0, true), "\x1b[<0;6;3M"));
    expect(eq(term::encode_mouse(MouseEvent::Release, 2, 2, 5, 0, true), "\x1b[<2;6;3m"));
    expect(eq(term::encode_mouse(MouseEvent::Motion, 0, 0, 0, 0, true), "\x1b[<32;1;1M"));
    expect(eq(term::encode_mouse(MouseEvent::Motion, -1, 0, 0, 0, true), "\x1b[<35;1;1M")) << "moving, no button";
    expect(eq(term::encode_mouse(MouseEvent::WheelUp, 0, 0, 0, 0, true), "\x1b[<64;1;1M"));
    // Modifiers: Shift 4, Meta 8, Control 16.
    expect(eq(term::encode_mouse(MouseEvent::Press, 1, 0, 0, opensal::Ctrl | opensal::Shift, true), "\x1b[<21;1;1M"));
    // X10: 32 + each, a release without its button; nothing past column 222.
    expect(eq(term::encode_mouse(MouseEvent::Press, 0, 2, 5, 0, false), "\x1b[M &#"));
    expect(eq(term::encode_mouse(MouseEvent::Release, 0, 2, 5, 0, false), "\x1b[M#&#"));
    expect(eq(term::encode_mouse(MouseEvent::Press, 0, 0, 300, 0, false), ""));
}};

Suite OpensalWire__FramesAndEventsCrossTheBoundaryWhole{"OpensalWire.FramesAndEventsCrossTheBoundaryWhole", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WIRE"}, [] {
    std::vector<std::byte> px(4 * 4 * 4);
    for (std::size_t i = 0; i < px.size(); ++i) px[i] = std::byte(i);
    const opensal::Pixels surface{{4, 4}, 16, px};
    const auto f = wire::encode_frame(surface, {1, 1, 2, 2});
    const auto k = wire::encode('E', wire::encode_event(opensal::Key{true, 0x61, opensal::Ctrl, false}));
    const auto t = wire::encode('E', wire::encode_event(opensal::TextCommit{"中文 text"}));
    wire::Decoder d;
    for (char ch : f + k + t) d.feed(std::string_view(&ch, 1));
    auto m1 = d.next();
    expect(fatal(static_cast<bool>(m1 && *m1)));
    expect(eq((*m1)->kind, 'f'));
    auto frame = wire::decode_frame((*m1)->payload);
    expect(fatal(static_cast<bool>(frame)));
    expect(eq(frame->first.rect.width, 2u));
    expect(eq(static_cast<unsigned char>(frame->second[0]), 16 + 4)) << "row 1, column 1";
    auto m2 = d.next();
    expect(fatal(static_cast<bool>(m2 && *m2)));
    auto key = wire::decode_event((*m2)->payload);
    expect(fatal(static_cast<bool>(key)));
    expect(eq(std::get<opensal::Key>(*key).keysym, 0x61u));
    auto m3 = d.next();
    expect(fatal(static_cast<bool>(m3 && *m3)));
    expect(eq(std::get<opensal::TextCommit>(*wire::decode_event((*m3)->payload)).text, "中文 text"));
    expect(!static_cast<bool>(wire::decode_frame("1 1 2 2 8\nshort"))) << "rows shorter than the rectangle";
    expect(!static_cast<bool>(wire::decode_event("key 1 x 0 0")));
}};

// opensal 0.6 Compressed: a frame's rows as one LZ4 block -- a desktop's
// frame (runs of one colour) much shorter, decompressed to exactly what was
// sent; noise is sent as 'f'; a damaged block is refused, never half-read.
Suite OpensalWire__ACompressedFrameIsShorterAndComesBackExactly{"OpensalWire.ACompressedFrameIsShorterAndComesBackExactly", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"OPENSAL-COMPRESSED"}, [] {
    // 1080p-ish: a background, a window, text-like stripes.
    const std::uint32_t w = 640, h = 360;
    std::vector<std::byte> px(std::size_t(w) * h * 4);
    for (std::uint32_t y = 0; y < h; ++y)
        for (std::uint32_t x = 0; x < w; ++x) {
            auto* p = px.data() + (std::size_t(y) * w + x) * 4;
            const bool window = x > 100 && x < 500 && y > 50 && y < 300;
            const bool stripe = window && (y % 16 < 2) && (x % 7 != 0);
            p[0] = std::byte(window ? (stripe ? 0x20 : 0xf0) : 0x25);
            p[1] = std::byte(window ? (stripe ? 0x20 : 0xf0) : 0x1e);
            p[2] = std::byte(window ? (stripe ? 0x20 : 0xf0) : 0x1b);
            p[3] = std::byte(0xff);
        }
    const opensal::Pixels surface{{w, h}, w * 4, px};
    const auto f = wire::encode_frame(surface, {0, 0, w, h});
    const auto z = wire::encode_compressed(std::string_view(f).substr(5));
    expect(fatal(static_cast<bool>(z.has_value())));
    expect(lt(z->size() * 10, f.size())) << "a desktop's frame: less than a tenth";
    const auto back = wire::decode_compressed(*z);
    expect(fatal(static_cast<bool>(back.has_value())));
    expect(static_cast<bool>(*back == std::string_view(f).substr(5))) << "exactly the frame";
    // Over the wire as a 'z' message.
    wire::Decoder d;
    d.feed(wire::encode('z', *z));
    auto m = d.next();
    expect(fatal(static_cast<bool>(m && *m)));
    expect(eq((*m)->kind, 'z'));
    // Noise does not get shorter: sent as it is.
    std::mt19937 rng(7);
    std::string noise(4096, '\0');
    for (auto& c : noise) c = static_cast<char>(rng());
    expect(!static_cast<bool>(wire::encode_compressed("0 0 32 32 128\n" + noise).has_value()));
    // A block cut short, or claiming another size: refused.
    expect(!static_cast<bool>(wire::decode_compressed(z->substr(0, z->size() - 3)).has_value()));
    expect(!static_cast<bool>(wire::lz4_decompress(wire::lz4_compress(std::string(1000, 'a')), 999).has_value()));
    expect(eq(*wire::lz4_decompress(wire::lz4_compress(std::string(1000, 'a')), 1000), std::string(1000, 'a')));
    expect(eq(*wire::lz4_decompress(wire::lz4_compress("short"), 5), "short"));
    expect(eq(*wire::lz4_decompress(wire::lz4_compress(""), 0), ""));
}};

Suite OpensalWire__AShellsListsAndRequestsCrossWhole{"OpensalWire.AShellsListsAndRequestsCrossWhole", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WIRE"}, clause{"LUBAN-DESKTOP-SHELL"}, [] {
    // Windows and applications, each list whole; a tab or a line break in a
    // name does not cut it.
    const std::vector<opensal::Window> windows{{.id = 7, .app_id = "foot", .title = "~/src\tbuild", .focused = true},
                                               {.id = 9, .app_id = "", .title = "", .minimized = true}};
    auto back = wire::decode_windows(wire::encode_windows(windows));
    expect(fatal(static_cast<bool>(back)));
    expect(fatal(eq(back->size(), 2u)));
    expect(eq((*back)[0].title, "~/src build"));
    expect(static_cast<bool>((*back)[0].focused));
    expect(static_cast<bool>((*back)[1].minimized));
    expect(eq((*back)[1].id, 9u));
    expect(static_cast<bool>(wire::decode_windows("")->empty())) << "no windows is a list too";
    expect(!static_cast<bool>(wire::decode_windows("7\t1\tfoot\n"))) << "a short line";
    const std::vector<opensal::Application> apps{{"foot", "Foot 终端"}, {"org.example.Editor", "Editor"}};
    expect(eq(*wire::decode_applications(wire::encode_applications(apps)), apps));
    expect(!static_cast<bool>(wire::decode_applications("\tnameless id\n")));
    // What the provider asks of its consumer.
    auto launch = wire::decode_event(wire::encode_event(opensal::Launch{"org.example.Editor"}));
    expect(fatal(static_cast<bool>(launch)));
    expect(eq(std::get<opensal::Launch>(*launch).app, "org.example.Editor"));
    auto activate = wire::decode_event(wire::encode_event(opensal::Activate{9}));
    expect(fatal(static_cast<bool>(activate)));
    expect(eq(std::get<opensal::Activate>(*activate).window, 9u));
    expect(!static_cast<bool>(wire::decode_event("activate x")));
}};

// A display's role (opensal 0.4 Displays; design 2026-10-20 §11).
Suite OpensalWire__ADisplaysRoleCrossesWhole{"OpensalWire.ADisplaysRoleCrossesWhole", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WIRE"}, clause{"LUBAN-DISPLAYS"}, [] {
    const opensal::DisplayRole mirror{.number = 2, .kind = opensal::DisplayRole::Kind::mirror, .of = 1, .size = {1600, 900}};
    expect(eq(wire::encode_display(mirror), "2 mirror 1 1600 900"));
    expect(eq(wire::decode_display("2 mirror 1 1600 900"), mirror));
    expect(eq(wire::decode_display("1 primary"), opensal::DisplayRole{}));
    expect(!static_cast<bool>(wire::decode_display("0 primary"))) << "displays count from 1";
    expect(!static_cast<bool>(wire::decode_display("2 mirror 1 0 900"))) << "a mirror of nothing";
    // An extending display (0.7): an output of its own at x, y on the screen.
    const opensal::DisplayRole extend{.number = 3, .kind = opensal::DisplayRole::Kind::extend, .x = 1024, .y = 0};
    expect(eq(wire::encode_display(extend), "3 extend 1024 0"));
    expect(eq(wire::decode_display("3 extend 1024 0"), extend));
    expect(!static_cast<bool>(wire::decode_display("2 extend"))) << "an extending display says where it is";
    // Clipboard content that is not text (0.7 ClipboardData): its type, a newline, its bytes.
    const wire::ClipboardData image{"image/png", std::string("\x89PNG\r\n\x1a\n\0\n", 10)};
    const auto msg = wire::encode_clipboard_data(image);
    expect(eq(msg[0], 'B'));
    expect(eq(wire::decode_clipboard_data(std::string_view(msg).substr(5)), image));
    expect(!static_cast<bool>(wire::decode_clipboard_data("no type here")));
    expect(!static_cast<bool>(wire::decode_clipboard_data("not a type\nbytes")));
    // Files by their content: names never climb out of where they are written.
    const std::vector<wire::ClipboardFile> files{{"a.txt", "one"}, {"b c.png", std::string("\0\n2", 3)}};
    expect(eq(wire::decode_files(wire::encode_files(files)), files));
    expect(!static_cast<bool>(wire::decode_files("3 ../x\nabc")));
    expect(!static_cast<bool>(wire::decode_files("9 a.txt\nshort")));
    const std::vector<std::string> paths{"/home/user/a b.txt", "/tmp/c%d"};
    expect(eq(wire::uri_list_paths(wire::uri_list_of(paths)), paths));
    expect(eq(wire::uri_list_paths("# comment\r\nfile://host/tmp/x\r\nhttps://example.com/\r\n"), std::vector<std::string>{"/tmp/x"}));
    expect(static_cast<bool>(opensal::has(static_cast<opensal::Interfaces>(opensal::Interface::Displays), opensal::Interface::Displays)));
}};

// openhal 0.2 audio (design 2026-10-20 §20.1): a stream's values cross a
// boundary whole; what is not one is said, a kind not known is skipped.
Suite OpenhalAudio__AStreamsMessagesCrossWhole{"OpenhalAudio.AStreamsMessagesCrossWhole", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-SOUND"}, [] {
    namespace audio = openhal::audio;
    const std::vector<audio::Message> sent{
        audio::Open{.stream = 3, .direction = audio::Direction::output, .format = {44100, 2}, .endpoint = "hdmi-1"},
        audio::Samples{.stream = 3, .bytes = std::string("\x01\x00\xff\x7f\x00\x80\x10\x00", 8)},
        audio::Volume{.stream = 3, .level = 0.5, .muted = true},
        audio::Close{.stream = 3},
        audio::Ended{.stream = 3, .why = "no output here"}};
    std::string wire;
    for (const auto& m : sent) wire += audio::encode(m);
    wire += audio::frame('z', "a kind of a later version");
    audio::Decoder d;
    // In pieces, as a pipe gives them.
    for (std::size_t at = 0; at < wire.size(); at += 7) d.feed(std::string_view(wire).substr(at, 7));
    std::vector<audio::Message> got;
    for (auto m = d.next(); m && *m; m = d.next()) got.push_back(**m);
    expect(eq(got, sent));
    audio::Decoder bad;
    bad.feed(audio::frame('o', "1 sideways 48000 2"));
    expect(!static_cast<bool>(bad.next())) << "an open that is not one is said";
    expect(eq((audio::Format{48000, 2}.frame_bytes()), 4u));
}};

Suite OpensalWire__HowAShakenPointerIsShownCrossesWhole{"OpensalWire.HowAShakenPointerIsShownCrossesWhole", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WIRE"}, clause{"CURSOR-LOCATE"}, [] {
    using M = opensal::PointerLocate::Mode;
    for (const auto& p : {opensal::PointerLocate{}, opensal::PointerLocate{M::off, 2, 0}, opensal::PointerLocate{M::grow, 3, 0x00ff7f}}) {
        wire::Decoder d;
        d.feed(wire::encode_pointer_locate(p));
        auto m = d.next();
        expect(fatal(static_cast<bool>(m && *m)));
        expect(eq((*m)->kind, 'p'));
        expect(eq(wire::decode_pointer_locate((*m)->payload), p)) << (*m)->payload;
    }
    expect(eq(wire::encode_pointer_locate({}).substr(5), "locate grow-color 4 5e9cff"));
    expect(!static_cast<bool>(wire::decode_pointer_locate("locate sideways 4 5e9cff")));
    expect(!static_cast<bool>(wire::decode_pointer_locate("locate grow 40 5e9cff"))) << "bigger than 8 times";
    expect(!static_cast<bool>(wire::decode_pointer_locate("locate grow 4 5e9c"))) << "a colour is six digits";
    expect(!static_cast<bool>(wire::decode_pointer_locate("locate grow 4")));
    // The default, what a window never told does: bigger and coloured, up to 4 times.
    expect(eq(opensal::PointerLocate{}.mode, M::grow_color));
    expect(eq(opensal::PointerLocate{}.max, 4));
}};

Suite OpensalWire__APointerImageAndALockCrossWhole{"OpensalWire.APointerImageAndALockCrossWhole", tag{"desktop"}, tag{"luban"}, tag{"area:luban"}, clause{"LUBAN-DESKTOP-WIRE"}, clause{"LUBAN-OS-POINTER"}, [] {
    opensal::CursorImage c{.size = {2, 3}, .hotspot_x = 1, .hotspot_y = 2, .bytes = std::string(2 * 3 * 4, '\x7f')};
    wire::Decoder d;
    d.feed(wire::encode_cursor_image(c));
    auto m = d.next();
    expect(fatal(static_cast<bool>(m && *m)));
    expect(eq((*m)->kind, 'C'));
    auto back = wire::decode_cursor_image((*m)->payload);
    expect(fatal(static_cast<bool>(back)));
    expect(eq(back->size, c.size));
    expect(eq(back->hotspot_y, 2u));
    expect(eq(back->bytes, c.bytes));
    expect(!static_cast<bool>(wire::decode_cursor_image("2 3 2 0 8\n" + c.bytes))) << "the hotspot outside the image";
    expect(!static_cast<bool>(wire::decode_cursor_image(std::format("300 1 0 0 1200\n{}", std::string(1200, 'x'))))) << "too wide";
    expect(!static_cast<bool>(wire::decode_cursor_image("2 3 1 2 8\nshort"))) << "rows shorter than the image";
    auto rel = wire::decode_event(wire::encode_event(opensal::PointerRelative{-3.5, 2}));
    expect(fatal(static_cast<bool>(rel)));
    expect(eq(std::get<opensal::PointerRelative>(*rel).dx, -3.5));
    // Every name the theme draws, and none twice.
    std::set<std::string_view> names(opensal::kCursors.begin(), opensal::kCursors.end());
    expect(eq(names.size(), opensal::kCursors.size()));
    expect(static_cast<bool>(names.contains("nwse-resize") && names.contains("none")));
    // Any name a client says is one the theme draws.
    static_assert(opensal::cursor_named("text") == "text");
    static_assert(opensal::cursor_named("col-resize") == "ew-resize");
    static_assert(opensal::cursor_named("se-resize") == "nwse-resize");
    static_assert(opensal::cursor_named("left_ptr") == "default");
    static_assert(opensal::cursor_named("zoom-in") == "default");
    for (const auto n : {"e-resize", "all-scroll", "no-drop", "hand2", "watch", "context-menu"})
        expect(static_cast<bool>(names.contains(opensal::cursor_named(n)))) << n;
}};
