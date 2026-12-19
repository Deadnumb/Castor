#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

struct TSParser;
struct TSQueryCursor;
struct TSTree;

namespace castor::text {

enum class TokenKind : std::uint8_t {
    Plain,
    Keyword,
    Type,
    String,
    Number,
    Comment,
    Function,
    Operator,
    Property,
    Constant,
    Punctuation,
};

struct HighlightSpan {
    std::size_t startCol = 0;
    std::size_t endCol = 0;
    TokenKind kind = TokenKind::Plain;
};

struct TextEdit {
    std::uint32_t startByte = 0;
    std::uint32_t oldEndByte = 0;
    std::uint32_t newEndByte = 0;
    std::uint32_t startRow = 0;
    std::uint32_t startCol = 0;
    std::uint32_t oldEndRow = 0;
    std::uint32_t oldEndCol = 0;
    std::uint32_t newEndRow = 0;
    std::uint32_t newEndCol = 0;
};

/**
 * Incremental AST syntax highlighter powered by tree-sitter
 * with statically linked grammars for built-in languages.
 */
class TreeSitterHighlighter {
  public:
    static constexpr std::size_t kLineEnd = std::numeric_limits<std::size_t>::max();

    TreeSitterHighlighter();
    ~TreeSitterHighlighter();

    TreeSitterHighlighter(const TreeSitterHighlighter &) = delete;
    TreeSitterHighlighter &operator=(const TreeSitterHighlighter &) = delete;
    TreeSitterHighlighter(TreeSitterHighlighter &&other) noexcept;
    TreeSitterHighlighter &operator=(TreeSitterHighlighter &&other) noexcept;

    /** Normalizes a language tag or file extension alias into a canonical language ID. */
    static std::string normalizeLanguage(std::string_view language);

    /** Detects a canonical language ID from a file path or filename. */
    static std::string detectLanguageFromPath(const std::filesystem::path &filePath);

    /** Returns the canonical IDs of all statically linked built-in grammars. */
    static std::vector<std::string> builtinLanguages();

    /** Returns true if a built-in grammar is registered for language. */
    static bool hasLanguage(std::string_view language);

    /** Returns true if language has a compiled native TSQuery with zero syntax errors. */
    static bool hasCompiledQuery(std::string_view language);

    /** Parses a full UTF-8 source buffer using the requested language grammar. */
    bool parse(std::string_view langId, std::string_view utf8Source);

    /** Applies an incremental edit to the current AST and re-parses updatedUtf8Source. */
    bool applyEdit(const TextEdit &edit, std::string_view updatedUtf8Source);

    /** Releases the current syntax tree and clears the active language. */
    void clear();

    bool hasTree() const { return m_tree != nullptr; }
    const std::string &languageId() const { return m_languageId; }

    /**
     * Returns sorted, non-overlapping semantic spans for lineIndex in UTF-8 byte columns.
     * Pass lineByteLength to clamp tokens that extend onto subsequent lines (e.g. block comments).
     */
    std::vector<HighlightSpan> highlightLine(std::size_t lineIndex,
                                             std::size_t lineByteLength = kLineEnd) const;

  private:
    TSParser *m_parser = nullptr;
    TSTree *m_tree = nullptr;
    mutable TSQueryCursor *m_queryCursor = nullptr;
    std::string m_languageId;
    std::string m_source;
};

} // namespace castor::text
