#include "core/git/libgit2_service.h"
#include "core/text/treesitter_highlighter.h"
#include "platform/fs/win_dir_watcher.h"
#include "platform/fs/win_mmap_file.h"
#include "platform/win_utf8.h"

#include <git2.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

#define TEST_CHECK(cond)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            return false;                                                      \
        }                                                                      \
    } while (0)

bool hasKind(const std::vector<castor::text::HighlightSpan> &spans, castor::text::TokenKind kind)
{
    for (const auto &s : spans) {
        if (s.kind == kind) return true;
    }
    return false;
}

bool testWinMmapFile()
{
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / "castor_test_mmap_viewer";
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir, ec);

    // 1. Synthetic 2 MB UTF-8 file with 40,000+ lines.
    const fs::path bigPath = tempDir / "big.txt";
    constexpr std::size_t kLineCount = 42000;
    {
        std::ofstream out(bigPath, std::ios::binary | std::ios::trunc);
        TEST_CHECK(out.is_open());
        for (std::size_t i = 0; i < kLineCount; ++i) {
            out << "line_" << i << "_abcdefghijklmnopqrstuvwxyz_0123456789_payload\r\n";
        }
    }

    castor::fs::WinMmapFile mmap;
    std::string err;
    TEST_CHECK(mmap.open(bigPath, &err));
    TEST_CHECK(mmap.isOpen());
    TEST_CHECK(!mmap.isBinary());
    TEST_CHECK(mmap.sizeBytes() >= 2ull * 1024ull * 1024ull);
    TEST_CHECK(mmap.lineCount() == kLineCount);
    TEST_CHECK(mmap.lineView(0) == "line_0_abcdefghijklmnopqrstuvwxyz_0123456789_payload");
    TEST_CHECK(mmap.lineView(20000) == "line_20000_abcdefghijklmnopqrstuvwxyz_0123456789_payload");
    TEST_CHECK(mmap.lineView(kLineCount - 1) == "line_41999_abcdefghijklmnopqrstuvwxyz_0123456789_payload");
    mmap.close();

    // 2. Empty (0-byte) file safety.
    const fs::path emptyPath = tempDir / "empty.txt";
    {
        std::ofstream out(emptyPath, std::ios::binary | std::ios::trunc);
        TEST_CHECK(out.is_open());
    }
    TEST_CHECK(mmap.open(emptyPath, &err));
    TEST_CHECK(mmap.isOpen());
    TEST_CHECK(!mmap.isBinary());
    TEST_CHECK(mmap.sizeBytes() == 0);
    TEST_CHECK(mmap.lineCount() == 0);
    TEST_CHECK(mmap.lineView(0).empty());
    mmap.close();

    // 3. Binary file NUL-byte detection.
    const fs::path binPath = tempDir / "sample.bin";
    {
        std::ofstream out(binPath, std::ios::binary | std::ios::trunc);
        TEST_CHECK(out.is_open());
        const char bytes[] = {'A', 'B', 'C', '\0', 'D', 'E'};
        out.write(bytes, sizeof(bytes));
    }
    TEST_CHECK(mmap.open(binPath, &err));
    TEST_CHECK(mmap.isOpen());
    TEST_CHECK(mmap.isBinary());
    TEST_CHECK(mmap.lineCount() == 0);
    mmap.close();

    fs::remove_all(tempDir, ec);
    return true;
}

bool testTreeSitterHighlighter()
{
    castor::text::TreeSitterHighlighter hl;
    const auto langs = castor::text::TreeSitterHighlighter::builtinLanguages();
    TEST_CHECK(langs.size() >= 12);
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("c"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("cpp"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("python"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("javascript"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("typescript"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("tsx"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("rust"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("go"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("json"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("bash"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("yaml"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("css"));
    TEST_CHECK(castor::text::TreeSitterHighlighter::hasLanguage("toml"));

    // Every built-in grammar must compile its native TSQuery with zero errors.
    for (const auto &lang : langs) {
        if (!castor::text::TreeSitterHighlighter::hasCompiledQuery(lang)) {
            std::fprintf(stderr, "FAIL: TSQuery failed to compile for builtin language '%s'\n", lang.c_str());
            return false;
        }
    }

    // C++
    {
        const std::string_view code =
            "// header comment\n"
            "int compute(int x) {\n"
            "    const char *msg = \"hello\";\n"
            "    return x + 42;\n"
            "}\n";
        TEST_CHECK(hl.parse("cpp", code));
        TEST_CHECK(hasKind(hl.highlightLine(0), castor::text::TokenKind::Comment));
        const auto l1 = hl.highlightLine(1);
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Type));
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Function));
        const auto l2 = hl.highlightLine(2);
        TEST_CHECK(hasKind(l2, castor::text::TokenKind::Keyword));
        TEST_CHECK(hasKind(l2, castor::text::TokenKind::String));
        const auto l3 = hl.highlightLine(3);
        TEST_CHECK(hasKind(l3, castor::text::TokenKind::Keyword));
        TEST_CHECK(hasKind(l3, castor::text::TokenKind::Number));
    }

    // Python
    {
        const std::string_view code =
            "# greet helper\n"
            "def greet(name: str) -> str:\n"
            "    return \"hi \" + name\n";
        TEST_CHECK(hl.parse("python", code));
        TEST_CHECK(hasKind(hl.highlightLine(0), castor::text::TokenKind::Comment));
        const auto l1 = hl.highlightLine(1);
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Keyword));
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Function));
        const auto l2 = hl.highlightLine(2);
        TEST_CHECK(hasKind(l2, castor::text::TokenKind::Keyword));
        TEST_CHECK(hasKind(l2, castor::text::TokenKind::String));
    }

    // TypeScript
    {
        const std::string_view code =
            "// ts helper\n"
            "export function add(a: number, b: number): number {\n"
            "    return a + b + 1;\n"
            "}\n";
        TEST_CHECK(hl.parse("typescript", code));
        TEST_CHECK(hasKind(hl.highlightLine(0), castor::text::TokenKind::Comment));
        const auto l1 = hl.highlightLine(1);
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Keyword));
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Function));
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Type));
        const auto l2 = hl.highlightLine(2);
        TEST_CHECK(hasKind(l2, castor::text::TokenKind::Number));
    }

    // Rust
    {
        const std::string_view code =
            "// rust demo\n"
            "pub fn run(count: i32) -> &'static str {\n"
            "    let _n = count + 7;\n"
            "    \"ok\"\n"
            "}\n";
        TEST_CHECK(hl.parse("rust", code));
        TEST_CHECK(hasKind(hl.highlightLine(0), castor::text::TokenKind::Comment));
        const auto l1 = hl.highlightLine(1);
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Keyword));
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Function));
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Type));
        TEST_CHECK(hasKind(hl.highlightLine(2), castor::text::TokenKind::Number));
        TEST_CHECK(hasKind(hl.highlightLine(3), castor::text::TokenKind::String));
    }

    // Go
    {
        const std::string_view code =
            "// go demo\n"
            "func hello(x int) string {\n"
            "    return \"world\"\n"
            "}\n";
        TEST_CHECK(hl.parse("go", code));
        TEST_CHECK(hasKind(hl.highlightLine(0), castor::text::TokenKind::Comment));
        const auto l1 = hl.highlightLine(1);
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Keyword));
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Function));
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Type));
        TEST_CHECK(hasKind(hl.highlightLine(2), castor::text::TokenKind::String));
    }

    // JSON
    {
        const std::string_view code = "{\n  \"name\": \"castor\",\n  \"count\": 12\n}\n";
        TEST_CHECK(hl.parse("json", code));
        const auto l1 = hl.highlightLine(1);
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Property));
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::String));
        TEST_CHECK(hasKind(hl.highlightLine(2), castor::text::TokenKind::Number));
    }

    // Predicates (#match?, #eq?), TSX tags, YAML/CSS/TOML/Bash, and multiline block comment clamping.
    {
        const std::string_view code = "/* line 0\n   middle line\n   end */\nconst int MAX_9 = 9;\n";
        TEST_CHECK(hl.parse("c", code));
        const auto mid = hl.highlightLine(1, 14);
        TEST_CHECK(mid.size() == 1 && mid[0].kind == castor::text::TokenKind::Comment &&
                   mid[0].startCol == 0 && mid[0].endCol == 14);
        TEST_CHECK(hasKind(hl.highlightLine(3), castor::text::TokenKind::Constant));
    }
    {
        const std::string_view code = "const m = require('fs');\nconst el = <div id=\"x\" />;\n";
        TEST_CHECK(hl.parse("tsx", code));
        TEST_CHECK(hasKind(hl.highlightLine(0), castor::text::TokenKind::Function));
        const auto l1 = hl.highlightLine(1);
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Type));
        TEST_CHECK(hasKind(l1, castor::text::TokenKind::Property));
    }
    {
        TEST_CHECK(hl.parse("bash", "echo -n \"ok\"\n"));
        const auto l0 = hl.highlightLine(0);
        TEST_CHECK(hasKind(l0, castor::text::TokenKind::Function));
        TEST_CHECK(hasKind(l0, castor::text::TokenKind::Constant));
        TEST_CHECK(hasKind(l0, castor::text::TokenKind::String));

        TEST_CHECK(hl.parse("yaml", "name: castor\nport: 8080\n"));
        TEST_CHECK(hasKind(hl.highlightLine(0), castor::text::TokenKind::Property));
        TEST_CHECK(hasKind(hl.highlightLine(1), castor::text::TokenKind::Number));

        TEST_CHECK(hl.parse("css", ".btn { color: #fff; padding: 8px; }\n"));
        const auto c0 = hl.highlightLine(0);
        TEST_CHECK(hasKind(c0, castor::text::TokenKind::Property));
        TEST_CHECK(hasKind(c0, castor::text::TokenKind::Number));

        TEST_CHECK(hl.parse("toml", "enabled = true\nretries = 3\n"));
        TEST_CHECK(hasKind(hl.highlightLine(0), castor::text::TokenKind::Constant));
        TEST_CHECK(hasKind(hl.highlightLine(1), castor::text::TokenKind::Number));
    }

    // Verify incremental edit updates token positions.
    {
        std::string before = "int f() { return 1; }\n";
        TEST_CHECK(hl.parse("cpp", before));
        std::string after = "int f() { return 1234; }\n";
        castor::text::TextEdit edit{};
        edit.startByte = 17;
        edit.oldEndByte = 18;
        edit.newEndByte = 21;
        edit.startRow = edit.oldEndRow = edit.newEndRow = 0;
        edit.startCol = 17;
        edit.oldEndCol = 18;
        edit.newEndCol = 21;
        TEST_CHECK(hl.applyEdit(edit, after));
        const auto spans = hl.highlightLine(0);
        bool sawUpdatedNum = false;
        for (const auto &s : spans) {
            if (s.kind == castor::text::TokenKind::Number && s.startCol == 17 && s.endCol == 21) {
                sawUpdatedNum = true;
            }
        }
        TEST_CHECK(sawUpdatedNum);
    }

    return true;
}

bool testWinDirWatcher()
{
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / "castor_test_dir_watcher";
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir, ec);

    std::mutex mutex;
    std::condition_variable cv;
    bool sawCreated = false;
    bool sawModified = false;

    const fs::path target = tempDir / "watched.txt";

    castor::fs::WinDirWatcher watcher(40);
    std::string err;
    TEST_CHECK(watcher.start(
        tempDir,
        [&](const std::vector<castor::fs::FileChangeEvent> &events) {
            std::lock_guard<std::mutex> lock(mutex);
            for (const auto &ev : events) {
                if (ev.path.filename() == target.filename()) {
                    if (ev.kind == castor::fs::ChangeKind::Added) sawCreated = true;
                    if (ev.kind == castor::fs::ChangeKind::Modified) sawModified = true;
                }
            }
            cv.notify_all();
        },
        &err));

    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    {
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        TEST_CHECK(out.is_open());
        out << "initial\n";
    }

    {
        std::unique_lock<std::mutex> lock(mutex);
        const bool okCreate = cv.wait_for(lock, std::chrono::milliseconds(500), [&]() {
            return sawCreated || sawModified;
        });
        TEST_CHECK(okCreate);
    }

    {
        std::ofstream out(target, std::ios::binary | std::ios::app);
        TEST_CHECK(out.is_open());
        out << "updated\n";
    }

    {
        std::unique_lock<std::mutex> lock(mutex);
        const bool okMod = cv.wait_for(lock, std::chrono::milliseconds(500), [&]() {
            return sawModified;
        });
        TEST_CHECK(okMod);
    }

    watcher.stop();
    fs::remove_all(tempDir, ec);
    return true;
}

bool testLibgit2NonAsciiAndGuards()
{
#ifdef _WIN32
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / L"castor_git_\u6d4b\u8bd5\u76ee\u5f55";
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir, ec);

    const std::string repoUtf8 = castor::platform::wideToUtf8(tempDir.wstring());
    const std::wstring fileWide = L"\u4e2d\u6587\u6587\u4ef6.txt";
    const std::string fileUtf8 = castor::platform::wideToUtf8(fileWide);

    castor::core::Libgit2Service git;
    git_repository *rawRepo = nullptr;
    TEST_CHECK(git_repository_init(&rawRepo, repoUtf8.c_str(), 0) == 0);
    git_repository_free(rawRepo);

    // Reject unborn empty commit cleanly.
    const auto emptyInit = git.commit(repoUtf8, "empty init", "Tester", "tester@example.com");
    TEST_CHECK(!emptyInit.ok);

    {
        std::ofstream out(tempDir / fileWide, std::ios::binary | std::ios::trunc);
        TEST_CHECK(out.is_open());
        out << "hello non-ascii git\n";
    }

    const auto stageRes = git.stageFile(repoUtf8, fileUtf8);
    TEST_CHECK(stageRes.ok);

    const auto commitRes = git.commit(repoUtf8, "add chinese file", "Tester", "tester@example.com");
    TEST_CHECK(commitRes.ok);
    TEST_CHECK(!commitRes.value.empty());

    const auto statusRes = git.status(repoUtf8);
    TEST_CHECK(statusRes.ok);
    TEST_CHECK(statusRes.value.empty());

    // Reject empty commit when index tree matches HEAD.
    const auto emptyCommit = git.commit(repoUtf8, "noop", "Tester", "tester@example.com");
    TEST_CHECK(!emptyCommit.ok);

    fs::remove_all(tempDir, ec);
#endif
    return true;
}

bool testWinMmapNonPersistentNoLock()
{
#ifdef _WIN32
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / "castor_test_mmap_nolock";
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    fs::create_directories(tempDir, ec);

    const fs::path target = tempDir / "editable.cpp";
    const fs::path replacement = tempDir / "editable.cpp.new";
    {
        std::ofstream out(target, std::ios::binary | std::ios::trunc);
        TEST_CHECK(out.is_open());
        out << "int a = 1;\r\nint b = 2;\r\n";
    }

    castor::fs::WinMmapFile mmap;
    std::string err;
    TEST_CHECK(mmap.open(target, &err));
    TEST_CHECK(mmap.isOpen());
    TEST_CHECK(!mmap.hasActiveMapping());
    TEST_CHECK(mmap.hasCrLf());
    TEST_CHECK(mmap.endsWithNewline());
    TEST_CHECK(mmap.lineView(0) == "int a = 1;");

    // Direct overwrite with exclusive access must succeed while WinMmapFile stays open.
    HANDLE hOverwrite = ::CreateFileW(
        target.wstring().c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    TEST_CHECK(hOverwrite != INVALID_HANDLE_VALUE);
    const char *updated = "int a = 42;\n";
    DWORD written = 0;
    TEST_CHECK(::WriteFile(hOverwrite, updated, static_cast<DWORD>(std::strlen(updated)), &written, nullptr));
    ::CloseHandle(hOverwrite);

    // Rename-replace over target must also succeed with zero sharing/mapping errors.
    {
        std::ofstream out(replacement, std::ios::binary | std::ios::trunc);
        TEST_CHECK(out.is_open());
        out << "int a = 99;\n";
    }
    TEST_CHECK(::MoveFileExW(
        replacement.wstring().c_str(),
        target.wstring().c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));

    // In-memory snapshot stays consistent after external overwrites.
    TEST_CHECK(mmap.lineView(0) == "int a = 1;");
    mmap.close();

    fs::remove_all(tempDir, ec);
#endif
    return true;
}

bool testWinDirWatcherNonRecursiveAndSelfStop()
{
    namespace fs = std::filesystem;
    const fs::path tempDir = fs::temp_directory_path() / "castor_test_dir_watcher_nonrec";
    const fs::path subDir = tempDir / "sub";
    std::error_code ec;
    fs::remove_all(tempDir, ec);
    fs::create_directories(subDir, ec);

    std::mutex mutex;
    std::condition_variable cv;
    bool sawTop = false;
    bool sawNested = false;

    const fs::path topFile = tempDir / "top.txt";
    const fs::path nestedFile = subDir / "nested.txt";

    castor::fs::WinDirWatcher watcher(30);
    std::string err;
    TEST_CHECK(watcher.start(
        tempDir,
        [&](const std::vector<castor::fs::FileChangeEvent> &events) {
            bool stopNow = false;
            {
                std::lock_guard<std::mutex> lock(mutex);
                for (const auto &ev : events) {
                    if (ev.path.filename() == nestedFile.filename()) {
                        sawNested = true;
                    }
                    if (ev.path.filename() == topFile.filename()) {
                        sawTop = true;
                        stopNow = true;
                    }
                }
                cv.notify_all();
            }
            if (stopNow) {
                watcher.stop();
            }
        },
        &err,
        false));

    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    {
        std::ofstream out(nestedFile, std::ios::binary | std::ios::trunc);
        TEST_CHECK(out.is_open());
        out << "nested\n";
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    {
        std::lock_guard<std::mutex> lock(mutex);
        TEST_CHECK(!sawNested);
    }

    {
        std::ofstream out(topFile, std::ios::binary | std::ios::trunc);
        TEST_CHECK(out.is_open());
        out << "top\n";
    }
    {
        std::unique_lock<std::mutex> lock(mutex);
        const bool okTop = cv.wait_for(lock, std::chrono::milliseconds(800), [&]() { return sawTop; });
        TEST_CHECK(okTop);
    }

    watcher.stop();
    fs::remove_all(tempDir, ec);
    return true;
}

bool testTreeSitterLargeFilePerf()
{
    constexpr std::size_t kLines = 2000;
    std::string json;
    json.reserve(kLines * 32);
    json += "{\n";
    for (std::size_t i = 0; i < kLines - 2; ++i) {
        json += "  \"k" + std::to_string(i) + "\": " + std::to_string(i) + ((i + 1 < kLines - 2) ? ",\n" : "\n");
    }
    json += "}\n";

    castor::text::TreeSitterHighlighter hl;
    TEST_CHECK(hl.parse("json", json));

    const auto start = std::chrono::steady_clock::now();
    std::size_t spanTotal = 0;
    for (std::size_t row = 0; row < kLines; ++row) {
        const auto spans = hl.highlightLine(row);
        spanTotal += spans.size();
    }
    const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();

    TEST_CHECK(spanTotal > kLines);
    TEST_CHECK(elapsedMs < 500);
    std::fprintf(stdout, "  tree-sitter 2000-line highlight: %lld ms (%zu spans)\n",
                 static_cast<long long>(elapsedMs), spanTotal);
    return true;
}

} // namespace

int runViewerTreeSitterTests()
{
    if (!testWinMmapFile()) return 1;
    if (!testTreeSitterHighlighter()) return 1;
    if (!testWinDirWatcher()) return 1;
    if (!testLibgit2NonAsciiAndGuards()) return 1;
    if (!testWinMmapNonPersistentNoLock()) return 1;
    if (!testWinDirWatcherNonRecursiveAndSelfStop()) return 1;
    if (!testTreeSitterLargeFilePerf()) return 1;
    std::fprintf(stdout, "PASS test_viewer_treesitter (WinMmapFile + TreeSitterHighlighter + WinDirWatcher + Libgit2)\n");
    return 0;
}
