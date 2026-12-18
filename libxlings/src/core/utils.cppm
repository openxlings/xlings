export module xlings.core.utils;

import std;

export namespace xlings::utils {

[[nodiscard]] std::string get_env_or_default(std::string_view name, std::string_view defaultValue = "");

// THE VARIABLES THE CORE STATES for itself and the programs it starts (design 2026-12-18 D7). In
// the xlings program they are its own environment. In a program that links libxlings
// (`embed_environment()`, said when a home is opened, before the core reads anything) that
// program's environment stays as it is: what the core states reaches the programs it starts through
// luban.platform's children's overlay, and every reading below answers from there. An XLINGS_HOME
// written into mcpp's own environment pointed the programs `mcpp test` runs at mcpp's registry.
void set_env(const std::string& name, const std::string& value);
void unset_env(const std::string& name);
void embed_environment();
[[nodiscard]] bool environment_embedded();
// std::getenv's shape over the same reading: a pointer that stays valid for the process, null when
// the variable is not set.
[[nodiscard]] const char* env_cstr(std::string_view name);

// A variable of this process's environment, asked as the running system compares names: without
// regard to case on Windows, where the C library of an ok image is case-sensitive.
[[nodiscard]] std::optional<std::string> env_value(std::string_view name);

// Whether the variable EXISTS in the environment -- empty or not.
//
// `get_env_or_default` cannot answer this: it returns "" both for a variable
// that is unset and for one the user deliberately exported empty. The `set`
// env op needs the difference. An explicit `export FOO=` is a value the user
// chose, so `set` must leave it alone; collapsing the two made the four
// backends disagree, since `${VAR:=v}` and a `-not $env:VAR` test overwrite an
// empty value while fish's `set -q` does not.
[[nodiscard]] bool env_is_set(const std::string& name);

// A path as the system shows it: Windows separates with '\' even from an image, whose
// std::filesystem keeps '/'.
[[nodiscard]] std::string native_path_string(const std::filesystem::path& path);

[[nodiscard]] std::string strip_ansi(const std::string& str);

[[nodiscard]] std::string trim_string(const std::string& str);

[[nodiscard]] std::vector<std::string> split_string(const std::string& str, char delimiter);


std::string ask_input(const std::string& prompt, const std::string& defaultValue = "");

void print_separator(const std::string& title);

} // export namespace xlings::utils
