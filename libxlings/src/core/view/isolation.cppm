export module xlings.core.view.isolation;

import std;
import nlohmann.json;
import luban.subos.kit;

// A scope's declared isolation (xlings.toml `[isolation]`, XT-20 to XT-22; design 2026-12-11 §5.8):
// taken by `xlings install` into the scope's state -- a project's .xlings/.xlings.json, a home
// environment's content file -- its paths absolute. The dispatch starts every program of the scope
// through the light environment's kit with what was taken; inside an environment it adds no second
// layer, and where nothing can hold it the program does not start.
export namespace xlings::view::isolation {

namespace fs = std::filesystem;

// The declared table made absolute for its declaring directory `dir`: `write` defaults to `dir`,
// `read` to nothing beyond the read-only home and system, `network` to true; the placeholders
// ${home}, ${xlings_home}, ${subosdir} and ${projectdir} expanded, relative paths against `dir`.
nlohmann::json resolve(const nlohmann::json& declared, const fs::path& dir, const fs::path& subosDir,
                       const fs::path& projectRoot);

// An install takes it (null: none declared) into a scope's state file.
std::expected<void, std::string> take(const fs::path& stateFile, const nlohmann::json& resolved);

// The state file a scope's install takes it into: a project's state, else the home environment's
// content file.
fs::path state_file(const fs::path& projectRoot, const fs::path& subosDir);

// What the scope this process acts on took: the environment its programs start in; none when it
// declares no isolation; an error when its state cannot be read (a program then does not start).
std::expected<std::optional<luban::subos::kit::Environment>, std::string> taken();

}  // namespace xlings::view::isolation
