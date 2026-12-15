module xlings.entry.exec;

import std;
import nlohmann.json;
import mcpplibs.os;

namespace xlings::entry::exec {

namespace {

fs::path& handoff_path() {
    static fs::path path;
    return path;
}

}  // namespace

void set_handoff(fs::path file) { handoff_path() = std::move(file); }

fs::path handoff() { return handoff_path(); }

bool request_handoff(const Request& request) {
    const auto& file = handoff_path();
    if (file.empty()) return false;
    nlohmann::json env = nlohmann::json::array();
    for (const auto& [name, value] : request.env)
        env.push_back(nlohmann::json{{"name", name}, {"value", value}});
    nlohmann::json doc = nlohmann::json::object();
    doc["cwd"] = request.cwd.string();
    doc["argv"] = request.argv;
    doc["env"] = std::move(env);
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    const auto staged = fs::path(file.string() + ".tmp");
    const auto text = doc.dump();
    {
        std::ofstream out(staged, std::ios::binary | std::ios::trunc);
        if (!out) return false;
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!out) return false;
    }
    if (!mcpplibs::os::fs::rename(staged, file, true)) {
        fs::remove(staged, ec);
        return false;
    }
    return true;
}

std::optional<Request> take_handoff(const fs::path& file) {
    std::error_code ec;
    if (!fs::exists(file, ec)) return std::nullopt;
    std::optional<Request> out;
    {
        std::ifstream in(file, std::ios::binary);
        const auto doc = nlohmann::json::parse(in, nullptr, false);
        if (doc.is_object()) {
            Request request;
            request.cwd = fs::path(doc.value("cwd", std::string()));
            if (const auto it = doc.find("argv"); it != doc.end() && it->is_array())
                for (const auto& arg : *it)
                    if (arg.is_string()) request.argv.push_back(arg.get<std::string>());
            if (const auto it = doc.find("env"); it != doc.end() && it->is_array())
                for (const auto& entry : *it)
                    if (entry.is_object())
                        request.env.emplace_back(entry.value("name", std::string()),
                                                 entry.value("value", std::string()));
            if (!request.argv.empty()) out = std::move(request);
        }
    }
    fs::remove(file, ec);
    return out;
}

}  // namespace xlings::entry::exec
