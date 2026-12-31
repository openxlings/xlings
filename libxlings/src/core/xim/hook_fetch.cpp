module xlings.core.xim.hook_fetch;

import std;
import mcpplibs.xpkg.executor;
import xlings.core.config;
import xlings.core.xim.downloader;
import xlings.core.xim.libxpkg.types.type;

namespace xlings::xim::hook_fetch {

namespace fs = std::filesystem;

namespace {

fs::path& log_() {
    static fs::path log;
    return log;
}

std::string name_of(const std::string& url) {
    const auto path = url.substr(0, url.find_first_of("?#"));
    const auto name = path.substr(path.rfind('/') + 1);
    return name.empty() ? std::string("download") : name;
}

DownloadTask task_of(const mcpplibs::xpkg::Download& file) {
    DownloadTask task;
    const auto region = file.mirrors.find(Config::mirror().empty() ? std::string("GLOBAL") : Config::mirror());
    task.url = !file.url.empty() ? file.url : region != file.mirrors.end() ? region->second : file.mirrors.begin()->second;
    for (const auto& [_, address] : file.mirrors)
        if (address != task.url) task.fallbackUrls.push_back(address);
    task.name = name_of(task.url);
    task.sha256 = file.sha256;
    // One file by its digest, whoever asks for it and from whichever address.
    task.cacheIdentity = "sha256/" + file.sha256;
    task.destDir = Config::downloads_dir(Config::paths().dataDir);
    return task;
}

}  // namespace

std::expected<std::vector<fs::path>, std::string> fetch(const std::vector<mcpplibs::xpkg::Download>& files) {
    const auto tasks = files | std::views::transform(task_of) | std::ranges::to<std::vector>();
    DownloaderConfig config;
    config.preferredMirror = Config::mirror();
    int told = -1;
    const auto progress = [&](std::span<const TaskProgress> state, std::size_t, double, bool sizes) {
        double had = 0, all = 0;
        for (const auto& one : state) {
            had += one.downloadedBytes;
            all += one.totalBytes;
        }
        const int tenth = sizes && all > 0 ? static_cast<int>(had / all * 10) : 0;
        if (tenth == told || log_().empty()) return;
        told = tenth;
        std::ofstream(log_(), std::ios::app) << std::format("fs.download: {}{}, {:.1f} MB{}\n", tasks.front().name,
                                                            tasks.size() > 1 ? std::format(" and {} more", tasks.size() - 1) : std::string{},
                                                            had / 1048576, all > 0 ? std::format(" of {:.1f}", all / 1048576) : std::string{});
    };
    const auto results = download_all(tasks, config, progress, nullptr);
    std::vector<fs::path> paths;
    for (const auto& result : results) {
        if (!result.success) return std::unexpected(std::format("{}: {}", result.name, result.error));
        paths.push_back(result.localFile);
    }
    return paths;
}

Told::Told(fs::path log) { log_() = std::move(log); }
Told::~Told() { log_().clear(); }

}  // namespace xlings::xim::hook_fetch
