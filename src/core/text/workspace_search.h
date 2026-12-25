#pragma once

#include "core/json/json_value.h"
#include "core/text/compute_pool.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace castor::search {

/// How TextSearchQuery::pattern is interpreted.
enum class TextMatchMode : std::uint8_t {
    Literal = 0,
    /// Literal bounded by characters outside [A-Za-z0-9_].
    WholeWord = 1,
    /// std::regex with the ECMAScript grammar.
    Regex = 2,
};

/// Directory and file filters shared by the walk and the searches.
struct ScanOptions {
    static constexpr std::uint64_t kDefaultMaxFileBytes = 2ull * 1024ull * 1024ull;
    static constexpr std::uint32_t kDefaultPreviewBytes = 240;

    /// Files above this size are skipped and counted, which bounds the work per file.
    std::uint64_t maxFileBytes = kDefaultMaxFileBytes;
    std::uint32_t binarySniffBytes = 8192;
    std::uint32_t maxDepth = 64;
    bool respectGitignore = true;
    /// Skips entries whose name starts with a dot, on top of the built-in directory set.
    bool excludeHidden = false;
    /// Fan-out width per worker; more chunks balance better, fewer cost less synchronization.
    std::uint32_t chunksPerWorker = 4;
    /// Line preview length in bytes around a match.
    std::uint32_t previewBytes = kDefaultPreviewBytes;
    /// Lines longer than this are not matched in Regex mode, because std::regex has no time bound
    /// and a backtracking pattern on a minified line could pin a worker indefinitely.
    std::uint32_t maxRegexLineBytes = 8192;
};

struct FileWalkStats {
    std::size_t files = 0;
    std::size_t directories = 0;
    std::size_t ignoredFiles = 0;
    std::size_t ignoredDirectories = 0;
    std::size_t unreadableDirectories = 0;
};

/// Searchable files of one workspace tree.
struct FileList {
    std::filesystem::path root;
    /// UTF-8, '/'-separated, sorted, so every consumer sees a stable order.
    std::vector<std::string> files;
    FileWalkStats stats;
    bool cancelled = false;
    std::string error;
};

struct FileMatch {
    std::string path;
    std::int32_t score = 0;
    /// Byte offsets into path where the query characters matched, one per query byte.
    std::vector<std::uint32_t> matchOffsets;
};

struct FileSearchQuery {
    std::string query;
    std::size_t maxResults = 200;
};

struct FileSearchResult {
    /// Best first; equal scores order by path length, then by path.
    std::vector<FileMatch> files;
};

struct TextMatch {
    std::string path;
    std::uint64_t line = 1;
    /// One-based, counted in UTF-16 code units like QString, so a text cursor can use it as is.
    std::uint32_t column = 1;
    std::uint32_t length = 0;
    /// Zero-based offset of the first matched byte in the file.
    std::uint64_t byteOffset = 0;
    /// Line text around the match, cut at ScanOptions::previewBytes for long lines.
    std::string preview;
    /// One-based line column at which preview starts.
    std::uint32_t previewColumn = 1;
    bool previewTruncated = false;
};

struct TextSearchQuery {
    std::string pattern;
    TextMatchMode mode = TextMatchMode::Literal;
    bool caseSensitive = false;
    std::size_t maxResults = 1000;
    /// Per-file share of maxResults, so one dense file cannot crowd out the rest of the tree.
    std::size_t maxMatchesPerFile = 200;
};

struct TextSearchStats {
    std::size_t filesScanned = 0;
    std::size_t filesSkippedBinary = 0;
    std::size_t filesSkippedOversized = 0;
    std::size_t filesUnreadable = 0;
    std::uint64_t bytesScanned = 0;
    /// Matches existed beyond maxResults or beyond maxMatchesPerFile.
    bool truncated = false;
};

struct TextSearchResult {
    /// File order of FileList, then line order inside each file.
    std::vector<TextMatch> matches;
    TextSearchStats stats;
    bool cancelled = false;
    /// Non-empty for an invalid pattern or a pool failure; matches are then empty or partial.
    std::string error;
};

/// True for the built-in skipped directories: .git, .xmake, build, node_modules, .vs.
bool isDefaultIgnoredDirectory(std::string_view name);

/// Walks the tree once; keep the result and rerun searches against it while the user types.
FileList listWorkspaceFiles(const std::filesystem::path &root, const ScanOptions &options = {},
                            const compute::CancellationToken &token = {});

/// Subsequence match of query against every path, ranked by boundary and proximity bonuses.
FileSearchResult searchFiles(const FileList &files, const FileSearchQuery &query);

/// Scans the listed files in parallel on pool (the shared pool when null) and blocks until done.
TextSearchResult searchText(const FileList &files, const TextSearchQuery &query,
                            const ScanOptions &options = {}, const compute::CancellationToken &token = {},
                            compute::IComputePool *pool = nullptr);

json::JsonValue fileMatchToJson(const FileMatch &match);
json::JsonValue fileSearchResultToJson(const FileSearchResult &result);
json::JsonValue textMatchToJson(const TextMatch &match);
json::JsonValue textSearchResultToJson(const TextSearchResult &result);

} // namespace castor::search
