#include "core/text/treesitter_highlighter.h"

#include "ts_highlight_queries.h"

#include <tree_sitter/api.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <regex>
#include <string>
#include <utility>
#include <vector>

extern "C" {
const TSLanguage *tree_sitter_c(void);
const TSLanguage *tree_sitter_cpp(void);
const TSLanguage *tree_sitter_python(void);
const TSLanguage *tree_sitter_javascript(void);
const TSLanguage *tree_sitter_typescript(void);
const TSLanguage *tree_sitter_tsx(void);
const TSLanguage *tree_sitter_rust(void);
const TSLanguage *tree_sitter_go(void);
const TSLanguage *tree_sitter_json(void);
const TSLanguage *tree_sitter_bash(void);
const TSLanguage *tree_sitter_yaml(void);
const TSLanguage *tree_sitter_css(void);
const TSLanguage *tree_sitter_toml(void);
}

namespace castor::text {

namespace {

using QueryPtr = std::unique_ptr<TSQuery, decltype(&ts_query_delete)>;

struct BuiltinSpec {
    std::string_view id;
    const TSLanguage *(*factory)();
    std::string_view aliases;
};

constexpr BuiltinSpec kBuiltins[] = {{"c", tree_sitter_c, " h "},
                                     {"cpp", tree_sitter_cpp, " c++ cxx cc hpp hh hxx "},
                                     {"python", tree_sitter_python, " py pyw "},
                                     {"javascript", tree_sitter_javascript, " js mjs cjs jsx "},
                                     {"typescript", tree_sitter_typescript, " ts mts cts "},
                                     {"tsx", tree_sitter_tsx, ""},
                                     {"rust", tree_sitter_rust, " rs "},
                                     {"go", tree_sitter_go, " golang "},
                                     {"json", tree_sitter_json, " jsonc "},
                                     {"bash", tree_sitter_bash, " sh zsh shell "},
                                     {"yaml", tree_sitter_yaml, " yml "},
                                     {"css", tree_sitter_css, " scss less "},
                                     {"toml", tree_sitter_toml, ""}};

struct CaptureRule {
    std::string_view prefix;
    TokenKind kind;
};

constexpr CaptureRule kCaptureMap[] = {
    {"comment", TokenKind::Comment},         {"string.special.key", TokenKind::Property},
    {"string.escape", TokenKind::Constant},  {"escape", TokenKind::Constant},
    {"string", TokenKind::String},           {"keyword", TokenKind::Keyword},
    {"function", TokenKind::Function},       {"type", TokenKind::Type},
    {"constructor", TokenKind::Type},        {"tag", TokenKind::Type},
    {"number", TokenKind::Number},           {"constant", TokenKind::Constant},
    {"boolean", TokenKind::Constant},        {"variable.builtin", TokenKind::Constant},
    {"property", TokenKind::Property},       {"attribute", TokenKind::Property},
    {"label", TokenKind::Property},          {"operator", TokenKind::Operator},
    {"punctuation", TokenKind::Punctuation}, {"delimiter", TokenKind::Punctuation}};

constexpr std::size_t kBuiltinCount = std::size(kBuiltins);

std::string toLowerTrimmedAscii(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    std::string out(s.size(), '\0');
    std::transform(s.begin(), s.end(), out.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return out;
}

int findBuiltinIndex(std::string_view id) {
    for (std::size_t i = 0; i < kBuiltinCount; ++i) {
        if (kBuiltins[i].id == id)
            return static_cast<int>(i);
    }
    return -1;
}

TokenKind mapCaptureName(std::string_view name) {
    for (const auto &r : kCaptureMap) {
        if (name == r.prefix || (name.size() > r.prefix.size() && name.starts_with(r.prefix) &&
                                 name[r.prefix.size()] == '.')) {
            return r.kind;
        }
    }
    return TokenKind::Plain;
}

struct Predicate {
    uint32_t captureId = 0;
    bool negate = false;
    std::vector<std::string> values;
    std::optional<std::regex> regex;
};

struct PatternMeta {
    uint16_t specificity = 1;
    std::vector<Predicate> predicates;
};

struct CompiledQuery {
    QueryPtr query{nullptr, &ts_query_delete};
    std::vector<TokenKind> captureKinds;
    std::vector<PatternMeta> patterns;
};

uint16_t maxParenDepth(std::string_view src) {
    uint16_t depth = 0, best = 1;
    bool inStr = false, esc = false, inComment = false;
    for (char ch : src) {
        if (inComment)
            inComment = (ch != '\n');
        else if (inStr) {
            esc = (!esc && ch == '\\');
            if (!esc && ch == '"')
                inStr = false;
        } else if (ch == ';')
            inComment = true;
        else if (ch == '"')
            inStr = true;
        else if (ch == '(')
            best = std::max(best, ++depth);
        else if (ch == ')' && depth > 0)
            --depth;
    }
    return best;
}

std::string_view queryString(const TSQuery *query, uint32_t id) {
    uint32_t len = 0;
    const char *p = ts_query_string_value_for_id(query, id, &len);
    return p ? std::string_view(p, len) : std::string_view{};
}

std::vector<Predicate> parsePredicates(const TSQuery *query, uint32_t patternIdx) {
    std::vector<Predicate> out;
    uint32_t n = 0;
    const TSQueryPredicateStep *steps = ts_query_predicates_for_pattern(query, patternIdx, &n);
    for (uint32_t i = 0; steps && i < n;) {
        const uint32_t beg = i;
        while (i < n && steps[i].type != TSQueryPredicateStepTypeDone)
            ++i;
        const uint32_t end = i;
        if (i < n)
            ++i;
        if (end - beg < 3 || steps[beg].type != TSQueryPredicateStepTypeString)
            continue;

        const std::string_view op = queryString(query, steps[beg].value_id);
        const auto &a0 = steps[beg + 1];
        const auto &a1 = steps[beg + 2];
        const bool twoArgs = (end - beg == 3);
        const bool isEq = (op == "eq?" || op == "not-eq?");

        if ((isEq && twoArgs && a0.type != a1.type) ||
            (op == "any-of?" && a0.type == TSQueryPredicateStepTypeCapture)) {
            const auto &cap = (isEq && a0.type != TSQueryPredicateStepTypeCapture) ? a1 : a0;
            Predicate p{cap.value_id, op == "not-eq?"};
            for (uint32_t k = beg + 1; k < end; ++k) {
                if (steps[k].type == TSQueryPredicateStepTypeString)
                    p.values.emplace_back(queryString(query, steps[k].value_id));
            }
            if (!p.values.empty())
                out.push_back(std::move(p));
        } else if ((op == "match?" || op == "not-match?") && twoArgs &&
                   a0.type == TSQueryPredicateStepTypeCapture &&
                   a1.type == TSQueryPredicateStepTypeString) {
            const std::string_view pat = queryString(query, a1.value_id);
            try {
                Predicate p{a0.value_id, op == "not-match?"};
                p.regex.emplace(pat.data(), pat.size(), std::regex::ECMAScript);
                out.push_back(std::move(p));
            } catch (const std::regex_error &) {
            }
        }
    }
    return out;
}

std::unique_ptr<CompiledQuery> compileLanguageQuery(std::size_t idx) {
    const auto &spec = kBuiltins[idx];
    const std::string_view src = queries::highlightQueryFor(spec.id);
    if (src.empty())
        return nullptr;

    uint32_t errOffset = 0;
    TSQueryError errType = TSQueryErrorNone;
    QueryPtr raw(ts_query_new(spec.factory(), src.data(), static_cast<uint32_t>(src.size()),
                              &errOffset, &errType),
                 &ts_query_delete);
    if (!raw || errType != TSQueryErrorNone)
        return nullptr;

    auto compiled = std::make_unique<CompiledQuery>();
    const uint32_t capCount = ts_query_capture_count(raw.get());
    compiled->captureKinds.resize(capCount, TokenKind::Plain);
    for (uint32_t c = 0; c < capCount; ++c) {
        uint32_t len = 0;
        if (const char *name = ts_query_capture_name_for_id(raw.get(), c, &len)) {
            compiled->captureKinds[c] = mapCaptureName(std::string_view(name, len));
        }
    }

    const uint32_t patCount = ts_query_pattern_count(raw.get());
    compiled->patterns.resize(patCount);
    for (uint32_t p = 0; p < patCount; ++p) {
        const uint32_t sb = ts_query_start_byte_for_pattern(raw.get(), p);
        const uint32_t eb = ts_query_end_byte_for_pattern(raw.get(), p);
        const std::string_view slice =
            (sb <= eb && eb <= src.size()) ? src.substr(sb, eb - sb) : std::string_view{};
        compiled->patterns[p].predicates = parsePredicates(raw.get(), p);
        compiled->patterns[p].specificity =
            static_cast<uint16_t>(maxParenDepth(slice) + compiled->patterns[p].predicates.size());
    }
    compiled->query = std::move(raw);
    return compiled;
}

const CompiledQuery *cachedQueryFor(std::string_view canonicalId) {
    const int idx = findBuiltinIndex(canonicalId);
    if (idx < 0)
        return nullptr;
    static std::array<std::once_flag, kBuiltinCount> s_once;
    static std::array<std::unique_ptr<CompiledQuery>, kBuiltinCount> s_cache;
    const auto uIdx = static_cast<std::size_t>(idx);
    std::call_once(s_once[uIdx], [uIdx]() { s_cache[uIdx] = compileLanguageQuery(uIdx); });
    return s_cache[uIdx].get();
}

bool evaluatePredicates(const TSQueryMatch &match, const std::vector<Predicate> &predicates,
                        std::string_view source) {
    for (const Predicate &p : predicates) {
        std::optional<std::string_view> lhs;
        for (uint16_t i = 0; i < match.capture_count; ++i) {
            if (match.captures[i].index != p.captureId)
                continue;
            const uint32_t sb = ts_node_start_byte(match.captures[i].node);
            const uint32_t eb = ts_node_end_byte(match.captures[i].node);
            if (sb <= eb && eb <= source.size())
                lhs = source.substr(sb, eb - sb);
            break;
        }
        if (!lhs)
            return false;
        const bool matched =
            p.regex ? std::regex_search(lhs->data(), lhs->data() + lhs->size(), *p.regex)
                    : (std::find(p.values.begin(), p.values.end(), *lhs) != p.values.end());
        if (matched == p.negate)
            return false;
    }
    return true;
}

struct RawCapture {
    std::size_t startCol = 0;
    std::size_t endCol = 0;
    TokenKind kind = TokenKind::Plain;
    uint16_t specificity = 1;
    uint32_t patternIndex = 0;
};

} // namespace

TreeSitterHighlighter::TreeSitterHighlighter()
    : m_parser(ts_parser_new()), m_queryCursor(ts_query_cursor_new()) {}

TreeSitterHighlighter::~TreeSitterHighlighter() {
    if (m_queryCursor)
        ts_query_cursor_delete(m_queryCursor);
    if (m_tree)
        ts_tree_delete(m_tree);
    if (m_parser)
        ts_parser_delete(m_parser);
}

TreeSitterHighlighter::TreeSitterHighlighter(TreeSitterHighlighter &&other) noexcept
    : m_parser(std::exchange(other.m_parser, nullptr)),
      m_tree(std::exchange(other.m_tree, nullptr)),
      m_queryCursor(std::exchange(other.m_queryCursor, nullptr)),
      m_languageId(std::move(other.m_languageId)), m_source(std::move(other.m_source)) {}

TreeSitterHighlighter &TreeSitterHighlighter::operator=(TreeSitterHighlighter &&other) noexcept {
    if (this != &other) {
        TreeSitterHighlighter moved(std::move(other));
        std::swap(m_parser, moved.m_parser);
        std::swap(m_tree, moved.m_tree);
        std::swap(m_queryCursor, moved.m_queryCursor);
        std::swap(m_languageId, moved.m_languageId);
        std::swap(m_source, moved.m_source);
    }
    return *this;
}

std::string TreeSitterHighlighter::normalizeLanguage(std::string_view language) {
    const std::string l = toLowerTrimmedAscii(language);
    if (l.empty() || l == "patch")
        return l.empty() ? l : "diff";
    const std::string padded = " " + l + " ";
    for (const auto &spec : kBuiltins) {
        if (l == spec.id || spec.aliases.find(padded) != std::string_view::npos)
            return std::string(spec.id);
    }
    return l;
}

std::string TreeSitterHighlighter::detectLanguageFromPath(const std::filesystem::path &filePath) {
    const std::string filename = toLowerTrimmedAscii(filePath.filename().string());
    if (filename == "cmakelists.txt")
        return "text";
    if (filename == ".bashrc" || filename == ".zshrc" || filename == "dockerfile")
        return "bash";
    std::string ext = filePath.extension().string();
    if (!ext.empty() && ext.front() == '.')
        ext.erase(ext.begin());
    return normalizeLanguage(ext);
}

std::vector<std::string> TreeSitterHighlighter::builtinLanguages() {
    std::vector<std::string> out;
    out.reserve(kBuiltinCount);
    for (const auto &spec : kBuiltins)
        out.emplace_back(spec.id);
    return out;
}

bool TreeSitterHighlighter::hasLanguage(std::string_view language) {
    return findBuiltinIndex(normalizeLanguage(language)) >= 0;
}

bool TreeSitterHighlighter::hasCompiledQuery(std::string_view language) {
    return cachedQueryFor(normalizeLanguage(language)) != nullptr;
}

bool TreeSitterHighlighter::parse(std::string_view langId, std::string_view utf8Source) {
    clear();
    const std::string norm = normalizeLanguage(langId);
    const int idx = findBuiltinIndex(norm);
    if (!m_parser || idx < 0 ||
        !ts_parser_set_language(m_parser, kBuiltins[static_cast<std::size_t>(idx)].factory())) {
        return false;
    }
    m_tree = ts_parser_parse_string(m_parser, nullptr, utf8Source.data(),
                                    static_cast<uint32_t>(utf8Source.size()));
    if (!m_tree)
        return false;
    m_languageId = norm;
    m_source.assign(utf8Source.data(), utf8Source.size());
    return true;
}

bool TreeSitterHighlighter::applyEdit(const TextEdit &edit, std::string_view updatedUtf8Source) {
    if (!m_parser || !m_tree)
        return false;
    TSInputEdit tsEdit{edit.startByte,
                       edit.oldEndByte,
                       edit.newEndByte,
                       TSPoint{edit.startRow, edit.startCol},
                       TSPoint{edit.oldEndRow, edit.oldEndCol},
                       TSPoint{edit.newEndRow, edit.newEndCol}};
    ts_tree_edit(m_tree, &tsEdit);
    TSTree *newTree = ts_parser_parse_string(m_parser, m_tree, updatedUtf8Source.data(),
                                             static_cast<uint32_t>(updatedUtf8Source.size()));
    if (!newTree)
        return false;
    ts_tree_delete(m_tree);
    m_tree = newTree;
    m_source.assign(updatedUtf8Source.data(), updatedUtf8Source.size());
    return true;
}

void TreeSitterHighlighter::clear() {
    if (m_tree) {
        ts_tree_delete(m_tree);
        m_tree = nullptr;
    }
    m_languageId.clear();
    m_source.clear();
}

std::vector<HighlightSpan> TreeSitterHighlighter::highlightLine(std::size_t lineIndex,
                                                                std::size_t lineByteLength) const {
    std::vector<HighlightSpan> result;
    const CompiledQuery *compiled =
        (m_tree && m_queryCursor && lineByteLength > 0) ? cachedQueryFor(m_languageId) : nullptr;
    if (!compiled || !compiled->query)
        return result;

    const auto row = static_cast<uint32_t>(lineIndex);
    ts_query_cursor_set_point_range(m_queryCursor, TSPoint{row, 0},
                                    TSPoint{row, std::numeric_limits<uint32_t>::max()});
    ts_query_cursor_exec(m_queryCursor, compiled->query.get(), ts_tree_root_node(m_tree));

    std::vector<RawCapture> captures;
    TSQueryMatch match{};
    uint32_t capIdx = 0;
    while (ts_query_cursor_next_capture(m_queryCursor, &match, &capIdx)) {
        const TSQueryCapture &cap = match.captures[capIdx];
        const TokenKind kind = compiled->captureKinds[cap.index];
        const PatternMeta &meta = compiled->patterns[match.pattern_index];
        if (kind == TokenKind::Plain ||
            (!meta.predicates.empty() && !evaluatePredicates(match, meta.predicates, m_source))) {
            continue;
        }
        const TSPoint start = ts_node_start_point(cap.node);
        const TSPoint end = ts_node_end_point(cap.node);
        if (end.row < row || start.row > row)
            continue;

        const std::size_t startCol = (start.row == row) ? start.column : 0;
        const std::size_t endCol =
            std::min((end.row == row) ? std::size_t(end.column) : lineByteLength, lineByteLength);
        if (endCol > startCol) {
            captures.push_back(
                RawCapture{startCol, endCol, kind, meta.specificity, match.pattern_index});
        }
    }
    if (captures.empty())
        return result;

    std::vector<std::size_t> coords;
    coords.reserve(captures.size() * 2);
    for (const RawCapture &c : captures) {
        coords.push_back(c.startCol);
        coords.push_back(c.endCol);
    }
    std::sort(coords.begin(), coords.end());
    coords.erase(std::unique(coords.begin(), coords.end()), coords.end());

    // Paint enclosing/less-specific captures first so inner and specific captures win; comments
    // last.
    std::sort(captures.begin(), captures.end(), [](const RawCapture &a, const RawCapture &b) {
        if ((a.kind == TokenKind::Comment) != (b.kind == TokenKind::Comment)) {
            return a.kind != TokenKind::Comment;
        }
        const std::size_t lenA = a.endCol - a.startCol, lenB = b.endCol - b.startCol;
        if (lenA != lenB)
            return lenA > lenB;
        if (a.specificity != b.specificity)
            return a.specificity < b.specificity;
        return a.patternIndex < b.patternIndex;
    });

    std::vector<TokenKind> segKind(coords.size() - 1, TokenKind::Plain);
    for (const RawCapture &c : captures) {
        const auto lo = std::lower_bound(coords.begin(), coords.end(), c.startCol) - coords.begin();
        const auto hi = std::lower_bound(coords.begin(), coords.end(), c.endCol) - coords.begin();
        std::fill(segKind.begin() + lo, segKind.begin() + hi, c.kind);
    }

    result.reserve(segKind.size());
    for (std::size_t s = 0; s < segKind.size(); ++s) {
        if (segKind[s] == TokenKind::Plain)
            continue;
        if (!result.empty() && result.back().kind == segKind[s] &&
            result.back().endCol == coords[s]) {
            result.back().endCol = coords[s + 1];
        } else {
            result.push_back(HighlightSpan{coords[s], coords[s + 1], segKind[s]});
        }
    }
    return result;
}

} // namespace castor::text
