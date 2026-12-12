export module xlings.platform.stream;

import std;

export namespace xlings::platform::stream {
// Output callbacks receive byte chunks of at most 4096 bytes as they arrive, separately
// for stdout and stderr. stdin is closed; the argv never passes through a shell.
// The child runs in a unit of its own and, where the system can start one so,
// without a controlling terminal -- what it would ask a person fails instead of
// waiting. Once it ended, its unit is ended and its streams are read a second more.
int run(const std::vector<std::string>& argv,
        const std::function<void(std::string_view, std::string_view)>& output,
        const std::function<bool()>& cancelled = {});
}
