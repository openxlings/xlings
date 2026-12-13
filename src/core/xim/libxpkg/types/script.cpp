module xlings.core.xim.libxpkg.types.script;

import std;
import luban.platform;
import xlings.core.xim.libxpkg.types.type;
import xlings.core.xim.catalog;
import xlings.core.config;
import xlings.core.log;
import xlings.core.xself;
import xlings.core.xvm.db;
import xlings.core.xvm.removal;
import mcpplibs.xpkg.executor;

namespace xlings::xim::script {

bool default_install(const PlanNode& node,
                     mcpplibs::xpkg::ExecutionContext& ctx) {
    auto dest = ctx.install_dir / (node.name + ".lua");
    std::error_code ec;
    std::filesystem::create_directories(ctx.install_dir, ec);
    if (ec) {
        log::error("failed to create install dir {}: {}", ctx.install_dir.string(), ec.message());
        return false;
    }
    std::filesystem::copy_file(node.pkgFile, dest,
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        log::error("failed to copy script {} -> {}: {}", node.pkgFile.string(), dest.string(), ec.message());
        return false;
    }
    log::debug("script installed: {}", dest.string());
    return true;
}

bool default_config(const PlanNode& node,
                    const std::filesystem::path& dataDir,
                    const std::string& versionNamespace) {
    auto storeName = package_store_name(node.namespaceName, node.name);
    auto targetScript = (node.storeRoot.empty() ? (dataDir / "xpkgs") : node.storeRoot)
        / storeName
        / node.version
        / (node.name + ".lua");

    // QUOTED: the shim reads this alias as words, and an unquoted path splits
    // at every space -- a home under `/tmp/mc probe` ran
    // `xlings script /tmp/mc` and failed with `package file not found`
    // (mcpp-community/mcpp#832). A quoted alias is still plain words to the
    // shim (`split_plain_words`), so it runs without a shell.
    auto alias = "xlings script " + luban::platform::shell_quote(targetScript.string());
    auto bindir = targetScript.parent_path().string();

    xvm::add_version(Config::versions_mut(),
                     node.name, node.version, bindir, "program", "", alias,
                     versionNamespace);

    auto ver_key = xvm::make_ns_version(versionNamespace, node.version);
    Config::workspace_mut()[node.name] = ver_key;

    Config::save_versions();
    Config::save_workspace();
    // The routing table follows the workspace this hook just wrote. It
    // replaces a hand-rolled create + mirror-to-global pair: the mirror was
    // a project-scope write into the global bin that nothing recorded.
    return xself::sync_shim_tables().root_error.empty();
}

bool default_uninstall(const std::string& name, const std::string& version) {
    if (version.empty()) return false;

    auto exactVersion = xvm::resolve_exact_version_key(
        Config::versions_mut(), name, version);
    if (!exactVersion) return false;
    const auto wasActive =
        Config::workspace().contains(name)
        && Config::workspace().at(name) == *exactVersion;
    const std::vector<xvm::RemovalOperation> operations{
        {
            .op = "remove",
            .name = name,
            .version = *exactVersion,
        },
    };
    auto removal = xvm::apply_removal_batch(
        Config::versions_mut(),
        Config::workspace_mut(),
        Config::workspace_installed_mut(),
        operations,
        {});
    if (!removal) return false;

    auto paths = Config::paths();
    const std::string_view shim_ext = luban::platform::exe_suffix();
    std::string shim_name = name;
    if (!shim_ext.empty() && !shim_name.ends_with(shim_ext))
        shim_name += std::string(shim_ext);
    auto shim_path = paths.binDir / shim_name;
    if (wasActive
        && !xvm::has_usable_workspace_version(
            Config::versions_mut(),
            Config::workspace_installed(),
            name)) {
        std::error_code ec;
        if (std::filesystem::exists(shim_path, ec)) {
            ec.clear();
            std::filesystem::remove(shim_path, ec);
        }
    }

    Config::save_versions();
    Config::save_workspace();
    return true;
}

}
