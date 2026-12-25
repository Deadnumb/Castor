#include "core/text/workspace_search.h"

#include "core/text/file_slice_reader.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <regex>
#include <sstream>
#include <system_error>
#include <utility>

namespace castor::search {

namespace {

using compute::CancellationToken;

constexpr std::uint64_t kMaxGitignoreBytes = 1024ull * 1024ull;
constexpr std::size_t kNoIndex = ~std::size_t{0};
constexpr std::int32_t kNone = -1;

// Matches c against the [...] class that starts at pattern[p]; p advances past the class.
bool matchClass(std::string_view pattern, std::size_t &p, unsigned char c)
{
    std::size_t q = p + 1;
    const bool negate = q < pattern.size() && (pattern[q] == '!' || pattern[q] == '^');
    if (negate) {
        ++q;
    }
    bool hit = false;
    // A ']' right behind the bracket or the negation is a literal member.
    for (bool first = true; q < pattern.size() && (pattern[q] != ']' || first); first = false) {
        const unsigned char low = static_cast<unsigned char>(pattern[q++]);
        unsigned char high = low;
        if (q + 1 < pattern.size() && pattern[q] == '-' && pattern[q + 1] != ']') {
            high = static_cast<unsigned char>(pattern[q + 1]); // A range such as a-z.
            q += 2;
        }
        // The raw and the folded test together let [a-z] admit 'A' without widening other ranges.
        hit = hit || (c >= low && c <= high) || (asciiLower(c) >= asciiLower(low) && asciiLower(c) <= asciiLower(high));
    }
    if (q >= pattern.size()) {
        return false; // An unterminated class matches nothing.
    }
    p = q + 1;
    return hit != negate;
}

/// Single-segment glob with *, ?, [...] classes, and backslash escapes, compared ASCII
/// case-insensitively.
bool globMatch(std::string_view pattern, std::string_view text)
{
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t starPattern = kNoIndex;
    std::size_t starText = 0;
    // Matches one text byte against the pattern item at pattern[p] and advances p past the item.
    const auto matchOne = [&](unsigned char c) {
        const char item = pattern[p];
        if (item == '\\' && p + 1 < pattern.size()) {
            ++p; // The next byte is an ordinary literal.
        }
        if (item == '[') {
            return matchClass(pattern, p, c);
        }
        ++p;
        return item == '?' || asciiLower(static_cast<unsigned char>(pattern[p - 1])) == asciiLower(c);
    };
    while (t < text.size()) {
        const unsigned char c = static_cast<unsigned char>(text[t]);
        if (p < pattern.size() && pattern[p] == '*') {
            starPattern = p++; // Keep the wildcard: a later mismatch retries with one more byte.
            starText = t;
        } else if (p < pattern.size() && matchOne(c)) {
            ++t;
        } else if (starPattern == kNoIndex) {
            return false;
        } else {
            p = starPattern + 1;
            t = ++starText;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

/**
 * One parsed .gitignore file. Patterns are relative to the directory holding the file.
 *
 * The syntax covers everyday repositories: blank and '#' lines, '!' negation, a trailing '/' for
 * directories, a leading or inner '/' anchoring to the file's directory, '*', '?', '[...]', and
 * whole-segment '**', backslash escapes, and trailing-space trimming. The last matching pattern
 * wins, and an ignored directory is never descended into, so negation cannot re-include below it.
 */
class GitignoreRules {
public:
    explicit GitignoreRules(std::string_view text)
    {
        for (std::size_t start = 0; start < text.size();) {
            const std::size_t newline = text.find('\n', start);
            std::string_view line = text.substr(start, newline == std::string_view::npos ? std::string_view::npos : newline - start);
            addPattern(!line.empty() && line.back() == '\r' ? line.substr(0, line.size() - 1) : line);
            if (newline == std::string_view::npos) break;
            start = newline + 1;
        }
    }

    /// 0 when nothing matches, 1 when the last matching pattern ignores, -1 when it re-includes.
    int decide(std::string_view name, std::string_view relativePath, bool isDirectory) const;

private:
    struct Pattern {
        std::vector<std::string> segments;
        bool negated = false;
        bool dirOnly = false;
        bool basenameOnly = false;
    };

    void addPattern(std::string_view line);
    static bool matchSegments(const Pattern &pattern, std::size_t segment, std::string_view rest);

    std::vector<Pattern> m_patterns;
};

void GitignoreRules::addPattern(std::string_view line)
{
    if (line.empty() || line.front() == '#') {
        return;
    }
    std::string text(line);
    Pattern pattern;
    if (text.front() == '!') {
        pattern.negated = true;
        text.erase(0, 1);
    }
    // Trailing spaces are not part of the pattern unless one is escaped.
    while (!text.empty() && text.back() == ' ' && (text.size() < 2 || text[text.size() - 2] != '\\')) text.pop_back();
    if (!text.empty() && text.back() == '/') {
        pattern.dirOnly = true;
        text.pop_back();
    }
    if (text.empty()) {
        return;
    }
    bool anchored = text.front() == '/' || text.find('/') != std::string::npos;
    if (text.front() == '/') {
        text.erase(0, 1);
    }
    std::istringstream parts(text);
    for (std::string part; std::getline(parts, part, '/');) {
        if (!part.empty()) {
            pattern.segments.push_back(part);
        }
    }
    if (pattern.segments.empty()) {
        return;
    }
    // A pattern with an inner slash matches at any depth, as git treats it.
    if (!anchored && pattern.segments.size() > 1) {
        pattern.segments.insert(pattern.segments.begin(), "**");
    }
    // "**/name" with nothing after it is a name match at any depth.
    if (pattern.segments.size() == 2 && pattern.segments.front() == "**") {
        pattern.segments.erase(pattern.segments.begin());
        anchored = false;
    }
    pattern.basenameOnly = pattern.segments.size() == 1 && !anchored;
    m_patterns.push_back(std::move(pattern));
}

bool GitignoreRules::matchSegments(const Pattern &pattern, std::size_t segment, std::string_view rest)
{
    const std::string &part = pattern.segments[segment];
    const bool last = segment + 1 == pattern.segments.size();
    if (part == "**") {
        // As the last segment it matches everything inside; otherwise zero or more directories.
        if (last) {
            return !rest.empty();
        }
        for (std::string_view skip = rest;;) {
            if (matchSegments(pattern, segment + 1, skip)) {
                return true;
            }
            const std::size_t cut = skip.find('/');
            if (cut == std::string_view::npos) {
                return false;
            }
            skip = skip.substr(cut + 1);
        }
    }
    const std::size_t slash = rest.find('/');
    if (!globMatch(part, rest.substr(0, slash))) {
        return false;
    }
    if (last) {
        return slash == std::string_view::npos;
    }
    return slash != std::string_view::npos && matchSegments(pattern, segment + 1, rest.substr(slash + 1));
}

int GitignoreRules::decide(std::string_view name, std::string_view relativePath, bool isDirectory) const
{
    // The last matching pattern wins, so a backwards scan stops at the first hit.
    for (auto it = m_patterns.rbegin(); it != m_patterns.rend(); ++it) {
        if (it->dirOnly && !isDirectory) {
            continue;
        }
        const bool hit = it->basenameOnly ? globMatch(it->segments.front(), name) : matchSegments(*it, 0, relativePath);
        if (hit) {
            return it->negated ? -1 : 1;
        }
    }
    return 0;
}

/** Patterns of every .gitignore on the path from the workspace root down to one directory. */
struct IgnoreChain {
    std::shared_ptr<const IgnoreChain> parent;
    std::unique_ptr<GitignoreRules> rules;
    // Length of the root-relative path of the directory holding the .gitignore file.
    std::size_t prefixLen = 0;
};

int chainDecide(const IgnoreChain *chain, std::string_view name, std::string_view rootRelative, bool isDirectory)
{
    // Deeper files take precedence over shallower ones, so the first decisive node wins.
    for (const IgnoreChain *node = chain; node != nullptr; node = node->parent.get()) {
        if (node->rules == nullptr || rootRelative.size() <= node->prefixLen) {
            continue;
        }
        const std::size_t start = node->prefixLen == 0 ? 0 : node->prefixLen + 1;
        const int decision = node->rules->decide(name, rootRelative.substr(start), isDirectory);
        if (decision != 0) {
            return decision;
        }
    }
    return 0;
}

void walkTree(const std::filesystem::path &root, const ScanOptions &options, const CancellationToken &token,
              FileList &out)
{
    struct Pending {
        std::filesystem::path path;
        std::string rel;
        std::shared_ptr<const IgnoreChain> chain;
        std::uint32_t depth = 0;
    };

    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) {
        out.error = "Not a directory: " + pathToUtf8(root);
        return;
    }
    std::vector<Pending> pending;
    pending.push_back({root, {}, nullptr, 0});
    std::vector<std::filesystem::directory_entry> entries;

    while (!pending.empty()) {
        if (token.cancelled()) {
            out.cancelled = true;
            return;
        }
        const Pending dir = std::move(pending.back());
        pending.pop_back();
        entries.clear();
        std::error_code stepError;
        std::filesystem::directory_iterator it(dir.path, stepError), end;
        if (stepError) {
            ++out.stats.unreadableDirectories;
            continue;
        }
        // The whole directory is listed first. Its .gitignore is part of the same enumeration, so
        // the rules apply to the other entries without one extra probe per directory.
        for (; it != end; it.increment(stepError)) {
            if (stepError) {
                ++out.stats.unreadableDirectories;
                break;
            }
            entries.push_back(*it);
            if (entries.size() % 4096 == 0 && token.cancelled()) {
                out.cancelled = true;
                return;
            }
        }

        std::shared_ptr<const IgnoreChain> chain = dir.chain;
        for (const std::filesystem::directory_entry &found : entries) {
            if (!options.respectGitignore || found.path().filename() != ".gitignore") {
                continue;
            }
            std::string text;
            const BoundedRead rules = readBounded(found.path(), kMaxGitignoreBytes, text);
            if (rules.outcome != ReadOutcome::Ok) {
                continue;
            }
            auto node = std::make_shared<IgnoreChain>();
            node->parent = std::move(chain);
            node->rules = std::make_unique<GitignoreRules>(rules.bytes);
            node->prefixLen = dir.rel.size();
            chain = std::move(node);
        }

        const std::string prefix = dir.rel.empty() ? std::string() : dir.rel + "/";
        for (const std::filesystem::directory_entry &found : entries) {
            std::error_code statusError;
            const bool isDirectory = found.is_directory(statusError);
            statusError.clear();
            const std::string name = pathToUtf8(found.path().filename());
            if (options.excludeHidden && name.front() == '.') {
                continue;
            }
            if (isDirectory && isDefaultIgnoredDirectory(name)) {
                ++out.stats.ignoredDirectories;
                continue;
            }
            const std::string rel = prefix + name;
            if (chain && chainDecide(chain.get(), name, rel, isDirectory) > 0) {
                ++(isDirectory ? out.stats.ignoredDirectories : out.stats.ignoredFiles);
                continue;
            }
            if (!isDirectory) {
                out.files.push_back(std::move(rel));
                continue;
            }
            ++out.stats.directories;
            // Symlinked directories are the only way to form a cycle, and the depth cap bounds
            // trees that are deep by construction.
            const bool isSymlink = found.is_symlink(statusError);
            if (!isSymlink && dir.depth < options.maxDepth) {
                pending.push_back({found.path(), std::move(rel), chain, dir.depth + 1});
            }
        }
    }
    std::sort(out.files.begin(), out.files.end());
}

/// Optimal-alignment fuzzy scorer for paths in the style of quick-open rankings.
struct FuzzyScorer {
    /**
     * Scores lower-cased query as a subsequence of path. Returns false when the query is not a
     * subsequence; otherwise offsets holds, per query byte, the path byte it matched.
     */
    bool score(std::string_view path, std::string_view query, std::int32_t &score,
               std::vector<std::uint32_t> &offsets);

    std::string m_folded;
    std::vector<std::int32_t> m_previous;
    std::vector<std::int32_t> m_current;
    std::vector<std::uint32_t> m_trace;
};

bool FuzzyScorer::score(std::string_view path, std::string_view query, std::int32_t &score,
                        std::vector<std::uint32_t> &offsets)
{
    const std::size_t n = path.size();
    const std::size_t m = query.size();
    // The trace table is m * n entries; past this size a path is not a quick-open candidate.
    if (m == 0 || m > n || m * n > (1u << 22)) {
        return false;
    }
    m_folded = loweredAscii(path);
    const std::size_t base = path.rfind('/') + 1;

    // A greedy pass rejects most paths before the alignment table is built.
    std::size_t taken = 0;
    for (std::size_t j = 0; j < n && taken < m; ++j) {
        if (m_folded[j] == query[taken]) {
            ++taken;
        }
    }
    if (taken < m) return false;

    // Dynamic programming over (query byte, path byte). Every cell takes its best predecessor:
    // any earlier match, or the directly adjacent one with a proximity bonus. A byte opens a word
    // at the path start, after a separator, or at a camel-case hump; such bytes score higher.
    const auto opensWord = [&](std::size_t j) {
        if (j == 0) return true;
        const char previous = path[j - 1];
        const char current = path[j];
        const bool hump = current >= 'A' && current <= 'Z' && !(previous >= 'A' && previous <= 'Z') &&
                          !(previous >= '0' && previous <= '9');
        return previous == '/' || previous == '.' || previous == '-' || previous == '_' || previous == ' ' || hump;
    };
    const auto charScore = [&](std::size_t j) {
        const bool inBase = j >= base;
        return (inBase ? 10 : 4) + (opensWord(j) ? (inBase ? 14 : 6) : 0);
    };
    m_previous.assign(n, kNone);
    m_current.assign(n, kNone);
    m_trace.assign(m * n, 0);
    for (std::size_t i = 0; i < m; ++i) {
        std::uint32_t *trace = m_trace.data() + i * n;
        std::int32_t runBest = kNone; // Best predecessor in the previous row, up to column j - 2.
        std::uint32_t runIndex = 0;
        for (std::size_t j = 0; j < n; ++j) {
            m_current[j] = kNone;
            if (m_folded[j] == query[i]) {
                if (i == 0) {
                    m_current[j] = charScore(j);
                } else {
                    std::int32_t best = runBest;
                    std::uint32_t from = runIndex;
                    if (j > 0 && m_previous[j - 1] != kNone) {
                        const std::int32_t adjacent = m_previous[j - 1] + (j >= base ? 8 : 4);
                        if (best == kNone || adjacent >= best) {
                            best = adjacent;
                            from = static_cast<std::uint32_t>(j); // Predecessor index plus one.
                        }
                    }
                    if (best != kNone) {
                        m_current[j] = best + charScore(j);
                        trace[j] = from;
                    }
                }
            }
            if (i > 0 && j > 0 && m_previous[j - 1] != kNone && (runBest == kNone || m_previous[j - 1] > runBest)) {
                runBest = m_previous[j - 1];
                runIndex = static_cast<std::uint32_t>(j);
            }
        }
        m_previous.swap(m_current);
    }

    // Scores are positive, so the largest cell of the last row ends the best alignment.
    const auto bestCell = std::max_element(m_previous.begin(), m_previous.end());
    if (*bestCell == kNone) return false;
    const std::int32_t best = *bestCell;
    offsets.resize(m);
    std::size_t j = static_cast<std::size_t>(bestCell - m_previous.begin());
    for (std::size_t i = m; i-- > 0;) {
        offsets[i] = static_cast<std::uint32_t>(j);
        if (i > 0) {
            j = m_trace[i * n + j] - 1;
        }
    }

    // Exact names outrank fragments, and the length term prefers shorter paths among equals.
    std::int32_t total = best;
    const std::size_t baseLength = n - base;
    const std::string_view tail = std::string_view(m_folded).substr(base);
    const std::size_t dot = tail.rfind('.');
    const std::size_t stemLength = (dot == std::string_view::npos || dot == 0) ? baseLength : dot;
    if (baseLength == m && tail == query) {
        total += 300; // The whole name is the query.
    } else if (stemLength == m && tail.substr(0, stemLength) == query) {
        total += 200; // The name without its extension is the query.
    }
    if (offsets.front() == base) {
        total += 30; // The match starts the name.
    }
    score = total - static_cast<std::int32_t>(n / 16);
    return true;
}

/// Query prepared once per search and shared read-only by every worker.
struct CompiledQuery {
    TextMatchMode mode = TextMatchMode::Literal;
    bool caseSensitive = false;
    std::string needle; // Lower-cased unless caseSensitive or mode is Regex.
    std::regex regex;

    bool compile(const TextSearchQuery &query, std::string *error)
    {
        mode = query.mode;
        caseSensitive = query.caseSensitive;
        needle = (caseSensitive || mode == TextMatchMode::Regex) ? query.pattern : loweredAscii(query.pattern);
        if (mode != TextMatchMode::Regex) {
            return true;
        }
        const auto flags = std::regex::ECMAScript | (caseSensitive ? std::regex::flag_type{} : std::regex::icase);
        try {
            regex.assign(query.pattern, flags);
            return true;
        } catch (const std::regex_error &e) {
            // A broken pattern is user input, not a crash: it is reported like any failed query.
            *error = std::string("Invalid regular expression: ") + e.what();
            return false;
        }
    }
};

// Byte offset and byte length of a match inside one line.
using Span = std::pair<std::uint32_t, std::uint32_t>;

bool isWordByte(char c)
{
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
}

// Position of needle in hay at or after from, or kNoIndex. The first byte is located with memchr.
std::size_t findLiteral(std::string_view hay, std::string_view needle, std::size_t from)
{
    if (needle.empty() || hay.size() < needle.size()) {
        return kNoIndex;
    }
    const std::size_t last = hay.size() - needle.size();
    for (std::size_t at = from; at <= last;) {
        const void *hit = std::memchr(hay.data() + at, needle.front(), last - at + 1);
        if (hit == nullptr) {
            return kNoIndex;
        }
        at = static_cast<std::size_t>(static_cast<const char *>(hit) - hay.data());
        if (std::memcmp(hay.data() + at, needle.data(), needle.size()) == 0) {
            return at;
        }
        ++at;
    }
    return kNoIndex;
}

/// Appends at most limit non-empty matches of line to spans.
void collectSpans(const CompiledQuery &query, std::string_view line, const ScanOptions &options,
                  std::size_t limit, std::vector<Span> &spans)
{
    const std::size_t before = spans.size();
    if (query.mode == TextMatchMode::Regex) {
        // std::regex has no time bound, so a backtracking pattern never sees a minified line.
        if (line.size() > options.maxRegexLineBytes) {
            return;
        }
        using Iterator = std::regex_iterator<std::string_view::const_iterator>;
        for (Iterator it(line.begin(), line.end(), query.regex); it != Iterator() && spans.size() - before < limit; ++it) {
            if ((*it).length() > 0) {
                spans.emplace_back(static_cast<std::uint32_t>((*it).position()),
                                   static_cast<std::uint32_t>((*it).length()));
            }
        }
        return;
    }
    const bool wholeWord = query.mode == TextMatchMode::WholeWord;
    const std::size_t size = query.needle.size();
    for (std::size_t from = 0; spans.size() - before < limit;) {
        const std::size_t at = findLiteral(line, query.needle, from);
        if (at == kNoIndex) {
            return;
        }
        const std::size_t end = at + size;
        // A word boundary is any byte outside [A-Za-z0-9_], which also holds for non-ASCII text.
        const bool bounded = !wholeWord || ((at == 0 || !isWordByte(line[at - 1])) &&
                                            (end == line.size() || !isWordByte(line[end])));
        if (bounded) {
            spans.emplace_back(static_cast<std::uint32_t>(at), static_cast<std::uint32_t>(size));
        }
        from = bounded ? end : at + 1;
    }
}

/// Output of one chunk of the file list, merged in list order after the fan-out.
struct ChunkOutput {
    std::size_t first = 0;
    std::vector<TextMatch> matches;
    TextSearchStats stats;
};

void scanChunk(const CompiledQuery &query, const FileList &files, std::size_t first, std::size_t last,
               const TextSearchQuery &limits, const ScanOptions &options, const CancellationToken &token,
               std::atomic<bool> &saturated, ChunkOutput &out)
{
    // Every limit is probed with one extra match, which makes the truncated flag exact instead of
    // a guess made when a count merely reaches the limit.
    constexpr std::size_t kUnlimited = std::size_t{1} << 62;
    const std::size_t budget = (limits.maxResults > 0 ? limits.maxResults : kUnlimited) + 1;
    const std::size_t fileCap = limits.maxMatchesPerFile > 0 ? limits.maxMatchesPerFile : kUnlimited;
    const std::size_t preview = std::max<std::uint32_t>(1, options.previewBytes);
    // A case-insensitive literal search runs over a folded copy so every file takes the fast byte
    // scan; previews always come from the original bytes.
    const bool fold = !query.caseSensitive && query.mode != TextMatchMode::Regex;
    std::string buffer;
    std::string folded;
    std::vector<Span> spans;
    for (std::size_t index = first; index < last; ++index) {
        // Polling every eight files keeps cancellation prompt at a negligible cost.
        if ((index - first) % 8 == 0 && (token.cancelled() || saturated.load(std::memory_order_relaxed))) {
            return;
        }
        const BoundedRead read = readBounded(files.root / pathFromUtf8(files.files[index]), options.maxFileBytes, buffer);
        if (read.outcome == ReadOutcome::Oversized) { ++out.stats.filesSkippedOversized; continue; }
        if (read.outcome == ReadOutcome::Unreadable) { ++out.stats.filesUnreadable; continue; }
        if (containsNul(read.bytes, options.binarySniffBytes)) { ++out.stats.filesSkippedBinary; continue; }
        ++out.stats.filesScanned;
        out.stats.bytesScanned += read.bytes.size();
        if (fold) folded = loweredAscii(read.bytes);
        const std::string_view hay = fold ? std::string_view(folded) : read.bytes;
        const std::string_view raw = read.bytes;
        const std::size_t beforeFile = out.matches.size();
        const std::size_t room = budget > beforeFile ? budget - beforeFile : 0;
        std::size_t lineStart = 0;
        std::uint64_t lineNumber = 1;
        while (lineStart < hay.size()) {
            const void *hit = std::memchr(hay.data() + lineStart, '\n', hay.size() - lineStart);
            const std::size_t breakAt = hit ? static_cast<std::size_t>(static_cast<const char *>(hit) - hay.data()) : hay.size();
            std::size_t lineEnd = (breakAt > lineStart && hay[breakAt - 1] == '\r') ? breakAt - 1 : breakAt;
            const std::string_view rawLine = raw.substr(lineStart, lineEnd - lineStart);
            spans.clear();
            // The per-file share and the chunk budget bound what one line may still contribute.
            const std::size_t fileMatches = out.matches.size() - beforeFile;
            if (std::min(fileCap + 1, room) == fileMatches) {
                if (fileMatches > fileCap) {
                    out.stats.truncated = true; // The probe match proves the file exceeds its share.
                    out.matches.resize(beforeFile + fileCap);
                }
                break;
            }
            collectSpans(query, hay.substr(lineStart, lineEnd - lineStart), options,
                         std::min(fileCap + 1, room) - fileMatches, spans);
            Utf16ColumnCounter matchColumn; // From the line start up to each match.
            Utf16ColumnCounter windowStart; // From the line start up to each cut preview.
            for (const Span &span : spans) {
                TextMatch &match = out.matches.emplace_back();
                match.path = files.files[index];
                match.line = lineNumber;
                match.byteOffset = lineStart + span.first;
                match.column = 1 + matchColumn.upTo(rawLine, span.first);
                match.length = matchColumn.upTo(rawLine, span.first + span.second) - (match.column - 1);
                if (rawLine.size() <= preview) {
                    match.preview.assign(rawLine);
                    continue;
                }
                // Center the window on a long (minified) line, keeping whole code points at both edges.
                const std::size_t shown = std::min<std::size_t>(span.second, preview);
                const std::size_t head = span.first - std::min<std::size_t>(span.first, (preview - shown) / 2);
                std::size_t stop = std::min(rawLine.size(), head + preview);
                std::size_t start = stop - preview;
                while (start > 0 && (static_cast<unsigned char>(rawLine[start]) & 0xC0) == 0x80) --start;
                while (stop < rawLine.size() && (static_cast<unsigned char>(rawLine[stop]) & 0xC0) == 0x80) --stop;
                match.preview.assign(rawLine.substr(start, stop - start));
                match.previewColumn = 1 + windowStart.upTo(rawLine, start);
                match.previewTruncated = true;
            }
            if (out.matches.size() >= budget || breakAt == hay.size() || (lineNumber % 256 == 0 && token.cancelled())) {
                break;
            }
            lineStart = breakAt + 1;
            ++lineNumber;
        }
        if (out.matches.size() >= budget) {
            // The probe match proves that the result cap drops matches.
            out.stats.truncated = true;
            saturated.store(true, std::memory_order_relaxed);
            return;
        }
    }
}

} // namespace

bool isDefaultIgnoredDirectory(std::string_view name)
{
    static constexpr std::string_view kDefaultIgnored[] = {".git", ".xmake", "build", "node_modules", ".vs"};
    const std::string folded = loweredAscii(name);
    return std::find(std::begin(kDefaultIgnored), std::end(kDefaultIgnored), folded) != std::end(kDefaultIgnored);
}

FileList listWorkspaceFiles(const std::filesystem::path &root, const ScanOptions &options,
                            const CancellationToken &token)
{
    FileList list;
    list.root = root;
    walkTree(root, options, token, list);
    list.stats.files = list.files.size();
    return list;
}

FileSearchResult searchFiles(const FileList &files, const FileSearchQuery &query)
{
    FileSearchResult result;
    const std::string needle = loweredAscii(query.query);
    FuzzyScorer scorer;
    std::int32_t score = 0;
    std::vector<std::uint32_t> offsets;
    for (const std::string &path : files.files) {
        if (!needle.empty() && scorer.score(path, needle, score, offsets)) {
            result.files.push_back({path, score, offsets});
        }
    }
    std::sort(result.files.begin(), result.files.end(), [](const FileMatch &a, const FileMatch &b) {
        if (a.score != b.score) return a.score > b.score;
        if (a.path.size() != b.path.size()) return a.path.size() < b.path.size();
        return a.path < b.path;
    });
    if (query.maxResults > 0 && result.files.size() > query.maxResults) {
        result.files.resize(query.maxResults);
    }
    return result;
}

TextSearchResult searchText(const FileList &files, const TextSearchQuery &query, const ScanOptions &options,
                            const CancellationToken &token, compute::IComputePool *pool)
{
    TextSearchResult result;
    CompiledQuery compiled;
    if (query.pattern.empty() || files.files.empty()) {
        return result;
    }
    if (!compiled.compile(query, &result.error)) {
        return result;
    }
    if (token.cancelled()) {
        result.cancelled = true;
        return result;
    }

    compute::IComputePool &executor = pool ? *pool : compute::sharedComputePool();
    const std::size_t maxChunks = std::max<std::size_t>(1, executor.workerCount() * options.chunksPerWorker);
    std::mutex sinkMutex;
    std::vector<ChunkOutput> outputs;
    std::atomic<bool> saturated = false;
    const bool accepted = executor.forEachChunk(
        token, files.files.size(), maxChunks, [&](std::size_t first, std::size_t last) {
            ChunkOutput out;
            out.first = first;
            scanChunk(compiled, files, first, last, query, options, token, saturated, out);
            // Chunks finish out of order: the sink keeps them apart and the merge restores list order.
            std::lock_guard<std::mutex> lock(sinkMutex);
            outputs.push_back(std::move(out));
        });

    std::sort(outputs.begin(), outputs.end(), [](const ChunkOutput &a, const ChunkOutput &b) { return a.first < b.first; });
    for (ChunkOutput &out : outputs) {
        TextSearchStats &stats = result.stats;
        stats.filesScanned += out.stats.filesScanned;
        stats.filesSkippedBinary += out.stats.filesSkippedBinary;
        stats.filesSkippedOversized += out.stats.filesSkippedOversized;
        stats.filesUnreadable += out.stats.filesUnreadable;
        stats.bytesScanned += out.stats.bytesScanned;
        stats.truncated = stats.truncated || out.stats.truncated;
        result.matches.insert(result.matches.end(), std::make_move_iterator(out.matches.begin()),
                              std::make_move_iterator(out.matches.end()));
    }
    const std::size_t budget = query.maxResults > 0 ? query.maxResults : ~std::size_t{0};
    if (result.matches.size() > budget) {
        result.stats.truncated = true;
        result.matches.resize(budget);
    }
    result.cancelled = token.cancelled();
    if (!accepted && !result.cancelled) {
        result.error = "Compute pool stopped accepting work during the search";
    }
    return result;
}

json::JsonValue textMatchToJson(const TextMatch &match)
{
    return json::JsonValue::object({
        {"path", match.path}, {"line", match.line}, {"column", match.column}, {"length", match.length},
        {"byteOffset", match.byteOffset}, {"preview", match.preview},
        {"previewColumn", match.previewColumn}, {"previewTruncated", match.previewTruncated},
    });
}

json::JsonValue textSearchResultToJson(const TextSearchResult &result)
{
    json::JsonValue matches = json::JsonValue::array();
    for (const TextMatch &match : result.matches) {
        matches.append(textMatchToJson(match));
    }
    const TextSearchStats &stats = result.stats;
    return json::JsonValue::object({
        {"matches", std::move(matches)},
        {"stats", json::JsonValue::object({
                      {"filesScanned", stats.filesScanned},
                      {"filesSkippedBinary", stats.filesSkippedBinary},
                      {"filesSkippedOversized", stats.filesSkippedOversized},
                      {"filesUnreadable", stats.filesUnreadable},
                      {"bytesScanned", stats.bytesScanned},
                      {"truncated", stats.truncated},
                  })},
        {"cancelled", result.cancelled},
        {"error", result.error},
    });
}

json::JsonValue fileMatchToJson(const FileMatch &match)
{
    return json::JsonValue::object({
        {"path", match.path},
        {"score", match.score},
        {"matchOffsets", json::JsonValue::arrayFrom(match.matchOffsets)},
    });
}

json::JsonValue fileSearchResultToJson(const FileSearchResult &result)
{
    json::JsonValue files = json::JsonValue::array();
    for (const FileMatch &match : result.files) {
        files.append(fileMatchToJson(match));
    }
    return json::JsonValue::object({{"files", std::move(files)}});
}

} // namespace castor::search
