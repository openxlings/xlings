export module xlings.core.subos.root_view;

import std;
import nlohmann.json;
import luban.platform.root_mount;

export namespace xlings::subos_root::root_view {
namespace fs = std::filesystem;
using Binding = luban::platform::root_mount::Binding;

class View {
  public:
    virtual ~View() = default;
    virtual const std::vector<Binding>& bindings() const = 0;
    virtual const fs::path& private_instance() const = 0;
    // The scope the view was planned for, as its plan named it: the next plan is asked of it.
    virtual const nlohmann::json& owner() const = 0;
    // Bring a running view to the next plan of the same scope.
    virtual std::expected<void, std::string> refresh(std::span<const int, 3> target, const nlohmann::json& plan) = 0;
    // Detached supervision transfers this lifetime explicitly; the launching
    // process's destructor must not remove a live namespace's skeleton.
    virtual void close() noexcept = 0;
    // What the view is, as data: a detached session's supervisor is a program
    // of its own and takes the view over from the one that prepared it
    // (`adopt`); the preparing program then leaves it as it is.
    virtual nlohmann::json state() const = 0;
};

// A root's view carried out from its plan (the content table's `view`): the homes it stands in
// for, staged privately, then each step in order. It reads nothing but the plan and the files the
// plan names.
std::expected<std::shared_ptr<View>, std::string> prepare(const nlohmann::json& plan);
std::expected<std::shared_ptr<View>, std::string> adopt(const nlohmann::json& state);
} // namespace xlings::subos_root::root_view
