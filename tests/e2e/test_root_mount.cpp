import xlings.test.support;
import std;
import xlings.libs.json;
import xlings.platform;
import xlings.platform.root_mount;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fs = std::filesystem;
namespace p = xlings::platform;
namespace rm = xlings::platform::root_mount;
using nlohmann::json;

namespace {
std::optional<p::Message> receive(int fd) {
    p::PollFd descriptor{fd};
    if (p::poll_fds(std::span(&descriptor, 1), 5000) <= 0)
        return std::nullopt;
    return p::receive_message(fd);
}
struct CaptureChild {
    CaptureChild() {
        const auto* value = std::getenv("XLINGS_TEST_ROOT_MOUNT_FD");
        if (!value || !*value)
            return;
        const int fd = std::atoi(value);
        const auto target = rm::capture();
        if (!target || !p::send_message(fd, "ready", *target))
            std::_Exit(125);
        for (const int captured : *target)
            p::close_fd(captured);
        for (;;) {
            const auto packet = receive(fd);
            if (!packet)
                std::_Exit(125);
            if (packet->data == "stop")
                std::_Exit(0);
            const auto request = json::parse(packet->data);
            const fs::path path = request.at("path").get<std::string>();
            const auto content = tk::read_file(path);
            std::ofstream writer(path, std::ios::app);
            const bool writable = writer.good();
            writer.close();
            if (!p::send_message(
                    fd,
                    json{{"content", content}, {"writable", writable}, {"exists", fs::exists(path)}}
                        .dump()))
                std::_Exit(125);
        }
    }
} captureChild;

struct Session {
    int child{-1}, control{-1};
    std::array<int, 3> target{-1, -1, -1};
    ~Session() {
        if (control >= 0) {
            (void)p::send_message(control, "stop");
            p::close_fd(control);
        }
        if (child > 0) {
            p::send_signal(child, p::sig::kill);
            (void)p::wait_process(child, true);
        }
        for (const int fd : target)
            if (fd >= 0)
                p::close_fd(fd);
    }
    json read(const fs::path& path) {
        if (!p::send_message(control, json{{"path", path.string()}}.dump()))
            throw std::runtime_error("send mount query");
        const auto reply = receive(control);
        if (!reply)
            throw std::runtime_error("mount query timed out");
        return json::parse(reply->data);
    }
};
} // namespace

namespace {
void check_namespace_updates(bool locked) {
    if constexpr (!tk::is_linux)
        skip((std::ostringstream{} << "Linux mount namespaces").str());
    if (const auto why = tk::probe("bwrap"))
        skip((std::ostringstream{} << *why).str());
    std::string backend;
    for (const auto& candidate :
         {std::string(std::getenv("XLINGS_TEST_BWRAP") ? std::getenv("XLINGS_TEST_BWRAP") : ""),
          std::string("/usr/lib/xlings/bwrap"), std::string("/usr/bin/bwrap"),
          std::string("/usr/local/bin/bwrap")}) {
        if (candidate.empty() || !fs::exists(candidate))
            continue;
        if (tk::run({.argv = {candidate, "--ro-bind", "/", "/", "--", "/bin/true"}}).exit_code ==
            0) {
            backend = candidate;
            break;
        }
    }
    expect(fatal(!static_cast<bool>(backend.empty())));
    auto home = tk::Home::isolated("root-mount");
    const auto source = home.root() / "payload";
    const auto point = home.root() / "private-mountpoint";
    fs::create_directories(point / "hidden-point");
    tk::write_file(source / "data", "checked payload");
    fs::create_directory(source / "old-child");
    const auto pair = p::unix_pair();
    expect(fatal(static_cast<bool>(pair)));
    Session session;
    auto env = tk::inherited_env();
    env["XLINGS_TEST_ROOT_MOUNT_FD"] = std::to_string((*pair)[1]);
    std::vector<std::string> argv{
        backend,  "--unshare-user", "--ro-bind",         "/",  "/",
        "--proc", "/proc",          "--die-with-parent", "--", p::get_executable_path().string()};
    if (locked)
        argv.insert(argv.begin() + 2, "--disable-userns");
    session.child = p::fork_process();
    if (session.child == 0) {
        p::close_fd((*pair)[0]);
        p::set_inheritable((*pair)[1], true);
        (void)p::exec_program(argv, env);
        p::exit_now(125);
    }
    p::close_fd((*pair)[1]);
    expect(fatal(gt(session.child, 0)));
    session.control = (*pair)[0];
    auto ready = receive(session.control);
    expect(fatal(static_cast<bool>(ready)));
    expect(fatal(eq(ready->data, "ready")));
    expect(fatal(eq(ready->fds.size(), 3)));
    std::copy(ready->fds.begin(), ready->fds.end(), session.target.begin());
    if (locked)
        expect(!static_cast<bool>(rm::update(session.target, {}, {})))
            << "the current child USER is not the mount owner";
    const auto authority = rm::normalize(session.target);
    expect(fatal(static_cast<bool>(authority))) << authority.error();

    // Both points existed during preflight. Publishing the first payload
    // hides the second point; the second mount fails and the first rolls back.
    const std::vector<rm::Binding> partial{{source, point}, {source, point / "hidden-point"}};
    const auto failed = rm::update(session.target, partial, {});
    expect(fatal(!static_cast<bool>(failed)));
    expect(ne(failed.error().find("move_mount[1]"), std::string::npos)) << failed.error();
    expect(!static_cast<bool>(session.read(point / "data").at("exists").get<bool>()));
    expect(static_cast<bool>(fs::is_directory(point / "hidden-point")));

    const std::vector<rm::Binding> full{{source, point}};
    const auto applied = rm::update(session.target, full, {});
    expect(fatal(static_cast<bool>(applied))) << applied.error();
    const auto observed = session.read(point / "data");
    expect(eq(observed.at("content"), "checked payload"));
    expect(!static_cast<bool>(observed.at("writable").get<bool>()));
    expect(!static_cast<bool>(fs::exists(point / "data"))) << "the host namespace never received the mount";
    const auto metadata = home.root() / "metadata";
    const auto metadataPoint = home.root() / "metadata-point";
    tk::write_file(metadata, "new metadata");
    tk::write_file(metadataPoint, "old metadata");
    const std::vector<rm::Binding> files{{metadata, metadataPoint}};
    expect(fatal(static_cast<bool>(rm::update(session.target, files, {}))));
    expect(eq(session.read(metadataPoint).at("content"), "new metadata"));
    expect(eq(tk::read_file(metadataPoint), "old metadata"));
    fs::rename(metadata, home.root() / "retired-metadata");
    tk::write_file(metadata, "replacement metadata at the same source path");
    expect(eq(session.read(metadataPoint).at("content"), "new metadata"));

    // The first removal succeeds; the second path is a directory without its
    // own mount. Rollback must restore the exact old mounted metadata inode.
    const auto unmounted = home.root() / "idle";
    fs::create_directory(unmounted);
    const std::array<fs::path, 2> partialRemoval{metadataPoint, unmounted};
    const auto removalFailure = rm::update(session.target, {}, partialRemoval);
    expect(fatal(!static_cast<bool>(removalFailure)));
    expect(ne(removalFailure.error().find("unmount[1]"), std::string::npos))
        << removalFailure.error();
    expect(eq(removalFailure.error().find("rollback"), std::string::npos)) << removalFailure.error();
    const auto restored = session.read(metadataPoint);
    expect(eq(restored.at("content"), "new metadata"));
    expect(!static_cast<bool>(restored.at("writable").get<bool>()));
    expect(eq(tk::read_file(metadataPoint), "old metadata"));
    expect(eq(session.read(point / "data").at("content"), "checked payload"));
    const auto replacement = home.root() / "replacement-payload";
    tk::write_file(replacement / "data", "replacement payload");
    const std::vector<rm::Binding> failedReplacement{{replacement, point, true},
                                                     {replacement, point / "old-child"}};
    const auto publicationFailure = rm::update(session.target, failedReplacement, {});
    expect(fatal(!static_cast<bool>(publicationFailure)));
    expect(ne(publicationFailure.error().find("move_mount[1]"), std::string::npos))
        << publicationFailure.error();
    expect(eq(publicationFailure.error().find("rollback"), std::string::npos))
        << publicationFailure.error();
    expect(eq(session.read(point / "data").at("content"), "checked payload"));
    const std::vector<rm::Binding> replacements{{replacement, point, true},
                                                {metadata, metadataPoint, true}};
    const auto replaced = rm::update(session.target, replacements, {});
    expect(fatal(static_cast<bool>(replaced))) << replaced.error();
    expect(eq(session.read(point / "data").at("content"), "replacement payload"));
    expect(eq(session.read(metadataPoint).at("content"), "replacement metadata at the same source path"));
    // A new tree with a directory of its own mounted inside it (a generation
    // that replaces /usr, its entries inside: design 2026-10-16 L §6.2): the
    // inner mount point is the new tree's, absent from the one presented.
    const auto next = home.root() / "next-generation";
    fs::create_directories(next / "entry");
    const auto entry = home.root() / "entry-payload";
    tk::write_file(entry / "data", "an entry of the new tree");
    expect(fatal(!static_cast<bool>(fs::exists(replacement / "entry"))));
    const std::vector<rm::Binding> generation{{next, point, true}, {entry, point / "entry"}};
    const auto switched = rm::update(session.target, generation, {});
    expect(fatal(static_cast<bool>(switched))) << switched.error();
    expect(eq(session.read(point / "entry" / "data").at("content"), "an entry of the new tree"));
    expect(!static_cast<bool>(session.read(point / "data").at("exists").get<bool>())) << "the old tree went with its replacement";
    const std::array<fs::path, 2> removed{point, metadataPoint};
    expect(fatal(static_cast<bool>(rm::update(session.target, {}, removed))));
    expect(!static_cast<bool>(session.read(point / "data").at("exists").get<bool>()));
    expect(eq(session.read(metadataPoint).at("content"), "old metadata"));
}

} // namespace

Suite RootMount__UpdatesOnlyTheCapturedSessionAndRollsBackAPartialMountBatch{"RootMount.UpdatesOnlyTheCapturedSessionAndRollsBackAPartialMountBatch", tag{"area:subos"}, tag{"medium"}, clause{"ROOT-NO-HOST"}, only{mcpplibs::mtest::platform::linux}, cap::bwrap, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ROOT-NO-HOST"}, [] {
    check_namespace_updates(false);
}};

Suite RootMount__LockedUserNamespaceAllowsOnlyTheTrustedOwnerToRefresh{"RootMount.LockedUserNamespaceAllowsOnlyTheTrustedOwnerToRefresh", tag{"area:subos"}, tag{"medium"}, clause{"ROOT-NO-HOST"}, clause{"ROOT-STORE-CLOSURE"}, only{mcpplibs::mtest::platform::linux}, cap::bwrap, resource{"serial:sandbox"}, tag{"proves:isolation"}, clause{"isolation:ROOT-NO-HOST"}, clause{"isolation:ROOT-STORE-CLOSURE"}, [] {
    check_namespace_updates(true);
}};
