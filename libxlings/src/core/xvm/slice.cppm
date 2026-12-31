// The part of a home's version records that one change can touch (design 2026-12-29 §6).
//
// What registers, removes and places a release reads the whole of the records it is given, and a home has thousands of
// them. `Neighbours` says which targets a change has to do with: those it names, every target of the package, the rest of
// the releases these are in, whoever places a file where one of these does, and the releases those are in. A release in
// the set is in it whole, so the change made on the part alone is the change made on the home.
export module xlings.core.xvm.slice;

import std;
import xlings.core.xvm.types;

export namespace xlings::xvm {

class Neighbours {
public:
    explicit Neighbours(const VersionDB& db);

    // A target registered or changed since. What it no longer belongs to stays noted: a part may hold more than it needs.
    void add(const std::string& target, const VInfo& info);
    void add(const VersionDB& part);

    struct Change {
        std::set<std::string> targets;
        std::set<std::string> packages;   // `xim:glib`
        std::set<std::string> places;     // below the SubOS, `usr/include/glib-2.0`; a library's is `lib/<name>`
    };
    [[nodiscard]] std::set<std::string> around(const VersionDB& db, const Change& change) const;
    // With each target, the rest of the releases it is in.
    [[nodiscard]] std::set<std::string> whole(const VersionDB& db, std::set<std::string> found) const;

private:
    void at_place_(const std::string& place, std::set<std::string>& found) const;

    std::map<std::string, std::set<std::string>> releases_;   // package@version -> targets
    std::map<std::string, std::set<std::string>> packages_;
    std::map<std::string, std::set<std::string>> places_;     // sorted: what lies below a place follows it
};

// The releases an entry is of: the one its payload lies in, and the one its group names. They differ where a package
// registers a program of another's.
struct Belongs {
    std::string package;
    std::string version;
};
std::vector<Belongs> releases_of(const VData& data);
// The place below the SubOS a file or a library takes; nothing for a program.
std::string place_of(const std::string& target, const VInfo& info, const VData& data);

VersionDB part_of(const VersionDB& db, const std::set<std::string>& targets);
template <class Map>
Map part_of(const Map& map, const std::set<std::string>& targets) {
    Map part;
    for (const auto& target : targets)
        if (const auto it = map.find(target); it != map.end()) part.emplace(target, it->second);
    return part;
}

}  // namespace xlings::xvm
