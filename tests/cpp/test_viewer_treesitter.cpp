#include "core/text/treesitter_highlighter.h"
#include "platform/fs/win_dir_watcher.h"
#include "platform/fs/win_mmap_file.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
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

} // namespace

int runViewerTreeSitterTests()
{
    if (!testWinMmapFile()) return 1;
    if (!testTreeSitterHighlighter()) return 1;
    if (!testWinDirWatcher()) return 1;
    std::fprintf(stdout, "PASS test_viewer_treesitter (WinMmapFile + TreeSitterHighlighter + WinDirWatcher)\n");
    return 0;
}
