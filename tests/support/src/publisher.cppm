// A server of files on this machine's loopback: what a case publishes, for a client that fetches it.
export module xlings.test.support.publisher;

import std;
import luban.platform;

export namespace xlings::test::support {

using namespace std::chrono_literals;

inline constexpr int kAlways = std::numeric_limits<int>::max();

// The files put on it, and a number of requests for one answered 503 first.
class Publisher {
public:
    Publisher() {
        auto listener = luban::platform::LoopbackListener::open();
        if (!listener) throw std::runtime_error(listener.error());
        listener_ = std::move(*listener);
        port_ = listener_.port();
        thread_ = std::jthread([this](std::stop_token stop) {
            while (!stop.stop_requested())
                if (auto client = listener_.accept(20ms); client && *client) answer_(**client);
        });
    }
    std::string url() const { return std::format("http://127.0.0.1:{}", port_); }
    void put(const std::string& name, std::string body) {
        const std::scoped_lock lock(mutex_);
        files_[name] = std::move(body);
    }
    // How many requests for `name` there were.
    int asked(const std::string& name) {
        const std::scoped_lock lock(mutex_);
        return asked_[name];
    }
    // The next `times` requests for a name that begins so are answered 503.
    void refuse(std::string prefix, int times) {
        const std::scoped_lock lock(mutex_);
        refused_ = std::move(prefix);
        times_ = times;
    }

private:
    void answer_(luban::platform::TcpStream& client) {
        std::string request;
        std::array<char, 2048> buffer{};
        for (const auto until = std::chrono::steady_clock::now() + 5s;
             request.find("\r\n\r\n") == std::string::npos && std::chrono::steady_clock::now() < until;) {
            const auto got = client.poll_receive(buffer, 50ms);
            if (!got || (*got && **got == 0)) return;
            if (*got) request.append(buffer.data(), **got);
        }
        const auto from = request.find(" /") + 2, to = request.find(' ', from);
        if (from < 2 || to == std::string::npos) return;
        const auto [status, body] = file_(request.substr(from, to - from));
        const auto head = std::format("HTTP/1.1 {}\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", status, body.size());
        (void)client.send_all(head, 5s);
        if (!request.starts_with("HEAD ")) (void)client.send_all(body, 5s);
    }
    std::pair<std::string, std::string> file_(const std::string& name) {
        const std::scoped_lock lock(mutex_);
        ++asked_[name];
        if (times_ > 0 && !refused_.empty() && name.starts_with(refused_)) {
            if (times_ != kAlways) --times_;
            return {"503 Service Unavailable", "later"};
        }
        const auto it = files_.find(name);
        return it == files_.end() ? std::pair{std::string("404 Not Found"), std::string("no")} : std::pair{std::string("200 OK"), it->second};
    }

    std::mutex mutex_;
    std::map<std::string, std::string> files_;
    std::map<std::string, int> asked_;
    std::string refused_;
    int times_ { 0 };
    luban::platform::LoopbackListener listener_;
    std::uint16_t port_ { 0 };
    std::jthread thread_;
};

// A server that takes every connection and says nothing on it.
class Silent {
public:
    Silent() {
        auto listener = luban::platform::LoopbackListener::open();
        if (!listener) throw std::runtime_error(listener.error());
        listener_ = std::move(*listener);
        port_ = listener_.port();
        thread_ = std::jthread([this](std::stop_token stop) {
            std::vector<luban::platform::TcpStream> held;
            while (!stop.stop_requested())
                if (auto client = listener_.accept(20ms); client && *client) {
                    held.push_back(std::move(**client));
                    ++connections_;
                }
        });
    }
    std::string host() const { return std::format("127.0.0.1:{}", port_); }
    // `https`: the way every host outside this machine is asked.
    std::string url() const { return "https://" + host(); }
    int connections() const { return connections_; }

private:
    std::atomic<int> connections_ { 0 };
    luban::platform::LoopbackListener listener_;
    std::uint16_t port_ { 0 };
    std::jthread thread_;
};

}  // namespace xlings::test::support
