module xlings.platform;

import std;
import mcpplibs.os;

namespace xlings {

namespace platform {

std::string_view exe_suffix() { return mcpplibs::os::conventions().exe_suffix; }

std::string_view null_device() {
    return mcpplibs::os::host() == mcpplibs::os::platform::windows ? "NUL" : "/dev/null";
}

char path_separator() { return mcpplibs::os::conventions().path_list_separator; }

std::string_view os_name() {
    switch (mcpplibs::os::host()) {
        case mcpplibs::os::platform::windows: return "windows";
        case mcpplibs::os::platform::macos:   return "macosx";
        default:                              return "linux";
    }
}

// Where xlings was started. A directory removed under the caller has no name: the start is not
// refused for it, and the run directory is the file system's root (as a program started from there
// runs, mcpplibs.os 0.4.11).
std::string gRundir = [] {
    std::error_code ec;
    auto here = std::filesystem::current_path(ec);
    return ec || here.empty() ? std::string("/") : here.string();
}();


std::string_view list_default(std::string_view var) {
    if constexpr (is_windows) return {};
    if (var == "XDG_DATA_DIRS") return "/usr/local/share:/usr/share";
    if (var == "XDG_CONFIG_DIRS") return "/etc/xdg";
    return {};
}

std::string prepend_to_list(std::string_view var, std::string_view front, std::string_view existing, char separator) {
    const auto rest = existing.empty() ? list_default(var) : existing;
    if (rest.empty()) return std::string(front);
    if (front.empty()) return std::string(rest);
    return std::format("{}{}{}", front, separator, rest);
}

bool remove_empty_directory(const std::filesystem::path& path) {
    // A directory and nothing in it: std::filesystem::remove refuses a directory with entries.
    std::error_code ec;
    if (!std::filesystem::is_directory(std::filesystem::symlink_status(path, ec))) return false;
    return std::filesystem::remove(path, ec) && !ec;
}


[[nodiscard]] std::optional<SudoInvoker> parse_sudo_env() {
        const char* su = std::getenv("SUDO_UID");
        const char* sg = std::getenv("SUDO_GID");
        if (!su || !sg || *su == '\0' || *sg == '\0') return std::nullopt;
        char* end = nullptr;
        unsigned long uid = std::strtoul(su, &end, 10);
        if (end == su || *end != '\0') return std::nullopt;
        end = nullptr;
        unsigned long gid = std::strtoul(sg, &end, 10);
        if (end == sg || *end != '\0') return std::nullopt;
        const char* user = std::getenv("SUDO_USER");
        return SudoInvoker{ static_cast<unsigned int>(uid),
                            static_cast<unsigned int>(gid),
                            user ? std::string{user} : std::string{} };
    }

[[nodiscard]] std::optional<SudoInvoker> sudo_invoker() {
        if (!platform_impl::is_root()) return std::nullopt;
        return parse_sudo_env();
    }

[[nodiscard]] std::string target_home() {
        if (auto inv = sudo_invoker()) {
            if (auto h = platform_impl::home_for_user_(inv->user); !h.empty())
                return h;
            if (!inv->user.empty()) return "/home/" + inv->user;
        }
        return platform_impl::get_home_dir();
    }

void chown_to_invoker(const std::filesystem::path& path, bool recursive) {
        auto inv = sudo_invoker();
        if (!inv) return;
        std::error_code ec;
        if (!std::filesystem::exists(path, ec)) return;
        platform_impl::lchown_path_(path, inv->uid, inv->gid);
        if (recursive && std::filesystem::is_directory(path, ec)) {
            for (auto it = std::filesystem::recursive_directory_iterator(
                     path,
                     std::filesystem::directory_options::skip_permission_denied,
                     ec);
                 !ec && it != std::default_sentinel; it.increment(ec)) {
                platform_impl::lchown_path_(it->path(), inv->uid, inv->gid);
            }
        }
    }

[[nodiscard]] std::string get_rundir() {
        return gRundir;
    }

void set_rundir(const std::string& dir) {
        gRundir = dir;
    }

[[nodiscard]] std::string get_system_language() {
        // Read the environment, NOT `std::locale("")`.
        //
        // The previous implementation constructed `std::locale("")` and, on
        // failure, `catch`-ed into `return "en"`. Measured on both libcs:
        //
        //     LANG=en_US.UTF-8   setlocale(LC_ALL,"")   std::locale("")
        //     glibc dynamic      (null)                 threw "name not valid"
        //     musl static        en_US.UTF-8            threw "name not valid"
        //
        // musl's `newlocale()` supports only C/POSIX, so libstdc++'s
        // `_S_create_c_locale` throws for every real locale name -- and the
        // released Linux binary IS static musl. glibc is no better in
        // practice: it depends on whether that exact locale was generated on
        // the target machine. So "auto" could only ever return "en", and
        // "the system really is English" and "detection failed outright"
        // produced identical output. A feature with a built-in bug nobody
        // could observe.
        //
        // The environment variables are the actual contract on POSIX and cost
        // nothing to read. Windows has no LANG, so it asks the OS directly
        // (see platform_impl::user_ui_language).
        auto tag = platform_impl::user_ui_language();  // e.g. "zh-CN"; Windows only
        if (tag.empty()) {
            // Precedence per POSIX: LC_ALL overrides everything, LC_MESSAGES is
            // the category that governs diagnostics, LANG is the fallback default.
            for (const char* key : { "LC_ALL", "LC_MESSAGES", "LANG" }) {
                if (const char* v = std::getenv(key); v && *v) { tag = v; break; }
            }
        }

        // "C" and "POSIX" are the explicit request for no localisation.
        if (tag.empty() || tag == "C" || tag == "POSIX") return "en";

        // zh_CN.UTF-8 / zh-CN / zh@pinyin -> zh
        if (auto pos = tag.find_first_of("_-.@"); pos != std::string::npos) {
            tag.resize(pos);
        }
        for (auto& ch : tag) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        return tag.empty() ? "en" : tag;
    }

std::pair<int, std::string> run_command_capture(const std::string& cmd) {
        return platform_impl::run_command_capture(cmd);
    }

[[nodiscard]] std::string host_glibc_version() {
        if constexpr (!is_linux) return {};
        auto [rc, out] = run_command_capture(
            "/usr/bin/getconf GNU_LIBC_VERSION 2>/dev/null");
        if (rc != 0) return {};
        const auto pos = out.find("glibc ");
        if (pos == std::string::npos) return {};
        std::string v = out.substr(pos + 6);
        while (!v.empty() && (v.back() == '\n' || v.back() == '\r'
                              || v.back() == ' '))
            v.pop_back();
        if (v.empty()
            || v.find_first_not_of("0123456789.") != std::string::npos)
            return {};
        return v;
    }

void set_tui_mode(bool enabled) {
        tui_mode_.store(enabled, std::memory_order_relaxed);
    }

bool is_tui_mode() {
        return tui_mode_.load(std::memory_order_relaxed);
    }







int exec(const std::string& cmd) {
        std::string actual_cmd = cmd;
        if (tui_mode_.load(std::memory_order_relaxed)) {
            actual_cmd += std::format(" >{} 2>&1", null_device());
        }
        return platform_impl::system_status_code(std::system(actual_cmd.c_str()));
    }

std::vector<std::string> shell_command_argv(
        std::string_view shell, std::string_view command, bool interactive) {
        std::vector<std::string> argv{std::string(shell)};
        if (interactive) {
            if constexpr (!is_windows) argv.push_back("-i");
        } else if (shell.find("powershell") != std::string_view::npos
                   || shell.find("pwsh") != std::string_view::npos) {
            argv.insert(argv.end(), {"-NoLogo", "-NonInteractive", "-Command",
                                     std::string(command)});
        } else if (shell.find("cmd") != std::string_view::npos) {
            argv.insert(argv.end(), {"/d", "/s", "/c", std::string(command)});
        } else {
            argv.insert(argv.end(), {"-c", std::string(command)});
        }
        return argv;
    }

std::vector<std::string> shell_candidates() {
        if (const auto* configured = std::getenv("XLINGS_SHELL");
            configured && *configured) {
            return {std::string(configured)};
        }
        if constexpr (is_windows) {
            return {"pwsh.exe", "powershell.exe", "cmd.exe"};
        } else if constexpr (is_macos) {
            const auto* shell = std::getenv("SHELL");
            return {shell && *shell ? std::string(shell) : std::string("/bin/zsh"),
                    "/bin/zsh", "/bin/sh"};
        } else {
            const auto* shell = std::getenv("SHELL");
            return {shell && *shell ? std::string(shell) : std::string("/bin/sh"),
                    "/bin/sh"};
        }
    }

std::string resolve_shell() { return shell_candidates().front(); }

    // Replace this process with an interactive shell. POSIX only, and it does
    // not return on success.
    //
    // This is not an optimisation. exec(2) hands the terminal to the shell
    // outright: it becomes the foreground process group leader, job control
    // and Ctrl-Z work, Ctrl-C reaches only the shell, and `exit` returns
    // straight to the parent shell with the original environment. Running the
    // same shell as a forked child that xlings then waits on leaves xlings in
    // the foreground process group, so SIGINT is delivered to it as well and
    // it can die on its default disposition while the child still owns the
    // tty -- two readers on one terminal.
    //
    // Windows has no exec, so `subos use` there really does have to park on
    // WaitForSingleObject; that is a genuine platform difference and the only
    // reason the two families diverge here.



bool elevation_needs_no_question() {
    if (is_elevated()) return true;
    if constexpr (is_windows) return false;
    // `-n`: fail instead of prompting. Output discarded: only the answer counts.
    return run_command_capture("sudo -n true 2>&1").first == 0;
}



int run_shell(std::string_view command, bool interactive) {
        if constexpr (!is_windows) {
            if (interactive) return exec_replace_interactive_shell();
        }
        return run_shell_command(command, interactive);
    }

[[nodiscard]] std::optional<std::vector<std::string>> split_plain_words(std::string_view cmd) {
    std::vector<std::string> words;
    std::string word;
    bool in_word = false;
    for (std::size_t i = 0; i < cmd.size(); ++i) {
        const char c = cmd[i];
        if (c == ' ' || c == '\t') {
            if (in_word) { words.push_back(std::move(word)); word.clear(); in_word = false; }
            continue;
        }
        in_word = true;
        if (c == '\'') {
            const auto end = cmd.find('\'', i + 1);
            if (end == std::string_view::npos) return std::nullopt;
            word.append(cmd.substr(i + 1, end - i - 1));
            i = end;
        } else if (c == '"') {
            for (++i;; ++i) {
                if (i >= cmd.size()) return std::nullopt;
                if (cmd[i] == '"') break;
                if (cmd[i] == '$' || cmd[i] == '`') return std::nullopt;
                if (cmd[i] == '\\' && i + 1 < cmd.size() && std::string_view("\"\\$`").contains(cmd[i + 1])) ++i;
                word += cmd[i];
            }
        } else if (c == '\\') {
            if (i + 1 >= cmd.size()) return std::nullopt;
            word += cmd[++i];
        } else if (std::string_view("|&;<>()$`*?[]{}~#!\n=").contains(c) && !(c == '=' && !words.empty())) {
            // Shell syntax -- and `NAME=value cmd`, an assignment only a shell makes.
            return std::nullopt;
        } else {
            word += c;
        }
    }
    if (in_word) words.push_back(std::move(word));
    if (words.empty()) return std::nullopt;
    return words;
}

[[nodiscard]] std::string shell_quote(const std::string& arg) {
    if constexpr (is_windows) {
        if (!arg.empty() && arg.find_first_of(" \t\n\"") == std::string::npos)
            return arg;
        // MSVC CRT argv quoting: wrap in double quotes, escape \ before " and trailing \.
        std::string result = "\"";
        for (auto it = arg.begin(); ; ++it) {
            std::size_t num_backslashes = 0;
            while (it != arg.end() && *it == '\\') {
                ++it;
                ++num_backslashes;
            }
            if (it == arg.end()) {
                result.append(num_backslashes * 2, '\\');
                break;
            } else if (*it == '"') {
                result.append(num_backslashes * 2 + 1, '\\');
                result += '"';
            } else {
                result.append(num_backslashes, '\\');
                result += *it;
            }
        }
        result += '"';
        return result;
    } else {
        // POSIX sh: single-quote wrapping neutralises all special characters.
        std::string result = "'";
        for (char c : arg) {
            if (c == '\'')
                result += "'\\''";
            else
                result += c;
        }
        result += "'";
        return result;
    }
    }


[[nodiscard]] std::string read_file_to_string(const std::string& filepath) {
        auto content = read_file(std::filesystem::path(filepath));
        if (!content) throw std::runtime_error("Failed to open file: " + filepath);
        return std::move(*content);
    }

std::string windows_quote_arg(std::string_view arg) {
    if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string_view::npos) return std::string(arg);
    std::string quoted = "\"";
    std::size_t backslashes = 0;
    for (const char c : arg) {
        if (c == '\\') { ++backslashes; continue; }
        // Before a quote, each backslash doubles and one more escapes the quote.
        quoted.append(c == '"' ? backslashes * 2 + 1 : backslashes, '\\');
        backslashes = 0;
        quoted += c;
    }
    // Before the closing quote they double, so it still closes.
    quoted.append(backslashes * 2, '\\');
    quoted += '"';
    return quoted;
}

std::string windows_command_line(std::span<const std::string> argv) {
    std::string line;
    for (const auto& arg : argv) {
        if (!line.empty()) line += ' ';
        line += windows_quote_arg(arg);
    }
    return line;
}

bool is_command_script(const std::filesystem::path& program) {
    auto ext = program.extension().string();
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".bat" || ext == ".cmd";
}

std::string command_interpreter_problem(std::span<const std::string> args) {
    constexpr std::string_view syntax = "%^&|<>\"\r\n";
    for (std::size_t i = 0; i < args.size(); ++i)
        if (const auto at = args[i].find_first_of(syntax); at != std::string::npos) {
            const char c = args[i][at];
            const auto shown = c == '\r' ? std::string("a carriage return")
                             : c == '\n' ? std::string("a line feed")
                             : std::format("`{}`", c);
            return std::format("argument {} ('{}') holds {}, which the command interpreter reads as its own syntax",
                               i + 1, args[i], shown);
        }
    return {};
}

std::string command_script_problem(std::span<const std::string> argv) {
    if (argv.empty() || !is_command_script(argv.front())) return {};
    auto problem = command_interpreter_problem(argv.subspan(1));
    if (!problem.empty())
        problem += std::format("; {} is a command script, which receives its arguments through cmd.exe",
                               std::filesystem::path(argv.front()).filename().string());
    return problem;
}

std::string windows_script_command_line(std::span<const std::string> argv) {
    std::string inner;
    for (std::size_t i = 0; i < argv.size(); ++i) {
        if (i) inner += ' ';
        const auto& arg = argv[i];
        if (i == 0 || arg.empty() || arg.find_first_of(" \t,;=") != std::string::npos)
            inner += '"' + arg + '"';
        else
            inner += arg;
    }
    return "/d /v:off /s /c \"" + inner + "\"";
}

std::expected<void, std::string> rename_no_replace(const std::filesystem::path& from,
                                                       const std::filesystem::path& to) {
        return publish_no_replace(from, to, fs_caps(to.parent_path().empty() ? std::filesystem::path(".") : to.parent_path()));
    }

std::filesystem::path read_symlink(const std::filesystem::path& path, std::error_code& error) {
    namespace fs = std::filesystem;
    for (int attempt = 0; attempt < 64; ++attempt) {
        auto target = fs::read_symlink(path, error);
        if (!error || !is_macos || error != std::errc::invalid_argument) return target;
        std::this_thread::yield();
    }
    return {};
}


void write_file_atomic(const std::string& filepath, const std::string& content) {
        namespace fs = std::filesystem;
        std::error_code ec;

        // Resolve symlinks and write through to the real file. Shell rc files
        // are commonly symlinks into a dotfiles repo; renaming over the link
        // would replace it with a regular file and silently detach the user's
        // dotfiles. The hop limit keeps a symlink cycle from spinning.
        fs::path target(filepath);
        for (int hops = 0; hops < 16; ++hops) {
            ec.clear();
            if (!fs::is_symlink(target, ec) || ec) break;
            auto next = fs::read_symlink(target, ec);
            if (ec) break;
            target = next.is_absolute() ? next : target.parent_path() / next;
        }

        auto dir = target.parent_path();
        if (dir.empty()) dir = fs::path(".");

        fs::path staging;
        std::FILE* fp = nullptr;
        std::random_device random;
        for (int attempt = 0; attempt < 16; ++attempt) {
            staging = dir / ("." + target.filename().string() + ".xlings-tmp." +
                             std::to_string(platform_impl::get_pid()) + "." +
                             std::format("{:08x}{:08x}", random(), random()));
            bool taken = false;
            fp = platform_impl::create_new_file(staging, taken);
            if (!fp) {
                if (taken) continue;
                throw std::runtime_error("Failed to create staging file: " + filepath);
            }
            break;
        }
        if (!fp) throw std::runtime_error("Failed to create unique staging file: " + filepath);
        bool ok = std::fwrite(content.data(), 1, content.size(), fp) == content.size();
        if (ok) ok = std::fflush(fp) == 0;
        if (ok) ok = platform_impl::flush_to_disk(fp);
        if (std::fclose(fp) != 0) ok = false;
        if (!ok) {
            ec.clear();
            fs::remove(staging, ec);
            throw std::runtime_error("Failed to write file: " + filepath);
        }

        ec.clear();
        if (auto st = fs::status(target, ec); !ec && fs::exists(st)) {
            std::error_code permEc;
            fs::permissions(staging, st.permissions(), fs::perm_options::replace, permEc);
            if (permEc) {
                fs::remove(staging, ec);
                throw std::runtime_error("Failed to preserve file permissions: " + filepath);
            }
        }

        ec = platform_impl::replace_file(staging, target);
        if (ec) {
            std::error_code rmEc;
            fs::remove(staging, rmEc);
            throw std::runtime_error("Failed to write file: " + filepath);
        }
        sync_directory(dir);
    }





void write_string_to_file(const std::string& filepath, const std::string& content) {
        write_file_atomic(filepath, content);
    }

}

}
