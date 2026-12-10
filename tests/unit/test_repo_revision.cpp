// Unit tests for reading which index snapshot answered a question.
//
// `not found` and `not found YET` were the same string. The revision that
// distinguishes them is read straight out of the index directory, and the
// reader shipped in #552 had no tests at all -- which is how it acquired a
// CRLF bug on one of its two read paths and stayed blind to the
// artifact-managed index shape entirely.
//
// It is a pure function over a directory, so the fixtures are cheap. That was
// true when it was written too; the reason it had no tests is that it lived
// in a .cpp where nothing could reach it.

import std;
import xlings.core.xim.repo;

import mcpplibs.mtest;
import xlings.test.support;

using namespace mcpplibs::mtest;
namespace cap = xlings::test::cap;
namespace xim = xlings::xim;
namespace fs = std::filesystem;

namespace {

// A directory shaped like a synced index, with whatever git bookkeeping the
// case under test needs.
struct RepoFixture {
    fs::path dir;

    explicit RepoFixture(std::string_view tag) {
        dir = fs::temp_directory_path() / ("xlings-repo-rev-" + std::string(tag));
        std::error_code ec;
        fs::remove_all(dir, ec);
        fs::create_directories(dir / ".git", ec);
    }
    ~RepoFixture() { std::error_code ec; fs::remove_all(dir, ec); }
    RepoFixture(const RepoFixture&) = delete;
    RepoFixture& operator=(const RepoFixture&) = delete;

    void write(const fs::path& rel, std::string_view body) const {
        std::error_code ec;
        fs::create_directories((dir / rel).parent_path(), ec);
        std::ofstream out(dir / rel, std::ios::binary);
        out.write(body.data(), static_cast<std::streamsize>(body.size()));
    }
};

constexpr std::string_view kSha = "288efe5a1b2c3d4e5f60718293a4b5c6d7e8f901";

}  // namespace

Suite RepoRevision__ReadsALooseRef{"RepoRevision.ReadsALooseRef", [] {
    RepoFixture fx{"loose"};
    fx.write(".git/HEAD", "ref: refs/heads/main\n");
    fx.write(".git/refs/heads/main", std::string(kSha) + "\n");

    expect(eq(xim::get_repo_head_hash(fx.dir), kSha));
    expect(eq(xim::get_repo_revision_label(fx.dir), "288efe5"));
}};

Suite RepoRevision__FallsBackToPackedRefs{"RepoRevision.FallsBackToPackedRefs", [] {
    RepoFixture fx{"packed"};
    fx.write(".git/HEAD", "ref: refs/heads/main\n");
    fx.write(".git/packed-refs",
             "# pack-refs with: peeled fully-peeled sorted \n"
             + std::string(kSha) + " refs/heads/main\n"
             "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa refs/remotes/origin/main\n");

    expect(eq(xim::get_repo_head_hash(fx.dir), kSha));
}};

// THE regression. The two read paths in this function stripped `\r`
// differently, and packed-refs compared on an exact length -- so one CRLF
// turned a readable revision into "no revision", and the caller silently
// printed the older, less useful message.
Suite RepoRevision__PackedRefsWithCrlfStillResolves{"RepoRevision.PackedRefsWithCrlfStillResolves", [] {
    RepoFixture fx{"packed-crlf"};
    fx.write(".git/HEAD", "ref: refs/heads/main\r\n");
    fx.write(".git/packed-refs",
             "# pack-refs with: peeled fully-peeled sorted \r\n"
             + std::string(kSha) + " refs/heads/main\r\n");

    expect(eq(xim::get_repo_head_hash(fx.dir), kSha))
        << "a CRLF packed-refs must not read as 'no revision'";
}};

// A ref whose name is a PREFIX of another must not match it.
Suite RepoRevision__PackedRefsMatchesTheWholeRefName{"RepoRevision.PackedRefsMatchesTheWholeRefName", [] {
    RepoFixture fx{"packed-prefix"};
    fx.write(".git/HEAD", "ref: refs/heads/main\n");
    fx.write(".git/packed-refs",
             "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb refs/heads/maintenance\n"
             + std::string(kSha) + " refs/heads/main\n");

    expect(eq(xim::get_repo_head_hash(fx.dir), kSha));
}};

Suite RepoRevision__DetachedHeadIsAlreadyTheSha{"RepoRevision.DetachedHeadIsAlreadyTheSha", [] {
    RepoFixture fx{"detached"};
    fx.write(".git/HEAD", std::string(kSha) + "\n");
    expect(eq(xim::get_repo_head_hash(fx.dir), kSha));
}};

// The shape a packaged index install produces: no `.git` at all. A reader
// that only knows git returns nothing here and takes the whole feature with
// it -- which is exactly what the replaced one did.
Suite RepoRevision__AnArtifactIndexHasNoGitAndStillHasAnIdentity{"RepoRevision.AnArtifactIndexHasNoGitAndStillHasAnIdentity", [] {
    RepoFixture fx{"artifact"};
    std::error_code ec;
    fs::remove_all(fx.dir / ".git", ec);
    fx.write(".xlings-index-version", "2026.8.14.1\n");

    expect(eq(xim::get_repo_head_hash(fx.dir), "artifact:2026.8.14.1"));
    expect(eq(xim::get_repo_revision_label(fx.dir), "artifact:2026.8.14.1"))
        << "an artifact identity is short already and must not be truncated "
           "into something that looks like a sha";
}};

Suite RepoRevision__ADirectoryThatIsNeitherAnswersNothing{"RepoRevision.ADirectoryThatIsNeitherAnswersNothing", [] {
    RepoFixture fx{"neither"};
    std::error_code ec;
    fs::remove_all(fx.dir / ".git", ec);
    expect(static_cast<bool>(xim::get_repo_head_hash(fx.dir).empty()));
    expect(static_cast<bool>(xim::get_repo_revision_label(fx.dir).empty()));
}};

// A dangling symbolic ref is "we could not read one", not a revision. The
// truncating label must not turn `ref: re` into something sha-shaped.
Suite RepoRevision__AnUnresolvableRefIsNotARevision{"RepoRevision.AnUnresolvableRefIsNotARevision", [] {
    RepoFixture fx{"dangling"};
    fx.write(".git/HEAD", "ref: refs/heads/gone\n");
    expect(static_cast<bool>(xim::get_repo_head_hash(fx.dir).empty()));
}};

// Staleness, not identity -- and only this can decide whether `xlings update`
// is useful advice. A directory with no timestamps to read answers -1, which
// is "unknown" rather than "fresh".
Suite RepoRevision__SyncAgeIsUnknownWhenThereIsNothingToRead{"RepoRevision.SyncAgeIsUnknownWhenThereIsNothingToRead", [] {
    RepoFixture fx{"age-none"};
    std::error_code ec;
    fs::remove_all(fx.dir, ec);
    expect(eq(xim::get_repo_sync_age_seconds(fx.dir), -1));
}};

Suite RepoRevision__SyncAgeReadsAFetchThatJustHappened{"RepoRevision.SyncAgeReadsAFetchThatJustHappened", [] {
    RepoFixture fx{"age-fresh"};
    fx.write(".git/FETCH_HEAD", std::string(kSha) + "\tbranch 'main'\n");
    const auto age = xim::get_repo_sync_age_seconds(fx.dir);
    expect(ge(age, 0));
    expect(lt(age, 300)) << "a file written moments ago read as " << age << "s old";
}};
