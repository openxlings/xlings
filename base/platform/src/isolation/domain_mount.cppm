export module luban.platform:domain_mount;
import std;
export namespace luban::platform {
std::expected<bool, std::string> read_only_mount(const std::filesystem::path& path);
}
