module xlings.core.xim.elf_port;

import std;
import mcpplibs.xpkg.executor;
import luban.okelf;

namespace xlings::xim {

namespace {

namespace xp = mcpplibs::xpkg;
namespace ok = luban::okelf;

ok::Edits edits_of(const xp::ElfEdits& in) {
    ok::Edits out;
    out.interpreter = in.interpreter;
    out.soname = in.soname;
    out.add_needed = in.add_needed;
    out.remove_needed = in.remove_needed;
    out.replace_needed = in.replace_needed;
    if (in.rpath) {
        using Mode = ok::RpathEdit::Mode;
        const auto mode = [&] {
            switch (in.rpath->mode) {
                case xp::ElfRpath::Mode::set: return Mode::set;
                case xp::ElfRpath::Mode::add: return Mode::add;
                case xp::ElfRpath::Mode::remove: return Mode::remove;
                case xp::ElfRpath::Mode::keep: return Mode::keep;
            }
            return Mode::keep;
        }();
        out.rpath = ok::RpathEdit{mode, in.rpath->value, in.rpath->force_rpath, in.rpath->shrink};
    }
    return out;
}

std::string way_of(ok::Way way) {
    switch (way) {
        case ok::Way::unchanged: return "unchanged";
        case ok::Way::in_place: return "in-place";
        case ok::Way::new_segment: return "new-segment";
    }
    return "unchanged";
}

std::expected<std::string, std::string> edit_one(const std::filesystem::path& file, const xp::ElfEdits& edits) {
    const auto done = ok::edit(file, edits_of(edits));
    if (!done) return std::unexpected(done.error().reason);
    return way_of(done->way);
}

}  // namespace

mcpplibs::xpkg::ElfPort elf_port() {
    namespace xp = mcpplibs::xpkg;
    xp::ElfPort port;
    port.read = [](const std::filesystem::path& file) -> std::expected<xp::ElfFacts, std::string> {
        const auto facts = ok::inspect(file);
        if (!facts) return std::unexpected(facts.error().reason);
        xp::ElfFacts out;
        out.interpreter = facts->interpreter;
        out.soname = facts->soname;
        out.needed = facts->needed;
        out.rpath = facts->rpath;
        out.runpath = facts->runpath;
        out.machine = facts->machine;
        out.bits = facts->bits;
        out.ok_image = facts->ok.has_value();
        return out;
    };
    port.edit = edit_one;
    port.edit_many = [](std::span<const std::pair<std::filesystem::path, xp::ElfEdits>> jobs) {
        std::vector<ok::Job> work;
        for (const auto& [file, edits] : jobs) work.push_back({file, edits_of(edits)});
        std::vector<std::expected<std::string, std::string>> out;
        for (const auto& done : ok::edit_many(work)) {
            if (done) out.push_back(way_of(done->way));
            else out.push_back(std::unexpected(done.error().reason));
        }
        return out;
    };
    return port;
}

}  // namespace xlings::xim
