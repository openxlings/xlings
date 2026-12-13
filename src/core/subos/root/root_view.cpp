module xlings.core.subos.root_view;

import std;
import luban.platform;
import nlohmann.json;
import luban.subos.rootfs;

namespace xlings::subos_root::root_view {
namespace {
using json = nlohmann::json;

bool within(const fs::path& root, const fs::path& path) {
    const auto relative = path.lexically_relative(root);
    return path == root ||
           (!relative.empty() && !relative.is_absolute() && *relative.begin() != "..");
}

class PrivateView final : public View {
    fs::path stage_;
    fs::path instance_;
    std::vector<Binding> bindings_;
    std::map<fs::path, fs::path> skeletons_;
    std::map<fs::path, luban::platform::FileIdentity> sourceIdentities_;
    json owner_;
    std::vector<std::shared_ptr<PrivateView>> retained_;
    // Bindings onto the root itself: its /usr and the generation's
    // directories under it (design 2026-10-16 L §6.2). Their mount points are
    // the root's and the generation's own, not prepared in a skeleton.
    std::set<fs::path> rootDestinations_;

    bool skeleton_binding(const Binding& binding) const {
        const auto found = skeletons_.find(binding.destination);
        return found != skeletons_.end() && found->second == binding.source;
    }

    fs::path guest_home(const fs::path& destination) const {
        fs::path best;
        for (const auto& [home, skeleton] : skeletons_)
            if (within(home, destination) && home.native().size() > best.native().size())
                best = home;
        if (best.empty())
            throw std::runtime_error("root refresh cannot add an unprepared home: " +
                                     destination.string());
        return best;
    }

    void switch_pointer(const fs::path& value) {
        std::random_device random;
        const auto temporary = instance_ / std::format(".root-{:x}-{:x}", random(), random());
        fs::create_directory_symlink(value, temporary);
        std::error_code ec;
        fs::rename(temporary, instance_ / "root", ec);
        if (ec) {
            fs::remove(temporary);
            throw std::runtime_error("cannot switch private root projection: " + ec.message());
        }
    }

    fs::path mountpoint(const fs::path& home, const fs::path& destination, bool directory) {
        if (!destination.is_absolute() || destination.lexically_normal() != destination ||
            !within(home, destination))
            throw std::runtime_error("invalid root view mount destination: " +
                                     destination.string());
        const auto target = skeletons_.at(home) / destination.lexically_relative(home);
        fs::create_directories(directory ? target : target.parent_path());
        if (!directory) {
            std::ofstream output(target, std::ios::binary);
            if (!output)
                throw std::runtime_error("cannot reserve root metadata mountpoint");
        }
        return target;
    }

    void bind(const fs::path& home, const fs::path& source, const fs::path& destination) {
        std::error_code ec;
        const auto status = fs::symlink_status(source, ec);
        if (ec || (!fs::is_directory(status) && !fs::is_regular_file(status)))
            throw std::runtime_error("root view source is not a real file or directory: " +
                                     source.string());
        const auto identity = luban::platform::file_identity(source);
        if (!identity)
            throw std::runtime_error("cannot inspect root source file identity: " +
                                     source.string());
        mountpoint(home, destination, fs::is_directory(status));
        bindings_.push_back({source, destination});
        sourceIdentities_[destination] = *identity;
    }

    void root_bind(fs::path source, const fs::path& destination) {
        std::error_code ec;
        if (fs::is_symlink(source, ec)) source = fs::canonical(source, ec);
        if (ec || !fs::is_directory(fs::symlink_status(source, ec)))
            throw std::runtime_error("root view source is not a directory: " + source.string());
        const auto identity = luban::platform::file_identity(source);
        if (!identity)
            throw std::runtime_error("cannot inspect root source file identity: " + source.string());
        bindings_.push_back({source, destination});
        sourceIdentities_[destination] = *identity;
        rootDestinations_.insert(destination);
    }

    void metadata(const fs::path& home, const fs::path& destination, const json& document) {
        const auto source = stage_ / "metadata" / std::to_string(bindings_.size());
        fs::create_directories(source.parent_path());
        luban::platform::write_file_atomic(source.string(), document.dump(2) + "\n");
        bind(home, source, destination);
    }

  public:
    const std::vector<Binding>& bindings() const override {
        return bindings_;
    }

    json state() const override {
        json out = json::object();
        out["stage"] = stage_.string();
        out["instance"] = instance_.string();
        out["bindings"] = json::array();
        for (const auto& b : bindings_)
            out["bindings"].push_back({{"source", b.source.string()},
                                       {"destination", b.destination.string()},
                                       {"replace", b.replace}});
        out["skeletons"] = json::array();
        for (const auto& [home, skeleton] : skeletons_)
            out["skeletons"].push_back(json::array({home.string(), skeleton.string()}));
        out["identities"] = json::array();
        for (const auto& [destination, id] : sourceIdentities_)
            out["identities"].push_back(json::array({destination.string(), id.device, id.index}));
        out["roots"] = json::array();
        for (const auto& destination : rootDestinations_)
            out["roots"].push_back(destination.string());
        out["owner"] = owner_;
        out["retained"] = json::array();
        for (const auto& view : retained_)
            out["retained"].push_back(view->state());
        return out;
    }

    // The view `state()` described, taken over as it is: nothing is built,
    // nothing checked but its shape.
    void adopt(const json& in) {
        const auto path = [](const json& j) { return fs::path(j.get<std::string>()); };
        stage_ = path(in.at("stage"));
        instance_ = path(in.at("instance"));
        for (const auto& b : in.at("bindings"))
            bindings_.push_back({path(b.at("source")), path(b.at("destination")),
                                 b.value("replace", false)});
        for (const auto& pair : in.at("skeletons"))
            skeletons_[path(pair.at(0))] = path(pair.at(1));
        for (const auto& id : in.at("identities"))
            sourceIdentities_[path(id.at(0))] =
                luban::platform::FileIdentity{id.at(1).get<std::uint64_t>(), id.at(2).get<std::uint64_t>()};
        for (const auto& destination : in.at("roots"))
            rootDestinations_.insert(path(destination));
        owner_ = in.value("owner", json());
        for (const auto& kept : in.at("retained")) {
            auto view = std::make_shared<PrivateView>();
            view->adopt(kept);
            retained_.push_back(std::move(view));
        }
    }
    const fs::path& private_instance() const override {
        return instance_;
    }
    void close() noexcept override {
        if (stage_.empty())
            return;
        std::error_code ignored;
        fs::remove_all(stage_, ignored); // subos-remove-all-ok: exclusively reserved owner-private root-view staging
        stage_.clear();
        for (auto& view : retained_)
            view->close();
        retained_.clear();
    }

    const json& owner() const override { return owner_; }

    std::expected<void, std::string> refresh(std::span<const int, 3> target, const json& plan) override {
        auto candidate = std::make_shared<PrivateView>();
        std::vector<Binding> additions;
        std::vector<fs::path> removals;
        fs::path previous;
        bool applied = false;
        bool pointerChanged = false;
        try {
            candidate->build(plan);
            previous = fs::read_symlink(instance_ / "root");
            // A new generation replaces /usr; what was mounted inside the old
            // one goes with it and is mounted again inside the new one.
            const auto source_of = [](const std::vector<Binding>& from, const fs::path& destination) {
                const auto found = std::ranges::find(from, destination, &Binding::destination);
                return found == from.end() ? fs::path{} : found->source;
            };
            const bool usrChanged = source_of(bindings_, "/usr") != source_of(candidate->bindings_, "/usr");
            const auto under_usr = [](const fs::path& destination) {
                return destination.generic_string().starts_with("/usr/");
            };
            for (const auto& next : candidate->bindings_) {
                if (candidate->skeleton_binding(next))
                    continue;
                if (usrChanged && candidate->rootDestinations_.contains(next.destination)
                    && under_usr(next.destination)) {
                    additions.push_back(next);
                    continue;
                }
                const auto old =
                    std::ranges::find(bindings_, next.destination, &Binding::destination);
                const auto priorIdentity = sourceIdentities_.find(next.destination);
                if (old != bindings_.end() && old->source == next.source &&
                    priorIdentity != sourceIdentities_.end() &&
                    priorIdentity->second == candidate->sourceIdentities_.at(next.destination))
                    continue;
                if (!candidate->rootDestinations_.contains(next.destination)) {
                    const auto home = guest_home(next.destination);
                    std::error_code ec;
                    const auto status = fs::symlink_status(next.source, ec);
                    if (ec)
                        throw std::runtime_error("cannot inspect refreshed root source: " +
                                                 ec.message());
                    const auto hostTarget =
                        skeletons_.at(home) / next.destination.lexically_relative(home);
                    if (!fs::exists(fs::symlink_status(hostTarget, ec)))
                        mountpoint(home, next.destination, fs::is_directory(status));
                }
                auto replacement = next;
                replacement.replace = old != bindings_.end();
                additions.push_back(std::move(replacement));
            }
            for (const auto& old : bindings_) {
                if (skeleton_binding(old))
                    continue;
                // Inside a /usr that is replaced: they go with it (its
                // retirement detaches the whole old tree).
                if (usrChanged && rootDestinations_.contains(old.destination) && under_usr(old.destination))
                    continue;
                if (std::ranges::find(candidate->bindings_, old.destination, &Binding::destination)
                    == candidate->bindings_.end())
                    removals.push_back(old.destination);
            }
            const auto deepestFirst = [](const fs::path& a, const fs::path& b) {
                return a.native().size() > b.native().size();
            };
            std::ranges::sort(removals, deepestFirst);
            std::vector<Binding> current;
            current.reserve(bindings_.size() + candidate->bindings_.size());
            for (const auto& old : bindings_)
                if (skeleton_binding(old))
                    current.push_back(old);
            for (const auto& nextBinding : candidate->bindings_)
                if (!candidate->skeleton_binding(nextBinding))
                    current.push_back(nextBinding);
            retained_.reserve(retained_.size() + 1);
            const auto next = fs::path("root.gen") / std::to_string(plan.at("generation").get<int>());
            if (auto changed = luban::platform::root_mount::update(target, additions, removals); !changed)
                throw std::runtime_error(changed.error());
            applied = true;
            if (next != previous) {
                switch_pointer(next);
                pointerChanged = true;
            }
            bindings_.swap(current);
            sourceIdentities_.swap(candidate->sourceIdentities_);
            rootDestinations_.swap(candidate->rootDestinations_);
            for (auto& old : retained_)
                old->close();
            retained_.clear();
            retained_.push_back(candidate);
            return {};
        } catch (const std::exception& error) {
            std::string reason = error.what();
            if (pointerChanged) {
                try {
                    switch_pointer(previous);
                } catch (const std::exception& failure) {
                    reason += "; pointer rollback failed: " + std::string(failure.what());
                }
            }
            if (applied)
                reason += "; namespace mount transaction committed; end the session";
            candidate->close();
            return std::unexpected("root refresh failed: " + reason);
        }
    }

    void build(const json& plan) {
        const auto path = [](const json& j) { return fs::path(j.get<std::string>()); };
        owner_ = plan.value("owner", json());
        const auto parent = path(plan.at("stage"));
        for (const auto& component : {parent.parent_path().parent_path(), parent.parent_path(), parent}) {
            std::error_code ec;
            const auto status = fs::symlink_status(component, ec);
            if (status.type() == fs::file_type::not_found) {
                fs::create_directory(component);
            } else if (ec || !fs::is_directory(status)) {
                throw std::runtime_error("root view staging parent is not a real directory: " +
                                         component.string());
            }
        }
        std::random_device random;
        for (unsigned attempt = 0; attempt < 32; ++attempt) {
            const auto candidate = parent / std::format("root-view-{:x}-{:x}", random(), random());
            if (fs::create_directory(candidate)) {
                stage_ = candidate;
                break;
            }
        }
        if (stage_.empty())
            throw std::runtime_error("cannot reserve a private root view");
        fs::permissions(stage_, fs::perms::owner_all, fs::perm_options::replace);

        for (const auto& guest : plan.at("homes")) {
            auto skeleton = stage_ / "homes" / std::to_string(skeletons_.size());
            for (const auto& dir : plan.at("skeleton")) fs::create_directories(skeleton / path(dir));
            skeletons_.emplace(path(guest), skeleton);
            bindings_.push_back({skeleton, path(guest)});
        }
        const auto instance = path(plan.at("instance"));
        const auto generationUsr = path(plan.at("generation_usr"));
        std::vector<std::pair<fs::path, fs::path>> mounts;
        for (const auto& m : plan.at("mounts")) mounts.emplace_back(path(m.at("source")), path(m.at("destination")));
        for (const auto& step : plan.at("steps")) {
            const auto op = step.at("op").get<std::string>();
            const auto home = path(step.at("home"));
            if (op == "bind") {
                bind(home, path(step.at("source")), path(step.at("destination")));
            } else if (op == "document") {
                metadata(home, path(step.at("destination")), step.at("value"));
            } else if (op == "link") {
                fs::create_directory_symlink(path(step.at("target")), skeletons_.at(home) / path(step.at("path")));
            } else if (op == "instance") {
                const auto guestInstance = path(step.at("destination"));
                instance_ = mountpoint(home, guestInstance, true);
                const auto pointer = fs::path("root.gen") / std::to_string(plan.at("generation").get<int>());
                fs::create_directory_symlink(pointer, instance_ / "root");
                bind(home, generationUsr, guestInstance / pointer / "usr");
                // The root's /usr is the generation, mounted (not a link into the store), and so
                // is each of its directories (mounts.tsv): inside, a path is the path a person typed.
                root_bind(generationUsr, "/usr");
                // An entry names its directory as the root sees it (the home at its logical place,
                // /xlings in a domain): bound from where it is here.
                const auto physical = [&](const fs::path& target) {
                    const auto under = [](const fs::path& base, const fs::path& p) -> std::optional<fs::path> {
                        const auto rel = p.lexically_normal().lexically_relative(base.lexically_normal());
                        if (rel.empty() || *rel.begin() == "..") return std::nullopt;
                        return rel;
                    };
                    for (const auto& [source, destination] : mounts)
                        if (auto rel = under(destination, target)) return *rel == "." ? source : source / *rel;
                    if (auto rel = under(guestInstance, target)) return *rel == "." ? instance : instance / *rel;
                    return target;
                };
                for (const auto& [rel, target] : luban::subos::rootfs::mounts_of(generationUsr.parent_path()))
                    root_bind(physical(target), fs::path("/") / rel);
            } else {
                throw std::runtime_error("unknown root view step: " + op);
            }
        }
    }
};
} // namespace

std::expected<std::shared_ptr<View>, std::string> adopt(const json& state) {
    auto view = std::make_shared<PrivateView>();
    try {
        view->adopt(state);
    } catch (const std::exception& error) {
        return std::unexpected("cannot take over the root view: " + std::string(error.what()));
    }
    return std::shared_ptr<View>(std::move(view));
}

std::expected<std::shared_ptr<View>, std::string> prepare(const json& plan) {
    auto view = std::make_shared<PrivateView>();
    try {
        view->build(plan);
        return std::shared_ptr<View>(std::move(view));
    } catch (const std::exception& error) {
        view->close();
        return std::unexpected("cannot prepare filtered root view: " + std::string(error.what()));
    }
}
} // namespace xlings::subos_root::root_view
