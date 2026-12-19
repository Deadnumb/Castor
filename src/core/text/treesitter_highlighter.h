#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

struct TSParser;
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
 * Zero-Qt incremental AST syntax highlighter powered by tree-sitter.
 * Embeds built-in grammars for mainstream languages and supports loading
 * external tree_sitter_<lang>() grammar DLLs at runtime.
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

    /** Returns true if a built-in or dynamically loaded grammar is registered for lang. */
    static bool hasLanguage(std::string_view language);

    /**
     * Loads a dynamic grammar plugin DLL exporting `const TSLanguage *tree_sitter_<lang>()`.
     * The module handle remains pinned for the process lifetime so active trees stay valid.
     */
    static bool loadGrammarPlugin(const std::string &langName,
                                  const std::filesystem::path &dllPath,
                                  std::string *errorOut = nullptr);

    /** Scans dir for grammar DLLs (`tree-sitter-<lang>.dll`, `tree_sitter_<lang>.dll`, or `<lang>.dll`). */
    static std::size_t registerPluginDirectory(const std::filesystem::path &dir);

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
    std::string m_languageId;
};

} // namespace castor::text
