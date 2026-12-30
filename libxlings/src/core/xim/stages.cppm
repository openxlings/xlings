// What an install spends its time on (design 2026-12-29 D276): fetching, extracting, the recipes' hooks, and registering
// what was installed. Counted for the command and stated with its summary (`install_summary.timing`); the operation log
// has each part of it (luban.journal).
export module xlings.core.xim.stages;

import std;

export namespace xlings::xim::stages {

enum class Stage : std::size_t { Fetch, Unpack, Hooks, Register };

// The time until it goes counts for the stage. Extractions go on beside each other, so theirs is a sum.
class Timed {
public:
    explicit Timed(Stage stage);
    ~Timed();
    Timed(const Timed&) = delete;
    Timed& operator=(const Timed&) = delete;

private:
    Stage stage_;
    std::chrono::steady_clock::time_point since_;
};

struct Times {
    std::chrono::milliseconds fetch, unpack, hooks, registration;
};
// Since the process began, or since this was asked last.
Times take();

}  // namespace xlings::xim::stages

module :private;

namespace xlings::xim::stages {

namespace {
std::array<std::atomic<std::int64_t>, 4>& spent_() {
    static std::array<std::atomic<std::int64_t>, 4> nanoseconds{};
    return nanoseconds;
}
}  // namespace

Timed::Timed(Stage stage) : stage_(stage), since_(std::chrono::steady_clock::now()) {}
Timed::~Timed() {
    spent_()[static_cast<std::size_t>(stage_)] +=
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - since_).count();
}

Times take() {
    const auto of = [](Stage stage) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::nanoseconds(spent_()[static_cast<std::size_t>(stage)].exchange(0)));
    };
    return { of(Stage::Fetch), of(Stage::Unpack), of(Stage::Hooks), of(Stage::Register) };
}

}  // namespace xlings::xim::stages
