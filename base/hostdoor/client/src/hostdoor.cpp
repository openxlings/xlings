module luban.hostdoor;

import std;
import nlohmann.json;
import mcpplibs.os;

namespace os = mcpplibs::os;

namespace luban::hostdoor {

Answer Answer::ok(json value) { Answer a; a.kind = Kind::Ok; a.value = std::move(value); return a; }
Answer Answer::unavailable(std::string why) { Answer a; a.kind = Kind::Unavailable; a.reason = std::move(why); return a; }
Answer Answer::failed(std::string why) { Answer a; a.kind = Kind::Failed; a.reason = std::move(why); return a; }

std::string encode(const Request& request) {
    json j = json::object();
    j["door"] = kProtocol;
    j["verb"] = request.verb;
    j["args"] = request.args;
    return j.dump();
}

std::optional<Request> decode_request(std::string_view bytes) {
    auto j = json::parse(bytes, nullptr, false);
    if (j.is_discarded() || !j.is_object() || !j.contains("verb") || !j["verb"].is_string()) return std::nullopt;
    Request r;
    r.verb = j["verb"].get<std::string>();
    if (j.contains("args") && j["args"].is_object()) r.args = j["args"];
    return r;
}

std::string encode(const Answer& answer) {
    json j = json::object();
    switch (answer.kind) {
        case Answer::Kind::Ok: j["ok"] = answer.value; break;
        case Answer::Kind::Unavailable: j["unavailable"] = answer.reason; break;
        case Answer::Kind::Failed: j["failed"] = answer.reason; break;
    }
    return j.dump();
}

Answer decode_answer(std::string_view bytes) {
    auto j = json::parse(bytes, nullptr, false);
    if (!j.is_discarded() && j.is_object()) {
        if (j.contains("ok")) return Answer::ok(j["ok"]);
        if (j.contains("unavailable") && j["unavailable"].is_string())
            return Answer::unavailable(j["unavailable"].get<std::string>());
        if (j.contains("failed") && j["failed"].is_string()) return Answer::failed(j["failed"].get<std::string>());
    }
    const auto shown = bytes.substr(0, 120);
    return Answer::failed(std::format("the door answered what is not an answer: {}", shown));
}

void Provider::offer(std::string verb, Handler handler) {
    declined_.erase(verb);
    offered_.insert_or_assign(std::move(verb), std::move(handler));
}

void Provider::decline(std::string verb, std::string reason) {
    offered_.erase(verb);
    declined_.insert_or_assign(std::move(verb), std::move(reason));
}

json Provider::hello() const {
    json verbs = json::object();
    for (auto const& [verb, handler] : offered_) verbs[verb] = json{{"available", true}};
    for (auto const& [verb, why] : declined_) verbs[verb] = json{{"available", false}, {"reason", why}};
    json j = json::object();
    j["door"] = kProtocol;
    j["verbs"] = std::move(verbs);
    return j;
}

Answer Provider::answer(Request& request) const {
    if (request.verb == "hello") return Answer::ok(hello());
    if (auto it = offered_.find(request.verb); it != offered_.end()) return it->second(request);
    if (auto it = declined_.find(request.verb); it != declined_.end()) return Answer::unavailable(it->second);
    return Answer::unavailable(std::format("this door has no verb '{}'", request.verb));
}

void Provider::serve(os::channel::endpoint& channel) const {
    for (;;) {
        auto got = channel.receive();
        if (!got) return;   // closed, or the channel failed: nothing more to answer
        Answer a;
        if (auto request = decode_request(got->bytes)) {
            request->streams = std::move(got->streams);
            a = answer(*request);
        } else {
            a = Answer::failed("the door received what is not a request");
        }
        std::vector<const os::channel::endpoint*> channels;
        for (auto const& c : a.channels) channels.push_back(&c);
        std::vector<const os::channel::stream*> streams;
        for (auto const& st : a.streams) streams.push_back(&st);
        if (!channel.send(encode(a), channels, streams)) return;
    }
}

namespace {

class InProcess final : public Transport {
public:
    explicit InProcess(const Provider& p) : provider_(p) {}
    Answer call(Request request) override { return provider_.answer(request); }
private:
    const Provider& provider_;
};

class Unreachable final : public Transport {
public:
    explicit Unreachable(std::string why) : why_(std::move(why)) {}
    Answer call(Request) override { return Answer::unavailable(why_); }
private:
    std::string why_;
};

class Channel final : public Transport {
public:
    explicit Channel(os::channel::endpoint ch) : channel_(std::move(ch)) {}
    Channel(os::channel::endpoint ch, os::process::process door)
        : channel_(std::move(ch)), door_(std::move(door)) {}
    ~Channel() override {
        channel_.close();
        if (door_) (void)door_->wait();
    }
    Answer call(Request request) override {
        std::scoped_lock lock(mutex_);
        std::vector<const os::channel::stream*> streams;
        for (auto const& s : request.streams) streams.push_back(&s);
        if (auto sent = channel_.send(encode(request), {}, streams); !sent)
            return Answer::failed(std::format("the door could not be asked: {}", sent.error().message()));
        auto got = channel_.receive();
        if (!got) return Answer::failed(std::format("the door did not answer: {}", got.error().message()));
        auto a = decode_answer(got->bytes);
        a.channels = std::move(got->channels);
        a.streams = std::move(got->streams);
        return a;
    }
private:
    std::mutex mutex_;
    os::channel::endpoint channel_;
    std::optional<os::process::process> door_;
};

}  // namespace

std::unique_ptr<Transport> in_process(const Provider& provider) { return std::make_unique<InProcess>(provider); }
std::unique_ptr<Transport> unreachable(std::string reason) { return std::make_unique<Unreachable>(std::move(reason)); }
std::unique_ptr<Transport> over(os::channel::endpoint channel) { return std::make_unique<Channel>(std::move(channel)); }

std::unique_ptr<Transport> start(const std::filesystem::path& program, std::vector<std::string> args,
                                 std::optional<std::vector<std::pair<std::string, std::string>>> env) {
    if (auto have = os::channel::available(); !have)
        return unreachable(std::format("no channel to a door here: {}", have.error().message()));
    auto ends = os::channel::endpoint::pair();
    if (!ends) return unreachable(std::format("no channel to a door: {}", ends.error().message()));
    os::process::spawn_options o;
    o.program = program;
    o.args = std::move(args);
    if (env) {
        o.clear_env = true;
        for (auto& [k, v] : *env) o.env.emplace_back(std::move(k), std::move(v));
    }
    o.input_channel = &ends->second;
    o.out = os::process::stdio::inherit;
    o.err = os::process::stdio::inherit;
    o.bound_lifetime = true;
    auto door = os::process::process::spawn(o);
    ends->second.close();
    if (!door)
        return unreachable(std::format("the door {} could not be started: {}", program.string(), door.error().message()));
    return std::make_unique<Channel>(std::move(ends->first), std::move(*door));
}

Client::Client(std::unique_ptr<Transport> transport) : transport_(std::move(transport)) {}

Answer Client::call(std::string verb, json args, std::vector<os::channel::stream> streams) {
    Request r{std::move(verb), std::move(args), std::move(streams)};
    return transport_->call(std::move(r));
}

std::optional<std::string> Client::unavailable(std::string_view verb) {
    if (!hello_) {
        auto a = call("hello");
        if (!a) return a.reason.empty() ? std::string("the door did not say hello") : a.reason;
        hello_ = a.value;
    }
    auto const& verbs = (*hello_)["verbs"];
    if (!verbs.is_object() || !verbs.contains(std::string(verb)))
        return std::format("this door has no verb '{}'", verb);
    auto const& v = verbs[std::string(verb)];
    if (v.value("available", false)) return std::nullopt;
    return v.value("reason", std::string("unavailable"));
}

}  // namespace luban::hostdoor
