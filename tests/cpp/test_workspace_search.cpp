// Unit tests and local benchmark of the workspace search engine: the compute pool, the directory
// walk with .gitignore rules, the fuzzy file search, the parallel text search, and the sliced
// large-file reader.
#include "core/json/json_value.h"
#include "core/text/compute_pool.h"
#include "core/text/file_slice_reader.h"
#include "core/text/workspace_search.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace compute = castor::compute;
namespace fs = std::filesystem;
using castor::json::JsonValue;
using namespace castor::search;
using Clock = std::chrono::steady_clock;

int g_failures = 0;

#define CASTOR_CHECK(cond)                                                     \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

/** Disposable directory tree below the system temp directory. */
class TempTree {
public:
    explicit TempTree(const char *name)
    {
        static unsigned counter = 0;
        const auto stamp = Clock::now().time_since_epoch().count();
        m_root = fs::temp_directory_path() / ("castor_search_" + std::string(name) + "_" + std::to_string(stamp) +
                                             "_" + std::to_string(counter++));
        fs::create_directories(m_root);
    }
    ~TempTree()
    {
        std::error_code ec;
        fs::remove_all(m_root, ec);
    }
    TempTree(const TempTree &) = delete;

    fs::path root() const { return m_root; }
    fs::path path(const char *relative) const { return m_root / relative; }

    void write(const char *relative, std::string_view contents) const
    {
        const fs::path target = path(relative);
        fs::create_directories(target.parent_path());
        std::ofstream out(target, std::ios::binary);
        out.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    }

private:
    fs::path m_root;
};

bool contains(const std::vector<std::string> &items, std::string_view wanted)
{
    return std::find(items.begin(), items.end(), wanted) != items.end();
}

/** path:line:column of every match, the compact form the expectations compare against. */
std::vector<std::string> locations(const TextSearchResult &result)
{
    std::vector<std::string> out;
    for (const TextMatch &match : result.matches) {
        out.push_back(match.path + ":" + std::to_string(match.line) + ":" + std::to_string(match.column));
    }
    return out;
}

/** Compares match locations with the expectation; prints both sides when they differ. */
void checkLocations(const TextSearchResult &result, int line, std::initializer_list<std::string> expected)
{
    const std::vector<std::string> actual = locations(result);
    if (actual == std::vector<std::string>(expected)) {
        return;
    }
    std::string joined;
    for (const std::string &item : actual) joined += " " + item;
    std::fprintf(stderr, "mismatch at line %d: expected %zu matches, found %zu:%s\n", line, expected.size(),
                 actual.size(), joined.c_str());
    ++g_failures;
}

double milliseconds(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Runs fn rounds times; reports the fastest and the median sample in milliseconds.
void timeSample(const char *label, int rounds, const std::function<void()> &fn)
{
    std::vector<double> samples;
    for (int i = 0; i < rounds; ++i) {
        const Clock::time_point start = Clock::now();
        fn();
        samples.push_back(milliseconds(start));
    }
    std::sort(samples.begin(), samples.end());
    std::printf("bench %-34s min %8.3f ms   median %8.3f ms\n", label, samples.front(), samples[samples.size() / 2]);
}

void testComputePool()
{
    const unsigned hardware = std::thread::hardware_concurrency();
    const std::size_t workers = compute::defaultWorkerCount();
    // clamp(hardware_concurrency / 2, 2, 4); the floor also covers an unknown core count.
    CASTOR_CHECK(workers == std::clamp<std::size_t>(hardware / 2, 2, 4));
    CASTOR_CHECK(compute::sharedComputePool().workerCount() == workers);

    auto pool = compute::makeThreadComputePool(3);
    CASTOR_CHECK(pool->workerCount() == 3);
    CASTOR_CHECK(compute::makeThreadComputePool().get()->workerCount() == workers);

    // Futures carry values and exceptions back from the worker threads.
    auto value = compute::submitAsync(*pool, [] { return 6 * 7; });
    CASTOR_CHECK(value.get() == 42);
    auto failure = compute::submitAsync(*pool, []() -> int { throw std::runtime_error("boom"); });
    bool thrown = false;
    try {
        failure.get();
    } catch (const std::runtime_error &e) {
        thrown = std::string(e.what()) == "boom";
    }
    CASTOR_CHECK(thrown);

    // A job whose token fired before it starts is discarded: its body never runs and its future
    // reports the cancellation instead of hanging.
    auto single = compute::makeThreadComputePool(1);
    std::promise<void> gate;
    std::future<void> released = gate.get_future();
    auto first = compute::submitAsync(*single, [&released] {
        released.get();
        return 1;
    });
    compute::CancellationSource source;
    std::atomic<bool> ran = false;
    auto stale = compute::submitAsync(*single, [&ran] {
        ran = true;
        return 2;
    }, source.token());
    const compute::CancellationToken issued = source.token();
    const std::uint64_t generation = source.generation();
    source.cancel();
    gate.set_value();
    CASTOR_CHECK(first.get() == 1);
    bool cancelled = false;
    try {
        stale.get();
    } catch (const compute::OperationCancelled &) {
        cancelled = true;
    }
    CASTOR_CHECK(cancelled);
    CASTOR_CHECK(!ran.load());

    // cancel() retires every token issued so far; tokens issued afterwards are live again.
    CASTOR_CHECK(issued.cancelled() && source.generation() == generation + 1);
    CASTOR_CHECK(!source.token().cancelled());

    // A source cancels its outstanding tokens when it dies.
    compute::CancellationToken orphan;
    {
        compute::CancellationSource shortLived;
        orphan = shortLived.token();
    }
    CASTOR_CHECK(orphan.cancelled() && !compute::CancellationToken{}.cancelled());

    // Fan-out covers every index exactly once, whatever order the workers finish in.
    std::mutex mutex;
    std::vector<int> hits(1000, 0);
    CASTOR_CHECK(pool->forEachChunk(compute::CancellationToken{}, 1000, 16, [&](std::size_t first, std::size_t last) {
        std::lock_guard<std::mutex> lock(mutex);
        for (std::size_t i = first; i < last; ++i) ++hits[i];
    }));
    CASTOR_CHECK(std::all_of(hits.begin(), hits.end(), [](int hit) { return hit == 1; }));
    CASTOR_CHECK(pool->forEachChunk(compute::CancellationToken{}, 0, 16, [](std::size_t, std::size_t) {}));
    std::atomic<int> discarded = 0;
    compute::CancellationSource spent;
    const compute::CancellationToken retired = spent.token();
    spent.cancel();
    pool->forEachChunk(retired, 100, 4, [&](std::size_t, std::size_t) { ++discarded; });
    pool->waitIdle();
    CASTOR_CHECK(discarded.load() == 0);

    // Submission is safe from several threads at once.
    std::atomic<int> counter = 0;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 250; ++i) compute::submitAsync(*pool, [&counter] { counter.fetch_add(1); }).get();
        });
    }
    for (std::thread &thread : threads) thread.join();
    CASTOR_CHECK(counter.load() == 1000);

    // The inline pool runs on the calling thread and honours the same contracts.
    auto inlinePool = compute::makeInlineComputePool();
    const auto callingThread = std::this_thread::get_id();
    auto ranOn = compute::submitAsync(*inlinePool, [&] { return std::this_thread::get_id(); });
    CASTOR_CHECK(ranOn.get() == callingThread);
    CASTOR_CHECK(inlinePool->workerCount() == 1 && inlinePool->pendingJobs() == 0);
    compute::CancellationSource spentInline;
    const compute::CancellationToken retiredInline = spentInline.token();
    spentInline.cancel();
    bool inlineCancelled = false;
    try {
        compute::submitAsync(*inlinePool, [] {}, retiredInline).get();
    } catch (const compute::OperationCancelled &) {
        inlineCancelled = true;
    }
    CASTOR_CHECK(inlineCancelled);
    inlinePool->shutdown();
    bool rejected = false;
    try {
        compute::submitAsync(*inlinePool, [] {}).get();
    } catch (const std::runtime_error &) {
        rejected = true;
    }
    CASTOR_CHECK(rejected && !inlinePool->submit(compute::ComputeJob{}));
}

void testWorkspaceWalk()
{
    TempTree tree("walk");
    tree.write(".gitignore",
               "# comment line\n"
               "/out/\n"
               "*.log\n"
               "!keep.log\n"
               "temp??.txt\n"
               "docs/private/**\n"
               "**/generated/*.tmp\n"
               "[bc]ache/\n"
               "**/secrets.yaml\n"
               ".idea/\n"
               "tagged \n");
    for (const char *file : {"src/main.cpp", "src/debug.log", "src/keep.log", "out/release.txt", "node_modules/x.js",
                             "dist/node_modules/pkg/index.js", "src/tempAB.txt", "docs/private/notes.md",
                             "docs/public/readme.md", "src/generated/a.tmp", "src/generated/a.cpp", "cache/junk.txt",
                             "Cache/junk.txt", "Cash/junk.txt", ".idea/workspace.xml", "deep/secrets.yaml", "deep/tagged"}) {
        tree.write(file, "needle\n");
    }
    // A deeper .gitignore outranks the root rules for everything below its directory.
    tree.write("deep/.gitignore", "!*.log\n");
    tree.write("deep/run.log", "needle\n");

    const FileList list = listWorkspaceFiles(tree.root());
    CASTOR_CHECK(list.error.empty() && !list.cancelled);
    const std::vector<std::string> &files = list.files;
    for (const char *kept : {"src/main.cpp", "src/keep.log", "deep/run.log", "docs/public/readme.md",
                             "src/generated/a.cpp", "Cash/junk.txt", ".gitignore", "deep/.gitignore"}) {
        CASTOR_CHECK(contains(files, kept));
    }
    for (const char *ignored : {"src/debug.log", "out/release.txt", "dist/node_modules/pkg/index.js",
                                "node_modules/x.js", "src/tempAB.txt", "docs/private/notes.md",
                                "src/generated/a.tmp", "cache/junk.txt", "Cache/junk.txt",
                                ".idea/workspace.xml", "deep/secrets.yaml", "deep/tagged"}) {
        if (contains(files, ignored)) {
            std::fprintf(stderr, "ignored entry listed: %s\n", ignored);
        }
        CASTOR_CHECK(!contains(files, ignored));
    }
    CASTOR_CHECK(std::is_sorted(files.begin(), files.end()));
    CASTOR_CHECK(list.stats.files == files.size());
    // Files below a pruned directory are never visited, so only directly ignored files count.
    CASTOR_CHECK(list.stats.ignoredDirectories >= 5 && list.stats.ignoredFiles >= 6);

    ScanOptions loose;
    loose.respectGitignore = false;
    const FileList unfiltered = listWorkspaceFiles(tree.root(), loose);
    CASTOR_CHECK(contains(unfiltered.files, "src/debug.log") && contains(unfiltered.files, "out/release.txt"));
    CASTOR_CHECK(contains(unfiltered.files, "docs/private/notes.md") && !contains(unfiltered.files, "node_modules/x.js"));

    ScanOptions hidden;
    hidden.excludeHidden = true;
    const FileList visible = listWorkspaceFiles(tree.root(), hidden);
    CASTOR_CHECK(!contains(visible.files, ".gitignore") && contains(visible.files, "deep/run.log"));

    compute::CancellationSource stopped;
    const compute::CancellationToken stopToken = stopped.token();
    stopped.cancel();
    const FileList aborted = listWorkspaceFiles(tree.root(), ScanOptions{}, stopToken);
    CASTOR_CHECK(aborted.cancelled && aborted.files.empty());

    const FileList missing = listWorkspaceFiles(tree.path("nowhere"));
    CASTOR_CHECK(!missing.error.empty() && missing.files.empty());

    CASTOR_CHECK(isDefaultIgnoredDirectory("Build") && isDefaultIgnoredDirectory(".GIT"));
    CASTOR_CHECK(!isDefaultIgnoredDirectory("building") && !isDefaultIgnoredDirectory("vs"));
}

void testFileSearch()
{
    FileList list;
    list.files = {"src/core/json/json_value.h", "src/core/json/json_value.cpp", "docs/json.md",
                  "src/core/text/json_helpers.md", "src/app/main.cpp", "src/core/text/workspace_search.cpp",
                  "src/core/text/compute_pool.cpp", "BUILDING.md"};
    FileSearchQuery query;
    query.query = "json";
    FileSearchResult result = searchFiles(list, query);
    // The exact name leads; name-prefix matches follow, shorter paths first.
    CASTOR_CHECK(result.files.size() == 4);
    if (result.files.size() == 4) {
        CASTOR_CHECK(result.files[0].path == "docs/json.md" && result.files[3].path == "src/core/text/json_helpers.md");
        CASTOR_CHECK(result.files[1].path == "src/core/json/json_value.h");
        CASTOR_CHECK(result.files[2].path == "src/core/json/json_value.cpp");
        // One offset per query byte, pointing at the matching path bytes.
        CASTOR_CHECK(result.files[0].matchOffsets == std::vector<std::uint32_t>({5, 6, 7, 8}));
        CASTOR_CHECK(result.files[1].matchOffsets == std::vector<std::uint32_t>({14, 15, 16, 17}));
        CASTOR_CHECK(result.files[0].score > result.files[1].score && result.files[1].score == result.files[2].score);
    }
    // Matching ignores case, and an upper-case letter is a word start.
    query.query = "JSON";
    CASTOR_CHECK(searchFiles(list, query).files.size() == 4);
    query.query = "wss";
    const FileSearchResult camel = searchFiles(list, query);
    CASTOR_CHECK(camel.files.size() == 1 && camel.files[0].path == "src/core/text/workspace_search.cpp");
    if (camel.files.size() == 1) {
        const std::string &path = camel.files[0].path;
        CASTOR_CHECK(camel.files[0].matchOffsets == std::vector<std::uint32_t>({14, 18, 24}));
        CASTOR_CHECK(path.substr(14, 1) == "w" && path.substr(18, 1) == "s" && path.substr(24, 1) == "s");
    }
    // A query may span directories.
    query.query = "c/t/wsp";
    const FileSearchResult across = searchFiles(list, query);
    CASTOR_CHECK(across.files.size() >= 1 && across.files[0].path == "src/core/text/workspace_search.cpp");

    query.query = "zzzz";
    CASTOR_CHECK(searchFiles(list, query).files.empty());
    query.query = "";
    CASTOR_CHECK(searchFiles(list, query).files.empty());
    query.query = "json";
    query.maxResults = 2;
    const FileSearchResult capped = searchFiles(list, query);
    CASTOR_CHECK(capped.files.size() == 2 && capped.files[0].path == "docs/json.md");

    const std::string json = fileSearchResultToJson(capped).dump();
    const JsonValue decoded = castor::json::parseJson(json).value;
    CASTOR_CHECK(decoded["files"].size() == 2);
    CASTOR_CHECK(decoded["files"][0]["path"].asString() == "docs/json.md");
    CASTOR_CHECK(decoded["files"][0]["matchOffsets"].size() == 4 && decoded["files"][0]["matchOffsets"][3] == 8);
    CASTOR_CHECK(fileMatchToJson(capped.files[0])["score"] == JsonValue(capped.files[0].score));
}


void testTextSearch()
{
    TempTree tree("text");
    tree.write("a.txt", "Hello world\nhello WORLD\nHELLO, hello\n");
    tree.write("sub/b.cpp", "int value = compute_value();\n// compute_value and ComputeValue\n");
    tree.write("bin.dat", std::string("text\0with needle\0\n", 18));
    tree.write("big.dat", std::string(20000, 'x') + "needle");
    const std::string padding(5000, 'a');
    tree.write("mini.js", "var a=1;" + padding + "needle" + padding + ";\nsecond needle line\n");
    tree.write("crlf.txt", "alpha\r\nbeta needle\r\n");
    tree.write("utf8.txt", "h\xc3\xa9llo w\xc3\xb6rld needle\n");

    ScanOptions options;
    options.maxFileBytes = 16384; // big.dat (20006 bytes) is skipped and counted.
    const FileList list = listWorkspaceFiles(tree.root(), options);
    CASTOR_CHECK(list.files.size() == 7);
    auto pool = compute::makeThreadComputePool(2);
    auto serial = compute::makeInlineComputePool();

    // Case-insensitive literal search: every occurrence, with line and column.
    TextSearchQuery query;
    query.pattern = "hello";
    const std::vector<std::string> hello = {"a.txt:1:1", "a.txt:2:1", "a.txt:3:1", "a.txt:3:8"};
    const TextSearchResult folded = searchText(list, query, options, compute::CancellationToken{}, pool.get());
    CASTOR_CHECK(folded.error.empty() && !folded.cancelled && !folded.stats.truncated);
    CASTOR_CHECK(locations(folded) == hello);
    std::uint64_t textBytes = 0;
    for (const char *file : {"a.txt", "sub/b.cpp", "mini.js", "crlf.txt", "utf8.txt"}) textBytes += fs::file_size(tree.path(file));
    CASTOR_CHECK(folded.stats.filesScanned == 5 && folded.stats.bytesScanned == textBytes);
    CASTOR_CHECK(folded.stats.filesSkippedBinary == 1 && folded.stats.filesSkippedOversized == 1
                 && folded.stats.filesUnreadable == 0);
    if (folded.matches.size() == 4) {
        // Columns are one-based; length counts UTF-16 code units of the matched text.
        CASTOR_CHECK(folded.matches[1].byteOffset == 12 && folded.matches[3].column == 8);
        CASTOR_CHECK(folded.matches[3].length == 5 && folded.matches[3].preview == "HELLO, hello"
                     && folded.matches[3].previewColumn == 1 && !folded.matches[3].previewTruncated);
    }
    // The outcome does not depend on which pool runs the fan-out.
    query.caseSensitive = true;
    const TextSearchResult exact = searchText(list, query, options, compute::CancellationToken{}, serial.get());
    query.caseSensitive = false;
    const TextSearchResult parallel = searchText(list, query, options, compute::CancellationToken{}, pool.get());
    checkLocations(exact, __LINE__, {"a.txt:2:1", "a.txt:3:8"});
    checkLocations(parallel, __LINE__, {"a.txt:1:1", "a.txt:2:1", "a.txt:3:1", "a.txt:3:8"});
    query.pattern = "Hello";
    query.caseSensitive = true;
    const TextSearchResult titled = searchText(list, query, options, compute::CancellationToken{}, serial.get());
    checkLocations(titled, __LINE__, {"a.txt:1:1"});

    // Whole-word mode needs non-word bytes on both sides; '_' does not qualify as one.
    query.pattern = "value";
    query.mode = TextMatchMode::WholeWord;
    const TextSearchResult word = searchText(list, query, options, compute::CancellationToken{}, serial.get());
    checkLocations(word, __LINE__, {"sub/b.cpp:1:5"});
    query.caseSensitive = false;
    query.pattern = "COMPUTE_VALUE";
    const TextSearchResult foldedWord = searchText(list, query, options, compute::CancellationToken{}, serial.get());
    checkLocations(foldedWord, __LINE__, {"sub/b.cpp:1:13", "sub/b.cpp:2:4"});

    // Regex mode reports every match with its own length; a broken pattern is an error, not a crash.
    query.pattern = "comput\\w+";
    query.mode = TextMatchMode::Regex;
    const TextSearchResult regex = searchText(list, query, options, compute::CancellationToken{}, pool.get());
    checkLocations(regex, __LINE__, {"sub/b.cpp:1:13", "sub/b.cpp:2:4", "sub/b.cpp:2:22"});
    if (regex.matches.size() == 3) {
        CASTOR_CHECK(regex.matches[0].length == 13 && regex.matches[2].length == 12);
        CASTOR_CHECK(regex.matches[2].preview == "// compute_value and ComputeValue");
    }
    query.pattern = "([";
    const TextSearchResult broken = searchText(list, query, options, compute::CancellationToken{}, pool.get());
    CASTOR_CHECK(!broken.error.empty() && broken.error.rfind("Invalid regular expression", 0) == 0);
    CASTOR_CHECK(broken.matches.empty() && broken.stats.filesScanned == 0);

    // A minified line is searched by the literal modes and served as a centered, cut preview. The
    // regex engine is kept away from it, because std::regex has no time bound.
    query.pattern = "needle";
    query.mode = TextMatchMode::Literal;
    query.caseSensitive = true;
    const TextSearchResult needle = searchText(list, query, options, compute::CancellationToken{}, pool.get());
    checkLocations(needle, __LINE__, {"crlf.txt:2:6", "mini.js:1:5009", "mini.js:2:8", "utf8.txt:1:13"});
    if (needle.matches.size() == 4) {
        const TextMatch &crlf = needle.matches[0];
        const TextMatch &cut = needle.matches[1];
        const TextMatch &utf8 = needle.matches[3];
        CASTOR_CHECK(crlf.preview == "beta needle" && crlf.previewColumn == 1 && !crlf.previewTruncated);
        // The window holds the match, stays inside previewBytes, and starts where its column says.
        CASTOR_CHECK(cut.previewTruncated && cut.preview.size() == options.previewBytes
                     && cut.column - cut.previewColumn < cut.preview.size());
        CASTOR_CHECK(cut.preview.substr(cut.column - cut.previewColumn, cut.length) == "needle");
        CASTOR_CHECK(cut.column == 5009 && needle.matches[2].byteOffset == 10023);
        // Columns count code points, not bytes.
        CASTOR_CHECK(utf8.column == 13 && utf8.length == 6 && utf8.preview == "h\xc3\xa9llo w\xc3\xb6rld needle");
    }
    query.mode = TextMatchMode::Regex;
    query.caseSensitive = false;
    const TextSearchResult guarded = searchText(list, query, options, compute::CancellationToken{}, pool.get());
    checkLocations(guarded, __LINE__, {"crlf.txt:2:6", "mini.js:2:8", "utf8.txt:1:13"});

    // Result caps bound the answer: maxResults keeps the first matches in list order, and the
    // per-file share keeps one dense file from consuming the whole budget.
    query.mode = TextMatchMode::Literal;
    query.pattern = "hello";
    query.maxResults = 3;
    const TextSearchResult capped = searchText(list, query, options, compute::CancellationToken{}, pool.get());
    checkLocations(capped, __LINE__, {"a.txt:1:1", "a.txt:2:1", "a.txt:3:1"});
    CASTOR_CHECK(capped.stats.truncated);
    query.maxResults = 100;
    query.maxMatchesPerFile = 1;
    const TextSearchResult shared = searchText(list, query, options, compute::CancellationToken{}, pool.get());
    checkLocations(shared, __LINE__, {"a.txt:1:1"});
    CASTOR_CHECK(shared.stats.truncated);

    // Degenerate inputs return without touching the pool.
    query.pattern = "";
    const TextSearchResult empty = searchText(list, query, options, compute::CancellationToken{}, pool.get());
    CASTOR_CHECK(empty.matches.empty() && empty.error.empty() && empty.stats.filesScanned == 0);
    query.pattern = "hello";
    compute::CancellationSource spent;
    const compute::CancellationToken spentToken = spent.token();
    spent.cancel();
    const TextSearchResult aborted = searchText(list, query, options, spentToken, pool.get());
    CASTOR_CHECK(aborted.cancelled && aborted.matches.empty());
    const TextSearchResult nowhere = searchText(FileList{}, query, options, compute::CancellationToken{}, pool.get());
    CASTOR_CHECK(nowhere.matches.empty() && nowhere.error.empty());

    // JSON helpers round-trip through the shared codec.
    const JsonValue decoded = castor::json::parseJson(textSearchResultToJson(folded).dump()).value;
    CASTOR_CHECK(decoded["matches"].size() == 4 && decoded["stats"]["filesScanned"] == 5);
    CASTOR_CHECK(decoded["stats"]["truncated"] == false && decoded["error"] == "" && decoded["cancelled"] == false);
    CASTOR_CHECK(decoded["matches"][1]["path"] == "a.txt" && decoded["matches"][1]["line"] == 2);
    CASTOR_CHECK(decoded["matches"][1]["byteOffset"] == 12 && decoded["matches"][1]["column"] == 1
                 && textMatchToJson(folded.matches[0])["preview"] == "Hello world");
}


/** Pool decorator that fires a CancellationSource right before it forwards its n-th job. */
class CancellingPool final : public compute::IComputePool {
public:
    CancellingPool(compute::IComputePool &inner, compute::CancellationSource &source, std::size_t fireAt)
        : m_inner(inner), m_source(source), m_fireAt(fireAt)
    {
    }

    std::size_t workerCount() const noexcept override { return m_inner.workerCount(); }
    std::size_t pendingJobs() const noexcept override { return m_inner.pendingJobs(); }
    bool submit(compute::ComputeJob job) override
    {
        if (++m_submitted == m_fireAt) {
            m_source.cancel();
        }
        return m_inner.submit(std::move(job));
    }
    void waitIdle() override { m_inner.waitIdle(); }
    void shutdown() override { m_inner.shutdown(); }

private:
    compute::IComputePool &m_inner;
    compute::CancellationSource &m_source;
    std::size_t m_fireAt;
    std::size_t m_submitted = 0;
};

void testCancellation()
{
    TempTree tree("cancel");
    for (int i = 0; i < 400; ++i) {
        tree.write(("f" + std::to_string(i) + ".txt").c_str(), std::string(20000, 'x') + " needle\n");
    }
    const FileList list = listWorkspaceFiles(tree.root());
    CASTOR_CHECK(list.files.size() == 400);
    TextSearchQuery query;
    query.pattern = "needle";
    auto serial = compute::makeInlineComputePool();
    const Clock::time_point serialStart = Clock::now();
    const TextSearchResult full = searchText(list, query, ScanOptions{}, compute::CancellationToken{}, serial.get());
    const double serialMs = milliseconds(serialStart);
    CASTOR_CHECK(full.matches.size() == 400 && !full.cancelled);

    // Firing the token while chunks are still queued discards them without running their files:
    // the answer is partial, flagged cancelled, and returns far ahead of a complete scan.
    compute::CancellationSource source;
    auto inner = compute::makeThreadComputePool(2);
    CancellingPool pool(*inner, source, 2);
    const Clock::time_point start = Clock::now();
    const TextSearchResult partial = searchText(list, query, ScanOptions{}, source.token(), &pool);
    const double partialMs = milliseconds(start);
    CASTOR_CHECK(partial.cancelled && partial.matches.size() < 400);
    CASTOR_CHECK(partial.matches.size() == partial.stats.filesScanned);
    std::printf("cancellation: full scan %.1f ms for %zu matches, cancelled scan %.1f ms with %zu matches\n",
                serialMs, full.matches.size(), partialMs, partial.matches.size());
}

void testFileSliceReader()
{
    TempTree tree("slice");
    FileSliceOptions options;
    options.maxIndexedBytes = 4096; // Small limits send small files through the resident path
    options.longLineBytes = 64;     // and everything else through the bounded streaming path.
    options.maxLineBytes = 64;      // Lines of the streamed log fit; its 200-byte tail does not.
    options.maxSliceBytes = 512;

    // Resident file: CRLF, exact line count, slices served without disk access.
    tree.write("small.txt", "alpha\r\nbeta\r\ngamma");
    FileSliceReader reader;
    CASTOR_CHECK(reader.open(tree.path("small.txt"), options));
    const FileInspectResult info = reader.inspect();
    CASTOR_CHECK(info.indexed && !info.isOversized && !info.isBinary && !info.hasLongLines);
    CASTOR_CHECK(info.lineCount == 3 && info.lineCountExact && info.usesCrLf && !info.endsWithNewline);
    CASTOR_CHECK(info.longestLineBytes == 5 && info.error.empty());
    const FileSlice slice = reader.readSlice(2, 10);
    CASTOR_CHECK(slice.lines.size() == 2 && slice.reachedEnd && slice.complete && slice.bytesRead == 0);
    if (slice.lines.size() == 2) {
        CASTOR_CHECK(slice.lines[0].text == "beta" && slice.lines[0].byteOffset == 7);
        CASTOR_CHECK(slice.lines[1].text == "gamma" && !slice.lines[1].truncated);
    }
    // A line longer than the whole slice budget is finished over several calls, each of which
    // continues from the saved head and scan position, and it arrives whole up to maxLineBytes.
    tree.write("giant.log", "first\n" + std::string(6000, 'y') + "\nlast\n");
    FileSliceReader giant;
    CASTOR_CHECK(giant.open(tree.path("giant.log"), options) && giant.inspect().isOversized);
    std::vector<std::string> giantLines;
    for (int calls = 0; giantLines.size() < 3 && calls < 200; ++calls)
        for (const FileSliceLine &line : giant.readSlice(1 + giantLines.size(), 3).lines) giantLines.push_back(line.text);
    CASTOR_CHECK(giantLines.size() == 3 && giantLines.front() == "first" && giantLines.back() == "last");
    CASTOR_CHECK(giantLines[1] == std::string(64, 'y'));
    CASTOR_CHECK(reader.readSlice(4, 10).lines.empty());
    CASTOR_CHECK(reader.readBytes(0, 5).bytes == "alpha" && reader.readBytes(1000, 5).bytes.empty());

    // Change detection: an untouched file reads as unchanged, a rewrite changes the fingerprint,
    // and readSlice reloads on its own so slices always match the disk.
    CASTOR_CHECK(!reader.hasChangedOnDisk() && reader.currentFingerprint() == info.fingerprint);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    tree.write("small.txt", "alpha\r\nbeta\r\ngamma\r\ndelta");
    CASTOR_CHECK(reader.hasChangedOnDisk());
    CASTOR_CHECK(reader.reload() && reader.inspect().lineCount == 4);
    CASTOR_CHECK(!reader.hasChangedOnDisk() && !reader.reload());
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    tree.write("small.txt", "alpha\r\nbeta2\r\ngamma\r\ndelta");
    CASTOR_CHECK(reader.readSlice(2, 1).lines.front().text == "beta2");

    // A binary file is recognised from its leading bytes and yields no lines.
    tree.write("blob.bin", std::string("\0\1\2\3needle", 10));
    const FileInspectResult blob = inspectFile(tree.path("blob.bin"), options);
    CASTOR_CHECK(blob.isBinary && blob.lineCount == 0 && blob.error.empty());
    FileSliceReader binary;
    CASTOR_CHECK(binary.open(tree.path("blob.bin"), options) && binary.readSlice(1, 4).lines.empty());

    FileSliceReader missing;
    CASTOR_CHECK(!missing.open(tree.path("nowhere.txt")));
    CASTOR_CHECK(!missing.inspect().error.empty() && !fingerprintOf(tree.path("nowhere.txt")).valid);

    // A minified single line is cut at maxLineBytes and flagged while the file stays resident.
    tree.write("minified.js", "var x=1;" + std::string(3000, 'a') + "needle");
    FileSliceReader mini;
    CASTOR_CHECK(mini.open(tree.path("minified.js"), options));
    CASTOR_CHECK(mini.inspect().indexed && !mini.inspect().isOversized && mini.inspect().hasLongLines);
    CASTOR_CHECK(mini.inspect().lineCount == 1 && mini.inspect().longestLineBytes == 3014);
    const FileSlice cut = mini.readSlice(1, 5);
    CASTOR_CHECK(cut.lines.size() == 1 && cut.reachedEnd && cut.lines[0].truncated);
    CASTOR_CHECK(cut.lines[0].text.size() == options.maxLineBytes && cut.lines[0].text == "var x=1;" + std::string(56, 'a'));
    CASTOR_CHECK(fileInspectToJson(mini.inspect()).dump().find("\"hasLongLines\":true") != std::string::npos);
    CASTOR_CHECK(castor::json::parseJson(fileSliceToJson(cut).dump()).value["lines"].size() == 1);

    // Streamed file: bigger than the head window, so lines are located while slices are read.
    // Every call stays inside maxSliceBytes yet the reader keeps making progress.
    const int kLines = 8000;
    std::string big;
    for (int i = 0; i < kLines; ++i) {
        big += "line " + std::to_string(i) + " padding padding padding padding\n";
    }
    big += std::string(200, 'x') + "\n";
    tree.write("big.log", big);
    FileSliceReader streamed;
    CASTOR_CHECK(streamed.open(tree.path("big.log"), options));
    const FileInspectResult &large = streamed.inspect();
    CASTOR_CHECK(large.isOversized && !large.indexed && !large.isBinary && large.sizeBytes == big.size());
    CASTOR_CHECK(!large.lineCountExact && large.lineCount > 0 && large.lineCount < kLines);
    std::vector<std::string> lines;
    std::uint64_t next = 1;
    std::uint64_t totalBytes = 0;
    int rounds = 0;
    for (; rounds < 100000;) {
        const FileSlice part = streamed.readSlice(next, 5000);
        ++rounds;
        totalBytes += part.bytesRead;
        CASTOR_CHECK(part.bytesRead <= options.maxSliceBytes);
        for (const FileSliceLine &line : part.lines) lines.push_back(line.text);
        next += part.lines.size();
        if (part.reachedEnd || (part.lines.empty() && part.complete)) {
            break;
        }
    }
    CASTOR_CHECK(lines.size() == kLines + 1);
    CASTOR_CHECK(streamed.inspect().lineCountExact && streamed.inspect().lineCount == kLines + 1);
    if (lines.size() == kLines + 1) {
        CASTOR_CHECK(lines.front() == "line 0 padding padding padding padding"
                     && lines[1234] == "line 1234 padding padding padding padding");
        // The trailing 200-byte line exceeds both the long-line and the cut thresholds.
        CASTOR_CHECK(lines.back().size() == options.maxLineBytes && lines.back() == std::string(64, 'x'));
        CASTOR_CHECK(streamed.inspect().hasLongLines && streamed.inspect().longestLineBytes == 200);
    }
    // Anchors make sequential reads near-linear: re-reads stay a small fraction of the file.
    CASTOR_CHECK(totalBytes < big.size() * 2);
    // A jump into the middle catches up from the nearest checkpoint over as many bounded calls as
    // the budget needs, and still returns the exact lines.
    std::vector<std::string> jumped;
    for (int attempt = 0; attempt < 1000 && jumped.size() < 3;) {
        const auto wanted = static_cast<std::uint32_t>(3 - jumped.size());
        const FileSlice part = streamed.readSlice(4000 + jumped.size(), wanted);
        for (const FileSliceLine &line : part.lines) jumped.push_back(line.text);
    }
    CASTOR_CHECK(jumped.size() == 3 && jumped[1] == "line 4000 padding padding padding padding");
    CASTOR_CHECK(streamed.readBytes(0, 10).bytes == "line 0 pad");
    std::printf("streamed read: %zu bytes in %d slices of at most %u bytes, %llu bytes read in total\n",
                static_cast<unsigned long long>(big.size()), rounds, options.maxSliceBytes,
                static_cast<unsigned long long>(totalBytes));
}

// The repository that holds this test, located from the path the compiler recorded.
fs::path repositoryRoot()
{
    const fs::path candidate = fs::path(__FILE__).parent_path().parent_path().parent_path();
    return fs::is_regular_file(candidate / "xmake.lua") ? candidate : fs::current_path();
}

void benchmarkCastorTree()
{
    const fs::path root = repositoryRoot();
    if (!fs::is_directory(root / "src") || !fs::is_directory(root / "resources")) {
        std::printf("bench skipped: %s has no src/ and resources/ trees\n", pathToUtf8(root).c_str());
        return;
    }
    const int rounds = 9;
    FileList sources;
    FileList assets;
    timeSample("list src/", rounds, [&] { sources = listWorkspaceFiles(root / "src"); });
    timeSample("list resources/", rounds, [&] { assets = listWorkspaceFiles(root / "resources"); });
    std::printf("bench   src/ %zu files in %zu directories, resources/ %zu files in %zu directories\n",
                sources.files.size(), sources.stats.directories, assets.files.size(), assets.stats.directories);

    FileList all;
    all.root = root;
    for (const std::string &file : sources.files) all.files.push_back("src/" + file);
    for (const std::string &file : assets.files) all.files.push_back("resources/" + file);

    // File search reruns against the cached listing, which is the per-keystroke path.
    for (const char *needle : {"wsp", "json", "cmpol", "mmfh", "theme"}) {
        FileSearchQuery query;
        query.query = needle;
        FileSearchResult result;
        timeSample((std::string("files \"") + needle + "\"").c_str(), rounds,
                   [&] { result = searchFiles(all, query); });
        std::printf("bench   \"%s\": %zu files, best %s (score %d)\n", needle, result.files.size(),
                    result.files.empty() ? "-" : result.files[0].path.c_str(),
                    result.files.empty() ? 0 : result.files[0].score);
    }

    struct Case {
        const char *label;
        const char *pattern;
        TextMatchMode mode;
        bool caseSensitive;
    };
    const Case cases[] = {
        {"text \"castor\" (folded)", "castor", TextMatchMode::Literal, false},
        {"text \"castor\" (exact)", "castor", TextMatchMode::Literal, true},
        {"text \"CancellationToken\"", "CancellationToken", TextMatchMode::Literal, true},
        {"word \"pool\" (folded)", "pool", TextMatchMode::WholeWord, false},
        {"regex class\\s+\\w+Pool", "class\\s+\\w+Pool", TextMatchMode::Regex, true},
        {"absent pattern", "zzqxjknowhere", TextMatchMode::Literal, false},
    };
    for (const Case &item : cases) {
        TextSearchQuery query;
        query.pattern = item.pattern;
        query.mode = item.mode;
        query.caseSensitive = item.caseSensitive;
        TextSearchResult result;
        timeSample(item.label, rounds, [&] {
            result = searchText(all, query, ScanOptions{}, compute::CancellationToken{}, nullptr);
        });
        CASTOR_CHECK(result.error.empty() && !result.cancelled);
        std::printf("bench   %zu matches in %zu files, %llu bytes scanned, %s\n", result.matches.size(),
                    result.stats.filesScanned, static_cast<unsigned long long>(result.stats.bytesScanned),
                    result.stats.truncated ? "truncated" : "complete");
    }

    // The same query on the calling thread shows what the bounded pool buys.
    TextSearchQuery query;
    query.pattern = "castor";
    auto serial = compute::makeInlineComputePool();
    TextSearchResult serialResult;
    timeSample("text \"castor\" serial", rounds,
               [&] { serialResult = searchText(all, query, ScanOptions{}, compute::CancellationToken{}, serial.get()); });
    TextSearchResult poolResult;
    timeSample("text \"castor\" pool", rounds,
               [&] { poolResult = searchText(all, query, ScanOptions{}, compute::CancellationToken{}, nullptr); });
    CASTOR_CHECK(serialResult.matches.size() == poolResult.matches.size() && poolResult.matches.size() > 100);
    std::printf("bench   pool workers %zu, same %zu matches on both paths\n",
                compute::sharedComputePool().workerCount(), poolResult.matches.size());

    // Reader cost on real sources: one small source file and one generated oversized file.
    FileSliceReader source;
    timeSample("inspect src/app/main.cpp", rounds, [&] { source.open(root / "src" / "app" / "main.cpp"); });
    CASTOR_CHECK(source.isOpen() && source.inspect().indexed && source.inspect().lineCount > 100);
    TempTree tree("bench");
    std::string log;
    for (int i = 0; i < 200000; ++i) log += "2026-12-24T00:00:00Z worker thread logged a line of text\n";
    tree.write("huge.log", log);
    FileSliceOptions options;
    FileSliceReader huge;
    timeSample("inspect oversized log", rounds, [&] { huge.open(tree.path("huge.log"), options); });
    CASTOR_CHECK(huge.inspect().isOversized && !huge.inspect().indexed && !huge.inspect().lineCountExact);
    FileSlice window;
    timeSample("slice oversized log", rounds, [&] { window = huge.readSlice(1, 500); });
    CASTOR_CHECK(window.lines.size() == 500);
    std::printf("bench   oversized log %llu bytes, %zu lines in the file, first slice of %zu lines\n",
                static_cast<unsigned long long>(huge.inspect().sizeBytes), huge.inspect().lineCount,
                window.lines.size());
}

} // namespace

int main()
{
    testComputePool();
    testWorkspaceWalk();
    testFileSearch();
    testTextSearch();
    testCancellation();
    testFileSliceReader();
    benchmarkCastorTree();
    if (g_failures > 0) {
        std::fprintf(stderr, "FAIL castor_search_tests: %d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS castor_search_tests\n");
    return 0;
}
