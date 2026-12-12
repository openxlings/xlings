// The freshness probe of a cached download with no sha256 (#417, design
// 2026-11-27 X9): HEAD, and where a server refuses HEAD for what GET serves --
// GitCode's release assets answer 401 -- the headers of a GET stopped after
// its first block.
import xlings.test.support;
import std;
import xlings.libs.tinyhttps;

import mcpplibs.mtest;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace tk = xlings::test;

UTest FreshnessGet__AHeadRefusedByMethodIsAskedWithGet{"FreshnessGet.AHeadRefusedByMethodIsAskedWithGet", tag{"area:xim"}, clause{"FRESHNESS-GET"}, [] {
    for (const int refused : {401, 403, 405, 501})
        expect(static_cast<bool>(xlings::tinyhttps::head_refused(refused))) << refused;
    // Not there, or failed: GET would answer the same.
    for (const int answered : {200, 206, 301, 404, 410, 429, 500, 502, 503})
        expect(!static_cast<bool>(xlings::tinyhttps::head_refused(answered))) << answered;
}};

// The real server (CN mirror lanes only: it is a GitCode asset).
UTest FreshnessGet__AGitCodeReleaseAssetHasItsSizeThroughGet{"FreshnessGet.AGitCodeReleaseAssetHasItsSizeThroughGet", tag{"area:xim"}, clause{"FRESHNESS-GET"}, cap::network, [] {
    const char* mirror = std::getenv("XLINGS_TEST_MIRROR");
    if (!mirror || std::string_view(mirror) != "CN") skip((std::ostringstream{} << "a GitCode asset: XLINGS_TEST_MIRROR=CN").str());
    const auto meta = xlings::tinyhttps::query_remote_meta(
        "https://gitcode.com/xlings-res/glibc/releases/download/2.39/glibc-2.39-linux-x86_64.tar.gz");
    expect(static_cast<bool>(meta.ok)) << meta.statusCode << " " << meta.error;
    expect(gt(meta.contentLength, 0)) << meta.statusCode;
}};
