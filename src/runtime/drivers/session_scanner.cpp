#include "runtime/drivers/session_scanner.h"

#include "core/json/json_value.h"
#include "platform/fs/platform_paths.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <system_error>
#include <utility>

namespace castor::runtime {
namespace {

using castor::json::JsonValue;

constexpr std::size_t kMaxTitleChars = 80;
constexpr std::size_t kMaxFilesWalked = 4096;
constexpr std::size_t kMaxParsedFiles = 1024;

struct CandidateFile {
    std::filesystem::path path;
    std::int64_t mtimeMs = 0;
    const char *provider = "codex";
};

std::filesystem::path homeDirectory()
{
    // USERPROFILE covers Windows sessions; HOME covers Unix-style shells and
    // MSYS environments. Empty result means no roots can be derived.
    std::string home = castor::platform::getEnvUtf8("USERPROFILE");
    if (home.empty()) home = castor::platform::getEnvUtf8("HOME");
    return home.empty() ? std::filesystem::path{} : castor::platform::utf8ToPath(home);
}

std::string normalizePathKey(const std::string &path)
{
    std::string key = path;
    std::replace(key.begin(), key.end(), '\\', '/');
    while (key.size() > 1 && key.back() == '/') key.pop_back();
    if (!castor::platform::isPathCaseSensitive()) {
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) {
            return static_cast<char>(std::tolower(c));
        });
    }
    return key;
}

std::string utf8SafeTruncate(const std::string &text, std::size_t maxBytes)
{
    if (text.size() <= maxBytes) return text;
    std::size_t cut = maxBytes;
    while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
    return text.substr(0, cut);
}

std::string sanitizeTitle(std::string_view text)
{
    std::string out;
    out.reserve(std::min<std::size_t>(text.size(), kMaxTitleChars * 4));
    bool lastWasSpace = true;
    for (char raw : text) {
        const unsigned char c = static_cast<unsigned char>(raw);
        if (c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == '\v') {
            if (!lastWasSpace) {
                out.push_back(' ');
                lastWasSpace = true;
            }
            continue;
        }
        if (c < 0x20 || c == 0x7F) continue;
        out.push_back(raw);
        lastWasSpace = false;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return utf8SafeTruncate(out, kMaxTitleChars);
}

std::int64_t fileMtimeMs(const std::filesystem::path &file)
{
    std::error_code ec;
    const auto tp = std::filesystem::last_write_time(file, ec);
    if (ec) return 0;
    const auto sysTime = std::chrono::clock_cast<std::chrono::system_clock>(tp);
    return std::chrono::duration_cast<std::chrono::milliseconds>(sysTime.time_since_epoch()).count();
}

std::vector<CandidateFile> collectCandidates(const std::filesystem::path &root, const char *provider)
{
    std::vector<CandidateFile> candidates;
    if (root.empty()) return candidates;
    std::error_code ec;
    if (!std::filesystem::is_directory(root, ec)) return candidates;

    std::filesystem::recursive_directory_iterator it(
        root, std::filesystem::directory_options::skip_permission_denied, ec);
    if (ec) return candidates;
    for (const auto end = std::filesystem::recursive_directory_iterator(); it != end; it.increment(ec)) {
        if (ec) break;
        std::error_code entryEc;
        const std::filesystem::path &path = it->path();
        if (it->is_regular_file(entryEc) && !entryEc && path.extension() == ".jsonl") {
            candidates.push_back(CandidateFile{path, fileMtimeMs(path), provider});
            if (candidates.size() >= kMaxFilesWalked) break;
        }
    }
    return candidates;
}

// Reads at most maxBytes from both file ends; the tail window is empty when the
// head already covers the whole file.
bool readBoundedWindows(const std::filesystem::path &file,
                        std::size_t maxBytes,
                        std::string &head,
                        std::string &tail)
{
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(file, ec);
    if (ec || size == 0) return false;

    std::ifstream in(file, std::ios::binary);
    if (!in) return false;

    const std::size_t headLen = static_cast<std::size_t>(std::min<std::uintmax_t>(size, maxBytes));
    head.resize(headLen);
    in.read(head.data(), static_cast<std::streamsize>(headLen));
    if (static_cast<std::size_t>(in.gcount()) != headLen) return false;

    tail.clear();
    const std::uintmax_t remaining = size - headLen;
    if (remaining > 0) {
        const std::size_t tailLen = static_cast<std::size_t>(std::min<std::uintmax_t>(remaining, maxBytes));
        in.seekg(-static_cast<std::streamoff>(tailLen), std::ios::end);
        if (!in) return false;
        tail.resize(tailLen);
        in.read(tail.data(), static_cast<std::streamsize>(tailLen));
        if (static_cast<std::size_t>(in.gcount()) != tailLen) return false;
    }
    return true;
}

template <typename Fn>
void forEachCompleteLine(const std::string &window, Fn &&fn)
{
    std::size_t start = 0;
    while (start < window.size()) {
        const std::size_t nl = window.find('\n', start);
        if (nl == std::string::npos) break; // trailing partial line stays unparsed
        std::string_view line(window.data() + start, nl - start);
        while (!line.empty() &&
               (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) {
            line.remove_suffix(1);
        }
        if (!line.empty()) fn(line);
        start = nl + 1;
    }
}

// First text value from a Claude message content field (string or block array).
std::string claudeContentText(const JsonValue &message)
{
    const JsonValue &content = message["content"];
    if (content.isString()) return content.asString();
    for (const auto &block : content.asArray()) {
        if (block.getString("type") != "text") continue;
        const std::string text = block.getString("text");
        if (!text.empty()) return text;
    }
    return {};
}

DiscoveredExternalSession parseCodexSession(const std::filesystem::path &file,
                                            const std::string &head,
                                            const std::string &tail,
                                            std::int64_t mtimeMs)
{
    DiscoveredExternalSession session;
    session.provider = "codex";
    session.sourcePath = castor::platform::pathToUtf8(file);
    session.updatedAtMs = mtimeMs;
    session.nativeId = utf8SafeTruncate(castor::platform::pathToUtf8(file.stem()), 120);

    bool haveTitle = false;
    int records = 0;
    const auto handleLine = [&](std::string_view line) {
        const auto parsed = castor::json::parseJson(line);
        if (!parsed.ok || !parsed.value.isObject()) return;
        ++records;
        const JsonValue &payload = parsed.value["payload"];
        const std::string type = parsed.value.getString("type");
        if (type == "session_meta") {
            const std::string id = payload.getString("id");
            if (!id.empty()) session.nativeId = id;
            const std::string cwd = payload.getString("cwd");
            if (!cwd.empty()) session.cwd = cwd;
            std::string model = payload.getString("model");
            if (model.empty()) {
                const JsonValue &provider = payload["model_provider"];
                model = provider.getString("model");
                if (model.empty()) model = provider.getString("id");
                if (model.empty()) model = provider.asString();
            }
            if (!model.empty()) session.model = model;
            return;
        }
        if (haveTitle) return;
        std::string text;
        if (type == "event_msg" && payload.getString("type") == "user_message") {
            text = payload.getString("message");
        } else if (type == "response_item" && payload.getString("role") == "user") {
            for (const auto &block : payload["content"].asArray()) {
                const std::string blockText = block.getString("text");
                if (!blockText.empty()) {
                    text = blockText;
                    break;
                }
            }
        }
        if (!text.empty()) {
            session.title = sanitizeTitle(text);
            haveTitle = true;
        }
    };
    forEachCompleteLine(head, handleLine);
    if (!tail.empty()) forEachCompleteLine(tail, handleLine);
    session.messageCount = records;
    return session;
}

DiscoveredExternalSession parseClaudeSession(const std::filesystem::path &file,
                                             const std::string &head,
                                             const std::string &tail,
                                             std::int64_t mtimeMs)
{
    DiscoveredExternalSession session;
    session.provider = "claude";
    session.sourcePath = castor::platform::pathToUtf8(file);
    session.updatedAtMs = mtimeMs;
    // nativeId starts empty so the line-level sessionId wins; the filename stem
    // is only a fallback for truncated or headerless files.

    bool haveTitle = false;
    int records = 0;
    const auto handleLine = [&](std::string_view line) {
        const auto parsed = castor::json::parseJson(line);
        if (!parsed.ok || !parsed.value.isObject()) return;
        ++records;
        if (session.nativeId.empty()) {
            const std::string sessionId = parsed.value.getString("sessionId");
            if (!sessionId.empty()) session.nativeId = sessionId;
        }
        if (session.cwd.empty()) {
            const std::string cwd = parsed.value.getString("cwd");
            if (!cwd.empty()) session.cwd = cwd;
        }
        const std::string type = parsed.value.getString("type");
        if (type == "assistant") {
            const std::string model = parsed.value["message"].getString("model");
            if (!model.empty()) session.model = model;
            return;
        }
        if (type != "user" || haveTitle) return;
        const std::string text = claudeContentText(parsed.value["message"]);
        if (!text.empty()) {
            session.title = sanitizeTitle(text);
            haveTitle = true;
        }
    };
    forEachCompleteLine(head, handleLine);
    if (!tail.empty()) forEachCompleteLine(tail, handleLine);
    if (session.nativeId.empty()) {
        session.nativeId = utf8SafeTruncate(castor::platform::pathToUtf8(file.stem()), 120);
    }
    session.messageCount = records;
    return session;
}

} // namespace

std::vector<DiscoveredExternalSession> scanExternalSessions(const ScanOptions &opts)
{
    std::vector<DiscoveredExternalSession> results;
    const std::filesystem::path home = homeDirectory();
    const std::filesystem::path codexRoot =
        !opts.codexRoot.empty() ? opts.codexRoot : home / ".codex" / "sessions";
    const std::filesystem::path claudeRoot =
        !opts.claudeRoot.empty() ? opts.claudeRoot : home / ".claude" / "projects";
    const int maxSessions = opts.maxSessions > 0 ? opts.maxSessions : 100;
    const std::size_t maxBytes =
        opts.maxBytesPerFile > 0 ? opts.maxBytesPerFile : std::size_t{65536};
    const std::string filterKey =
        opts.filterProjectPath.empty() ? std::string{} : normalizePathKey(opts.filterProjectPath);

    std::vector<CandidateFile> candidates = collectCandidates(codexRoot, "codex");
    std::vector<CandidateFile> claudeCandidates = collectCandidates(claudeRoot, "claude");
    candidates.insert(candidates.end(),
                      std::make_move_iterator(claudeCandidates.begin()),
                      std::make_move_iterator(claudeCandidates.end()));

    // Newest files first so the parse budget is spent on the most relevant rollouts.
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const CandidateFile &a, const CandidateFile &b) {
                         return a.mtimeMs > b.mtimeMs;
                     });

    const std::size_t limit = std::min<std::size_t>(candidates.size(), kMaxParsedFiles);
    for (std::size_t i = 0; i < limit && static_cast<int>(results.size()) < maxSessions; ++i) {
        std::string head;
        std::string tail;
        if (!readBoundedWindows(candidates[i].path, maxBytes, head, tail)) continue;

        DiscoveredExternalSession session =
            (candidates[i].provider == std::string_view("codex"))
                ? parseCodexSession(candidates[i].path, head, tail, candidates[i].mtimeMs)
                : parseClaudeSession(candidates[i].path, head, tail, candidates[i].mtimeMs);

        if (session.nativeId.empty() && session.title.empty() && session.messageCount == 0) continue;
        if (!filterKey.empty() && normalizePathKey(session.cwd) != filterKey) continue;
        results.push_back(std::move(session));
    }

    // Candidates were visited newest-first, so results are already in descending
    // recency order; the cap is enforced by the parse loop itself.
    return results;
}

} // namespace castor::runtime
