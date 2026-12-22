#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace castor::runtime {

/** One native CLI conversation discovered on local disk, ready for resume. */
struct DiscoveredExternalSession {
    std::string provider;  // "codex" | "claude"
    std::string nativeId;  // Codex thread/session id, or Claude sessionId
    std::string cwd;       // working directory the conversation ran in
    std::string title;     // first user prompt snippet, single line, at most 80 chars
    std::string model;     // model name when the session header carries one
    std::string sourcePath; // UTF-8 path of the backing .jsonl file
    std::int64_t updatedAtMs = 0;
    // Approximate activity signal: parsable records seen in the bounded scan
    // windows, never a full-file count.
    int messageCount = 0;
};

struct ScanOptions {
    // Empty roots fall back to <home>/.codex/sessions and <home>/.claude/projects.
    std::filesystem::path codexRoot;
    std::filesystem::path claudeRoot;
    // When set, only sessions whose normalized cwd equals this path (case-insensitive
    // on case-insensitive filesystems) are returned.
    std::string filterProjectPath;
    int maxSessions = 100;
    // Head/tail byte budget per file; bounds a scan of hundreds of files to a few
    // dozen milliseconds without reading any file end to end.
    std::size_t maxBytesPerFile = 65536;
};

/**
 * Scans Codex and Claude Code rollout stores for resumable conversations.
 *
 * Never throws: missing roots, unreadable files, and malformed JSON lines are
 * skipped silently. Results are ordered most-recent-first and capped at
 * ScanOptions::maxSessions.
 */
std::vector<DiscoveredExternalSession> scanExternalSessions(const ScanOptions &opts = {});

} // namespace castor::runtime
