#include "core/text/treesitter_highlighter.h"

#include <tree_sitter/api.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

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

using LanguageFactory = const TSLanguage *(*)();

std::string toLowerAscii(std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

std::string trimAscii(std::string_view input)
{
    std::size_t start = 0;
    while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start]))) {
        ++start;
    }
    std::size_t end = input.size();
    while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1]))) {
        --end;
    }
    return std::string(input.substr(start, end - start));
}

struct PluginRegistry {
    std::mutex mutex;
    std::unordered_map<std::string, const TSLanguage *> languages;
#ifdef _WIN32
    std::vector<HMODULE> modules;
#endif
};

PluginRegistry &pluginRegistry()
{
    static PluginRegistry reg;
    return reg;
}

const TSLanguage *lookupBuiltinLanguage(std::string_view id)
{
    if (id == "c") return tree_sitter_c();
    if (id == "cpp") return tree_sitter_cpp();
    if (id == "python") return tree_sitter_python();
    if (id == "javascript") return tree_sitter_javascript();
    if (id == "typescript") return tree_sitter_typescript();
    if (id == "tsx") return tree_sitter_tsx();
    if (id == "rust") return tree_sitter_rust();
    if (id == "go") return tree_sitter_go();
    if (id == "json") return tree_sitter_json();
    if (id == "bash") return tree_sitter_bash();
    if (id == "yaml") return tree_sitter_yaml();
    if (id == "css") return tree_sitter_css();
    if (id == "toml") return tree_sitter_toml();
    return nullptr;
}

const TSLanguage *resolveLanguage(std::string_view rawId)
{
    const std::string id = TreeSitterHighlighter::normalizeLanguage(rawId);
    if (id.empty()) {
        return nullptr;
    }
    if (const TSLanguage *builtin = lookupBuiltinLanguage(id)) {
        return builtin;
    }
    auto &reg = pluginRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    const auto it = reg.languages.find(id);
    return (it != reg.languages.end()) ? it->second : nullptr;
}

bool isAtomicStringNode(std::string_view type)
{
    return type == "string_literal" ||
           type == "raw_string_literal" ||
           type == "system_lib_string" ||
           type == "char_literal" ||
           type == "character_literal" ||
           type == "interpreted_string_literal" ||
           type == "rune_literal" ||
           type == "string_content" ||
           type == "string_fragment" ||
           type == "escape_sequence" ||
           type == "single_quote_scalar" ||
           type == "double_quote_scalar" ||
           type == "block_scalar" ||
           type == "quoted_scalar" ||
           type == "raw_string" ||
           type == "regex" ||
           type == "regex_pattern" ||
           type == "string_value";
}

bool isCommentNode(std::string_view type)
{
    return type == "comment" ||
           type == "line_comment" ||
           type == "block_comment";
}

bool isNumberNode(std::string_view type)
{
    return type == "number_literal" ||
           type == "number" ||
           type == "integer" ||
           type == "integer_literal" ||
           type == "int_literal" ||
           type == "float" ||
           type == "float_literal" ||
           type == "imaginary_literal" ||
           type == "decimal_integer_literal" ||
           type == "hex_integer_literal" ||
           type == "binary_integer_literal" ||
           type == "octal_integer_literal" ||
           type == "integer_value" ||
           type == "float_value" ||
           type == "integer_scalar" ||
           type == "float_scalar" ||
           type == "color_value";
}

bool isConstantNode(std::string_view type)
{
    return type == "true" ||
           type == "false" ||
           type == "null" ||
           type == "nullptr" ||
           type == "none" ||
           type == "nil" ||
           type == "undefined" ||
           type == "boolean" ||
           type == "boolean_scalar" ||
           type == "null_scalar" ||
           type == "self" ||
           type == "super" ||
           type == "this";
}

bool isTypeNode(std::string_view type)
{
    return type == "type_identifier" ||
           type == "primitive_type" ||
           type == "sized_type_specifier" ||
           type == "builtin_type" ||
           type == "predefined_type" ||
           type == "type_name" ||
           type == "namespace_identifier" ||
           type == "class_name" ||
           type == "tag_name";
}

bool isPropertyNode(std::string_view type)
{
    return type == "field_identifier" ||
           type == "property_identifier" ||
           type == "property_name" ||
           type == "shorthand_property_identifier" ||
           type == "shorthand_property_identifier_pattern" ||
           type == "bare_key" ||
           type == "quoted_key" ||
           type == "attribute_name";
}

bool isKeywordToken(std::string_view tok)
{
    static const std::unordered_set<std::string_view> kKeywords = {
        "alignas", "alignof", "and", "as", "assert", "async", "auto", "await",
        "bool", "break", "case", "catch", "chan", "char", "class", "const",
        "constexpr", "consteval", "constinit", "continue", "crate", "def",
        "default", "defer", "del", "delete", "do", "double", "dyn", "elif",
        "else", "enum", "explicit", "export", "extern", "fallthrough", "finally",
        "float", "fn", "for", "friend", "from", "func", "global", "go", "goto",
        "if", "impl", "import", "in", "inline", "int", "interface", "is",
        "lambda", "let", "long", "loop", "map", "match", "mod", "move", "mut",
        "namespace", "new", "noexcept", "nonlocal", "not", "operator", "or",
        "override", "package", "pass", "private", "protected", "pub", "public",
        "raise", "range", "ref", "register", "return", "select", "short",
        "signed", "sizeof", "static", "static_assert", "static_cast",
        "dynamic_cast", "reinterpret_cast", "const_cast", "struct", "switch",
        "template", "then", "fi", "done", "esac", "function", "local", "throw",
        "trait", "try", "type", "typedef", "typename", "typeof", "union",
        "unsafe", "unsigned", "until", "use", "using", "var", "virtual", "void",
        "volatile", "where", "while", "with", "yield", "readonly", "declare",
        "implements", "extends", "abstract", "satisfies", "keyof", "infer",
        "concept", "requires", "co_await", "co_return", "co_yield",
        "#include", "#define", "#if", "#ifdef", "#ifndef", "#elif", "#else",
        "#endif", "#pragma", "#undef",
    };
    return kKeywords.contains(tok);
}

bool isOperatorToken(std::string_view tok)
{
    static const std::unordered_set<std::string_view> kOps = {
        "=", "==", "===", "!=", "!==", "<", "<=", ">", ">=",
        "+", "-", "*", "/", "%", "**", "++", "--",
        "&&", "||", "!", "&", "|", "^", "~", "<<", ">>", ">>>",
        "->", "=>", "::", ":=", "+=", "-=", "*=", "/=", "%=",
        "&=", "|=", "^=", "<<=", ">>=", "??", "?.", "?", ":",
        "..", "..=", "<-", "!", "!!",
    };
    return kOps.contains(tok);
}

bool isPunctuationToken(std::string_view tok)
{
    static const std::unordered_set<std::string_view> kPunct = {
        "(", ")", "[", "]", "{", "}", ",", ";", ".", "...",
    };
    return kPunct.contains(tok);
}

bool nodeHasFieldChild(TSNode parent, TSNode target, const char *expectedField)
{
    if (ts_node_is_null(parent)) {
        return false;
    }
    const uint32_t count = ts_node_child_count(parent);
    for (uint32_t i = 0; i < count; ++i) {
        TSNode child = ts_node_child(parent, i);
        if (ts_node_eq(child, target)) {
            const char *field = ts_node_field_name_for_child(parent, i);
            return field && std::strcmp(field, expectedField) == 0;
        }
    }
    return false;
}

bool isKeyStringNode(TSNode node)
{
    TSNode parent = ts_node_parent(node);
    if (ts_node_is_null(parent)) {
        return false;
    }
    const std::string_view pType = ts_node_type(parent);
    if (pType == "pair" || pType == "block_mapping_pair" || pType == "flow_pair") {
        return nodeHasFieldChild(parent, node, "key");
    }
    if (pType == "property_name") {
        return true;
    }
    return false;
}

bool isFunctionIdentifier(TSNode node)
{
    TSNode parent = ts_node_parent(node);
    if (ts_node_is_null(parent)) {
        return false;
    }
    const std::string_view pType = ts_node_type(parent);
    if (pType == "function_definition" ||
        pType == "function_declaration" ||
        pType == "method_declaration" ||
        pType == "method_definition" ||
        pType == "function_item" ||
        pType == "function_signature_item") {
        return nodeHasFieldChild(parent, node, "name");
    }
    if (pType == "function_declarator") {
        return nodeHasFieldChild(parent, node, "declarator");
    }
    if (pType == "call_expression" || pType == "call") {
        return nodeHasFieldChild(parent, node, "function");
    }
    if (pType == "macro_invocation") {
        return nodeHasFieldChild(parent, node, "macro");
    }
    if (pType == "attribute" || pType == "field_expression" || pType == "member_expression" || pType == "selector_expression") {
        TSNode grand = ts_node_parent(parent);
        if (!ts_node_is_null(grand)) {
            const std::string_view gType = ts_node_type(grand);
            if ((gType == "call_expression" || gType == "call") &&
                nodeHasFieldChild(grand, parent, "function")) {
                if (nodeHasFieldChild(parent, node, "attribute") ||
                    nodeHasFieldChild(parent, node, "field") ||
                    nodeHasFieldChild(parent, node, "property")) {
                    return true;
                }
            }
        }
    }
    if (pType == "qualified_identifier") {
        TSNode grand = ts_node_parent(parent);
        if (!ts_node_is_null(grand)) {
            const std::string_view gType = ts_node_type(grand);
            if (gType == "function_declarator" && nodeHasFieldChild(parent, node, "name")) {
                return true;
            }
            if (gType == "call_expression" && nodeHasFieldChild(parent, node, "name")) {
                return true;
            }
        }
    }
    if (pType == "decorator" || pType == "preproc_call_directive") {
        return true;
    }
    if (pType == "command_name" || pType == "word") {
        if (pType == "command_name") {
            return true;
        }
        TSNode grand = ts_node_parent(parent);
        if (!ts_node_is_null(grand) && std::string_view(ts_node_type(grand)) == "command_name") {
            return true;
        }
    }
    return false;
}

bool isTypeContextIdentifier(TSNode node)
{
    TSNode parent = ts_node_parent(node);
    if (ts_node_is_null(parent)) {
        return false;
    }
    const std::string_view pType = ts_node_type(parent);
    if (pType == "class_definition" ||
        pType == "class_declaration" ||
        pType == "struct_specifier" ||
        pType == "struct_item" ||
        pType == "enum_specifier" ||
        pType == "enum_item" ||
        pType == "trait_item" ||
        pType == "interface_declaration" ||
        pType == "type_alias_declaration" ||
        pType == "type_spec" ||
        pType == "type_item") {
        return nodeHasFieldChild(parent, node, "name");
    }
    if (pType == "type_annotation" || pType == "type_identifier") {
        return true;
    }
    return false;
}

bool nodeHasInterpolationChild(TSNode node)
{
    const uint32_t count = ts_node_child_count(node);
    for (uint32_t i = 0; i < count; ++i) {
        const std::string_view cType = ts_node_type(ts_node_child(node, i));
        if (cType == "interpolation" ||
            cType == "template_substitution" ||
            cType == "simple_expansion" ||
            cType == "expansion" ||
            cType == "command_substitution") {
            return true;
        }
    }
    return false;
}

TokenKind classifyLeaf(TSNode node, bool isNamed)
{
    const std::string_view type = ts_node_type(node);
    if (type.empty()) {
        return TokenKind::Plain;
    }

    if (isCommentNode(type)) {
        return TokenKind::Comment;
    }
    if (isAtomicStringNode(type) || type == "string" || type == "template_string") {
        return isKeyStringNode(node) ? TokenKind::Property : TokenKind::String;
    }
    if (isNumberNode(type)) {
        return TokenKind::Number;
    }
    if (isConstantNode(type)) {
        return TokenKind::Constant;
    }

    if (!isNamed) {
        if (type == "\"" || type == "'" || type == "`" || type == "\"\"\"" || type == "'''") {
            TSNode parent = ts_node_parent(node);
            if (!ts_node_is_null(parent) && isKeyStringNode(parent)) {
                return TokenKind::Property;
            }
            return TokenKind::String;
        }
        if (isKeywordToken(type)) {
            return TokenKind::Keyword;
        }
        if (isOperatorToken(type)) {
            return TokenKind::Operator;
        }
        if (isPunctuationToken(type)) {
            return TokenKind::Punctuation;
        }
        return TokenKind::Plain;
    }

    if (isTypeNode(type)) {
        return TokenKind::Type;
    }
    if (type == "preproc_directive") {
        return TokenKind::Keyword;
    }
    if (type == "variable_name" || type == "special_variable_name") {
        return TokenKind::Property;
    }
    if (isFunctionIdentifier(node)) {
        return TokenKind::Function;
    }
    if (isPropertyNode(type)) {
        return TokenKind::Property;
    }
    if (type == "identifier" || type == "type_identifier") {
        if (isTypeContextIdentifier(node)) {
            return TokenKind::Type;
        }
        TSNode parent = ts_node_parent(node);
        if (!ts_node_is_null(parent) && std::string_view(ts_node_type(parent)) == "pair" &&
            nodeHasFieldChild(parent, node, "key")) {
            return TokenKind::Property;
        }
    }
    if (type == "at_keyword" || type == "important") {
        return TokenKind::Keyword;
    }
    if (type == "plain_scalar" || type == "string_scalar") {
        TSNode parent = ts_node_parent(node);
        if (!ts_node_is_null(parent) && isKeyStringNode(parent)) {
            return TokenKind::Property;
        }
        return TokenKind::String;
    }
    if (type == "class_name" || type == "id_name") {
        return TokenKind::Type;
    }

    return TokenKind::Plain;
}

bool shouldStopDescending(TSNode node, TokenKind &atomicKind)
{
    const std::string_view type = ts_node_type(node);
    if (isCommentNode(type)) {
        atomicKind = TokenKind::Comment;
        return true;
    }
    if (isNumberNode(type)) {
        atomicKind = TokenKind::Number;
        return true;
    }
    if (type == "predefined_type" || type == "primitive_type") {
        atomicKind = TokenKind::Type;
        return true;
    }
    if (isAtomicStringNode(type)) {
        atomicKind = isKeyStringNode(node) ? TokenKind::Property : TokenKind::String;
        return true;
    }
    if ((type == "string" || type == "template_string") && !nodeHasInterpolationChild(node)) {
        atomicKind = isKeyStringNode(node) ? TokenKind::Property : TokenKind::String;
        return true;
    }
    return false;
}

void collectLineSpans(TSTreeCursor *cursor,
                      std::size_t lineIndex,
                      std::size_t lineByteLength,
                      std::vector<HighlightSpan> &out)
{
    while (true) {
        const TSNode node = ts_tree_cursor_current_node(cursor);
        const TSPoint start = ts_node_start_point(node);
        if (start.row > lineIndex) {
            return;
        }
        const TSPoint end = ts_node_end_point(node);

        if (end.row >= lineIndex) {
            TokenKind atomicKind = TokenKind::Plain;
            const bool stopHere = shouldStopDescending(node, atomicKind);
            if (stopHere || ts_node_child_count(node) == 0) {
                const TokenKind kind = stopHere ? atomicKind : classifyLeaf(node, ts_node_is_named(node));
                if (kind != TokenKind::Plain) {
                    const std::size_t startCol = (start.row == lineIndex) ? start.column : 0;
                    const std::size_t endCol = (end.row == lineIndex) ? end.column : lineByteLength;
                    if (endCol > startCol) {
                        out.push_back(HighlightSpan{startCol, endCol, kind});
                    }
                }
            } else if (ts_tree_cursor_goto_first_child_for_point(
                           cursor, TSPoint{static_cast<uint32_t>(lineIndex), 0}) >= 0) {
                collectLineSpans(cursor, lineIndex, lineByteLength, out);
                ts_tree_cursor_goto_parent(cursor);
            }
        }

        if (!ts_tree_cursor_goto_next_sibling(cursor)) {
            break;
        }
    }
}

std::string deriveLangFromPluginFilename(const std::filesystem::path &path)
{
    std::string stem = toLowerAscii(path.stem().string());
    if (stem.starts_with("libtree-sitter-")) {
        stem.erase(0, std::strlen("libtree-sitter-"));
    } else if (stem.starts_with("tree-sitter-")) {
        stem.erase(0, std::strlen("tree-sitter-"));
    } else if (stem.starts_with("tree_sitter_")) {
        stem.erase(0, std::strlen("tree_sitter_"));
    }
    return stem;
}

} // namespace

TreeSitterHighlighter::TreeSitterHighlighter()
    : m_parser(ts_parser_new())
{
}

TreeSitterHighlighter::~TreeSitterHighlighter()
{
    if (m_tree) {
        ts_tree_delete(m_tree);
        m_tree = nullptr;
    }
    if (m_parser) {
        ts_parser_delete(m_parser);
        m_parser = nullptr;
    }
}

TreeSitterHighlighter::TreeSitterHighlighter(TreeSitterHighlighter &&other) noexcept
    : m_parser(std::exchange(other.m_parser, nullptr))
    , m_tree(std::exchange(other.m_tree, nullptr))
    , m_languageId(std::move(other.m_languageId))
{
}

TreeSitterHighlighter &TreeSitterHighlighter::operator=(TreeSitterHighlighter &&other) noexcept
{
    if (this != &other) {
        if (m_tree) ts_tree_delete(m_tree);
        if (m_parser) ts_parser_delete(m_parser);
        m_parser = std::exchange(other.m_parser, nullptr);
        m_tree = std::exchange(other.m_tree, nullptr);
        m_languageId = std::move(other.m_languageId);
    }
    return *this;
}

std::string TreeSitterHighlighter::normalizeLanguage(std::string_view language)
{
    const std::string l = toLowerAscii(trimAscii(language));
    if (l.empty()) return {};

    if (l == "c") return "c";
    if (l == "c++" || l == "cpp" || l == "cxx" || l == "cc" || l == "hpp" || l == "hh" || l == "hxx") {
        return "cpp";
    }
    if (l == "h") return "c";
    if (l == "py" || l == "python" || l == "pyw") return "python";
    if (l == "js" || l == "mjs" || l == "cjs" || l == "jsx" || l == "javascript") return "javascript";
    if (l == "ts" || l == "mts" || l == "cts" || l == "typescript") return "typescript";
    if (l == "tsx") return "tsx";
    if (l == "rs" || l == "rust") return "rust";
    if (l == "go" || l == "golang") return "go";
    if (l == "json" || l == "jsonc") return "json";
    if (l == "sh" || l == "bash" || l == "zsh" || l == "shell") return "bash";
    if (l == "yml" || l == "yaml") return "yaml";
    if (l == "css" || l == "scss" || l == "less") return "css";
    if (l == "toml") return "toml";
    if (l == "diff" || l == "patch") return "diff";
    return l;
}

std::string TreeSitterHighlighter::detectLanguageFromPath(const std::filesystem::path &filePath)
{
    const std::string filename = toLowerAscii(filePath.filename().string());
    if (filename == "cmakelists.txt") return "text";
    if (filename == ".bashrc" || filename == ".zshrc" || filename == "dockerfile") return "bash";

    std::string ext = filePath.extension().string();
    if (!ext.empty() && ext.front() == '.') {
        ext.erase(ext.begin());
    }
    return normalizeLanguage(ext);
}

std::vector<std::string> TreeSitterHighlighter::builtinLanguages()
{
    return {
        "c", "cpp", "python", "javascript", "typescript", "tsx",
        "rust", "go", "json", "bash", "yaml", "css", "toml",
    };
}

bool TreeSitterHighlighter::hasLanguage(std::string_view language)
{
    return resolveLanguage(language) != nullptr;
}

bool TreeSitterHighlighter::loadGrammarPlugin(const std::string &langName,
                                              const std::filesystem::path &dllPath,
                                              std::string *errorOut)
{
#ifdef _WIN32
    const std::string normId = normalizeLanguage(langName);
    if (normId.empty()) {
        if (errorOut) *errorOut = "Language name must not be empty";
        return false;
    }

    HMODULE mod = ::LoadLibraryW(dllPath.wstring().c_str());
    if (!mod) {
        if (errorOut) {
            *errorOut = "LoadLibraryW failed (err=" + std::to_string(::GetLastError()) + ")";
        }
        return false;
    }

    std::string symName = "tree_sitter_" + normId;
    std::replace(symName.begin(), symName.end(), '-', '_');
    auto *factory = reinterpret_cast<LanguageFactory>(::GetProcAddress(mod, symName.c_str()));
    if (!factory) {
        ::FreeLibrary(mod);
        if (errorOut) *errorOut = "Missing exported symbol: " + symName;
        return false;
    }

    const TSLanguage *tsLang = factory();
    if (!tsLang) {
        ::FreeLibrary(mod);
        if (errorOut) *errorOut = "Grammar factory returned null: " + symName;
        return false;
    }

    const uint32_t abi = ts_language_abi_version(tsLang);
    if (abi < TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION || abi > TREE_SITTER_LANGUAGE_VERSION) {
        ::FreeLibrary(mod);
        if (errorOut) {
            *errorOut = "Incompatible grammar ABI version " + std::to_string(abi);
        }
        return false;
    }

    auto &reg = pluginRegistry();
    std::lock_guard<std::mutex> lock(reg.mutex);
    reg.modules.push_back(mod);
    reg.languages[normId] = tsLang;
    return true;
#else
    (void)langName;
    (void)dllPath;
    if (errorOut) *errorOut = "Dynamic DLL plugin loading is only supported on Windows";
    return false;
#endif
}

std::size_t TreeSitterHighlighter::registerPluginDirectory(const std::filesystem::path &dir)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(dir, ec)) {
        return 0;
    }
    std::size_t loaded = 0;
    for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file(ec)) {
            continue;
        }
        if (toLowerAscii(entry.path().extension().string()) != ".dll") {
            continue;
        }
        const std::string langName = deriveLangFromPluginFilename(entry.path());
        if (!langName.empty() && loadGrammarPlugin(langName, entry.path(), nullptr)) {
            ++loaded;
        }
    }
    return loaded;
}

bool TreeSitterHighlighter::parse(std::string_view langId, std::string_view utf8Source)
{
    clear();
    if (!m_parser) {
        return false;
    }
    const std::string norm = normalizeLanguage(langId);
    const TSLanguage *tsLang = resolveLanguage(norm);
    if (!tsLang) {
        return false;
    }
    if (!ts_parser_set_language(m_parser, tsLang)) {
        return false;
    }
    m_tree = ts_parser_parse_string(
        m_parser,
        nullptr,
        utf8Source.data(),
        static_cast<uint32_t>(utf8Source.size()));
    if (!m_tree) {
        return false;
    }
    m_languageId = norm;
    return true;
}

bool TreeSitterHighlighter::applyEdit(const TextEdit &edit, std::string_view updatedUtf8Source)
{
    if (!m_parser || !m_tree) {
        return false;
    }
    TSInputEdit tsEdit{};
    tsEdit.start_byte = edit.startByte;
    tsEdit.old_end_byte = edit.oldEndByte;
    tsEdit.new_end_byte = edit.newEndByte;
    tsEdit.start_point = TSPoint{edit.startRow, edit.startCol};
    tsEdit.old_end_point = TSPoint{edit.oldEndRow, edit.oldEndCol};
    tsEdit.new_end_point = TSPoint{edit.newEndRow, edit.newEndCol};
    ts_tree_edit(m_tree, &tsEdit);

    TSTree *newTree = ts_parser_parse_string(
        m_parser,
        m_tree,
        updatedUtf8Source.data(),
        static_cast<uint32_t>(updatedUtf8Source.size()));
    if (!newTree) {
        return false;
    }
    ts_tree_delete(m_tree);
    m_tree = newTree;
    return true;
}

void TreeSitterHighlighter::clear()
{
    if (m_tree) {
        ts_tree_delete(m_tree);
        m_tree = nullptr;
    }
    m_languageId.clear();
}

std::vector<HighlightSpan> TreeSitterHighlighter::highlightLine(std::size_t lineIndex,
                                                                std::size_t lineByteLength) const
{
    std::vector<HighlightSpan> spans;
    if (!m_tree) {
        return spans;
    }
    TSTreeCursor cursor = ts_tree_cursor_new(ts_tree_root_node(m_tree));
    collectLineSpans(&cursor, lineIndex, lineByteLength, spans);
    ts_tree_cursor_delete(&cursor);

    if (spans.size() <= 1) {
        return spans;
    }

    std::sort(spans.begin(), spans.end(), [](const HighlightSpan &a, const HighlightSpan &b) {
        if (a.startCol != b.startCol) return a.startCol < b.startCol;
        return a.endCol < b.endCol;
    });

    // Drop duplicate or fully overlapped spans while keeping the earliest token.
    std::vector<HighlightSpan> merged;
    merged.reserve(spans.size());
    for (const HighlightSpan &span : spans) {
        if (span.endCol <= span.startCol) {
            continue;
        }
        if (merged.empty()) {
            merged.push_back(span);
        } else if (span.startCol >= merged.back().endCol) {
            if (span.startCol == merged.back().endCol && span.kind == merged.back().kind) {
                merged.back().endCol = span.endCol;
            } else {
                merged.push_back(span);
            }
        } else if (span.endCol > merged.back().endCol) {
            merged.push_back(HighlightSpan{merged.back().endCol, span.endCol, span.kind});
        }
    }
    return merged;
}

} // namespace castor::text
