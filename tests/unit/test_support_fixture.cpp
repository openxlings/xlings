// The tests' HTTP fixture (xlings.test.support.fixture): a loopback server that serves a
// directory's files exactly and nothing outside it, and the product's loopback client against it
// (TEST-HTTP-FIXTURE).
import xlings.test.support;
import std;
import xlings.platform;
import xlings.test.support.fixture;
import xlings.platform.loopback_http;
import xlings.libs.json;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;
namespace fixture = xlings::test::fixture;
namespace http = xlings::platform::loopback_http;

namespace {
std::expected<std::string, std::string> fetch(std::uint16_t port, std::string request) {
    auto connection = xlings::platform::TcpStream::connect_loopback(port);
    if (!connection) return std::unexpected(connection.error());
    auto sent = connection->send_all(request, std::chrono::seconds(2));
    if (!sent) return std::unexpected(sent.error());
    std::string response;
    std::array<char, 4096> bytes{};
    for (;;) {
        auto read = connection->receive(bytes, std::chrono::seconds(2));
        if (!read) return std::unexpected(read.error());
        if (*read == 0) return response;
        response.append(bytes.data(), *read);
    }
}
}

UTest TestFixture__RealLoopbackServerServesExactBytesAndStopsWithItsOwner{"TestFixture.RealLoopbackServerServesExactBytesAndStopsWithItsOwner", tag{"area:testkit"}, clause{"TEST-HTTP-FIXTURE"}, [] {
    auto home = tk::Home::isolated("http-fixture");
    const std::string payload{"payload\0binary", 14};
    tk::write_file(home.root() / "fixture/payload.bin", payload);
    auto server = fixture::Server::start(home.root() / "fixture");
    expect(fatal(static_cast<bool>(server))) << server.error();
    const auto port = server->port();
    expect(ne(port, 0));
    expect(eq(server->url(), "http://127.0.0.1:" + std::to_string(port)));
    for (int attempt = 0; attempt < 3; ++attempt) {
        const auto response = fetch(port, "GET /payload.bin HTTP/1.1\r\nHost: localhost\r\n\r\n");
        expect(fatal(static_cast<bool>(response))) << response.error();
        const auto header = response->find("\r\n\r\n");
        expect(fatal(ne(header, std::string::npos)));
        expect(static_cast<bool>(response->starts_with("HTTP/1.1 200 OK\r\n")));
        expect(eq(response->substr(header + 4), payload));
        expect(ne(response->find("Content-Length: 14\r\n"), std::string::npos));
    }
    const auto head = fetch(port, "HEAD /payload.bin HTTP/1.1\r\n\r\n");
    expect(fatal(static_cast<bool>(head))) << head.error();
    expect(static_cast<bool>(head->ends_with("\r\n\r\n")));
    expect(ne(head->find("Content-Length: 14\r\n"), std::string::npos));
    server->stop();
    expect(!static_cast<bool>(xlings::platform::TcpStream::connect_loopback(port, std::chrono::milliseconds(200))));
}};

UTest TestFixture__RejectsTraversalMalformedPathsAndSymlinkEscapes{"TestFixture.RejectsTraversalMalformedPathsAndSymlinkEscapes", tag{"area:testkit"}, clause{"TEST-HTTP-FIXTURE"}, [] {
    auto home = tk::Home::isolated("http-boundary");
    tk::write_file(home.root() / "fixture/ok.txt", "ok");
    tk::write_file(home.root() / "secret.txt", "private");
    const auto root = home.root() / "fixture";
    expect(eq(fixture::respond(root, "GET /ok.txt?query=1 HTTP/1.1\r\n\r\n").body, "ok"));
    for (const auto* url : {"/../secret.txt", "/%2e%2e/secret.txt", "/%2Fetc/passwd", "/bad%00name",
                            "/bad%xxname", "/C:%5csecret.txt", "/%5csecret.txt"})
        expect(eq(fixture::respond(root, std::string("GET ") + url + " HTTP/1.1\r\n\r\n").status, 403)) << url;
    expect(eq(fixture::respond(root, "POST /ok.txt HTTP/1.1\r\n\r\n").status, 405));
    expect(eq(fixture::respond(root, "GET /ok.txt nonsense\r\n\r\n").status, 400));
    expect(eq(fixture::respond(root, "GET /absent.txt HTTP/1.1\r\n\r\n").status, 404));
    std::error_code ec;
    std::filesystem::create_symlink(home.root() / "secret.txt", root / "escape.txt", ec);
    if (!ec) expect(eq(fixture::respond(root, "GET /escape.txt HTTP/1.1\r\n\r\n").status, 403));
}};

UTest TestFixture__ConcurrentOwnersReserveDifferentPortsAndSlowRequestsCannotBlockShutdown{"TestFixture.ConcurrentOwnersReserveDifferentPortsAndSlowRequestsCannotBlockShutdown", tag{"area:testkit"}, clause{"TEST-HTTP-FIXTURE"}, [] {
    auto home = tk::Home::isolated("http-lifecycle");
    auto first = fixture::Server::start(home.root());
    auto second = fixture::Server::start(home.root());
    expect(fatal(static_cast<bool>(first))) << first.error();
    expect(fatal(static_cast<bool>(second))) << second.error();
    expect(ne(first->port(), second->port()));
    auto slow = xlings::platform::TcpStream::connect_loopback(first->port());
    expect(fatal(static_cast<bool>(slow))) << slow.error();
    expect(fatal(static_cast<bool>(slow->send_all("GET /", std::chrono::seconds(1)))));
    const auto started = std::chrono::steady_clock::now();
    first->stop();
    expect(lt(std::chrono::steady_clock::now() - started, std::chrono::seconds(1)));
    const auto response = fetch(second->port(), "GET /missing HTTP/1.1\r\n\r\n");
    expect(fatal(static_cast<bool>(response))) << response.error();
    expect(static_cast<bool>(response->starts_with("HTTP/1.1 404 Not Found\r\n")));
}};

UTest LoopbackHttp__DownloadsExactBytesAndAttributesADestinationFailure{"LoopbackHttp.DownloadsExactBytesAndAttributesADestinationFailure", tag{"area:testkit"}, clause{"TEST-HTTP-FIXTURE"}, [] {
    auto home = tk::Home::isolated("loopback-transfer");
    const std::string body{"payload\0binary", 14};
    tk::write_file(home.root() / "served/data.bin", body);
    auto server = xlings::test::fixture::Server::start(home.root() / "served");
    expect(fatal(static_cast<bool>(server))) << server.error();
    std::vector<double> progress;
    const auto result = http::download(server->url() + "/data.bin", home.root() / "download",
        std::chrono::seconds(2), [&](double total, double received) {
            expect(eq(total, body.size())); progress.push_back(received);
        });
    expect(fatal(static_cast<bool>(result.success))) << result.error;
    expect(eq(tk::read_file(home.root() / "download"), body));
    expect(eq(result.written, body.size()));
    expect(fatal(!static_cast<bool>(progress.empty())));
    expect(eq(progress.back(), body.size()));
    const auto badDestination = http::download(server->url() + "/data.bin", home.root(), std::chrono::seconds(2));
    expect(eq(badDestination.failure, http::Failure::Local));
    const auto missing = http::download(server->url() + "/missing", home.root() / "download", std::chrono::seconds(2));
    expect(eq(missing.failure, http::Failure::Source));
    expect(eq(tk::read_file(home.root() / "download"), body));
}};

UTest LoopbackHttp__RejectsExternalAddressesAndMalformedSourcesBeforeWriting{"LoopbackHttp.RejectsExternalAddressesAndMalformedSourcesBeforeWriting", tag{"area:testkit"}, clause{"TEST-HTTP-FIXTURE"}, [] {
    auto home = tk::Home::isolated("loopback-protocol");
    const auto destination = home.root() / "user-file";
    tk::write_file(destination, "keep");
    for (const auto* url : {"http://example.com/a", "http://localhost:80/a", "http://127.0.0.1:0/a",
                            "http://127.0.0.1:80@other/a", "http://127.0.0.1:80/a\r\nInjected: true"}) {
        const auto result = http::download(url, destination, std::chrono::seconds(1));
        expect(eq(result.failure, http::Failure::Source));
        expect(eq(tk::read_file(destination), "keep"));
    }
    for (const auto* response : {
        "HTTP/1.1 302 Found\r\nLocation: https://example.com\r\nContent-Length: 0\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Length: 1\r\nContent-Length: 1\r\n\r\nx",
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n"}) {
        auto listener = xlings::platform::LoopbackListener::open();
        expect(fatal(static_cast<bool>(listener)));
        std::jthread owner([&](std::stop_token stop) {
            while (!stop.stop_requested()) {
                auto accepted = listener->accept(std::chrono::milliseconds(50));
                if (!accepted) return;
                if (!*accepted) continue;
                std::array<char, 1024> request{};
                (void)(**accepted).receive(request, std::chrono::seconds(1));
                (void)(**accepted).send_all(response, std::chrono::seconds(1));
                return;
            }
        });
        const auto result = http::download(std::format("http://127.0.0.1:{}/data", listener->port()),
            destination, std::chrono::seconds(2));
        expect(eq(result.failure, http::Failure::Source)) << result.error;
        expect(eq(tk::read_file(destination), "keep"));
    }
}};

UTest LoopbackHttp__CancellationInterruptsAStalledBodyWithoutWaitingForTheDeadline{"LoopbackHttp.CancellationInterruptsAStalledBodyWithoutWaitingForTheDeadline", tag{"area:testkit"}, clause{"TEST-HTTP-FIXTURE"}, [] {
    auto home = tk::Home::isolated("loopback-cancel");
    auto listener = xlings::platform::LoopbackListener::open();
    expect(fatal(static_cast<bool>(listener)));
    std::jthread owner([&](std::stop_token stop) {
        while (!stop.stop_requested()) {
            auto accepted = listener->accept(std::chrono::milliseconds(50));
            if (!accepted) return;
            if (!*accepted) continue;
            std::array<char, 1024> request{};
            (void)(**accepted).receive(request, std::chrono::seconds(1));
            (void)(**accepted).send_all("HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\n", std::chrono::seconds(1));
            while (!stop.stop_requested()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return;
        }
    });
    const auto start = std::chrono::steady_clock::now();
    const auto result = http::download(std::format("http://127.0.0.1:{}/data", listener->port()),
        home.root() / "download", std::chrono::seconds(30), {}, [&] {
            return std::chrono::steady_clock::now() - start > std::chrono::milliseconds(200);
        });
    expect(eq(result.failure, http::Failure::Cancelled)) << result.error;
    expect(lt(std::chrono::steady_clock::now() - start, std::chrono::seconds(2)));
}};

