#pragma once

#include "core/json/storage_docs.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace castor::json {

struct GitStatusEntryDoc {
    std::string path;
    std::string indexStatus;
    std::string worktreeStatus;
    bool staged = false;
    bool unstaged = false;
    bool untracked = false;
    bool conflicted = false;
};

struct GitCommitInfoDoc {
    std::string oid;
    std::string shortOid;
    std::string author;
    std::string email;
    std::int64_t timestamp = 0;
    std::string summary;
    std::vector<std::string> parents;
};

struct GitBranchInfoDoc {
    std::string name;
    bool isRemote = false;
    bool isHead = false;
    std::string targetOid;
};

struct GitWorktreeInfoDoc {
    std::string name;
    std::string path;
    std::string branch;
    bool isMain = false;
    bool isLocked = false;
};

struct SessionRecordDoc {
    std::string id;
    std::string kind = "chat";
    std::string title;
    std::string projectPath;
    std::string cwd;
    std::string vendor = "openai";
    std::string status = "idle";
    std::uint32_t streamId = 0;
    std::uint64_t lastSeq = 0;
    std::int64_t createdAtMs = 0;
    std::int64_t updatedAtMs = 0;
    int cols = 120;
    int rows = 30;
};

struct SessionEventMetaDoc {
    std::string sessionId;
    std::uint64_t seq = 0;
    std::string type;
    std::int64_t timestampMs = 0;
    // Raw JSON slice preserves arbitrary event payloads without DOM allocation.
    std::string payloadJson = "{}";
};

// Mirrors schema/orchestration-rpc.schema.json taskRecord.
// scopedToken is omitted unless explicitly populated.
struct TaskRecordDoc {
    std::string taskId;
    std::string sessionId;
    std::string parentTaskId;
    int depth = 0;
    std::string mode = "attached";
    std::string agentType = "codex";
    std::string cwd;
    std::string prompt;
    std::string state = "queued";
    std::string resultSummary;
    std::string errorMessage;
    std::int64_t createdAtMs = 0;
    std::int64_t updatedAtMs = 0;
    std::optional<std::string> scopedToken;
};

std::string encodeGitStatusEntry(const GitStatusEntryDoc &doc);
JsonDecodeResult decodeGitStatusEntry(std::string_view input, GitStatusEntryDoc &out);
std::string encodeGitStatusList(const std::vector<GitStatusEntryDoc> &items);
JsonDecodeResult decodeGitStatusList(std::string_view input, std::vector<GitStatusEntryDoc> &out);

std::string encodeGitCommitInfo(const GitCommitInfoDoc &doc);
JsonDecodeResult decodeGitCommitInfo(std::string_view input, GitCommitInfoDoc &out);
std::string encodeGitCommitList(const std::vector<GitCommitInfoDoc> &items);
JsonDecodeResult decodeGitCommitList(std::string_view input, std::vector<GitCommitInfoDoc> &out);
bool encodeGitCommitListTo(const std::vector<GitCommitInfoDoc> &items, std::string &outBuffer);
bool decodeGitCommitListInto(std::string_view input, std::vector<GitCommitInfoDoc> &out);

bool encodeSessionEventListTo(const std::vector<SessionEventDoc> &items, std::string &outBuffer);
bool decodeSessionEventListInto(std::string_view input, std::vector<SessionEventDoc> &out);

std::string encodeGitBranchInfo(const GitBranchInfoDoc &doc);
JsonDecodeResult decodeGitBranchInfo(std::string_view input, GitBranchInfoDoc &out);

std::string encodeGitWorktreeInfo(const GitWorktreeInfoDoc &doc);
JsonDecodeResult decodeGitWorktreeInfo(std::string_view input, GitWorktreeInfoDoc &out);

std::string encodeSessionRecord(const SessionRecordDoc &doc);
JsonDecodeResult decodeSessionRecord(std::string_view input, SessionRecordDoc &out);

std::string encodeSessionEventMeta(const SessionEventMetaDoc &doc);
JsonDecodeResult decodeSessionEventMeta(std::string_view input, SessionEventMetaDoc &out);

std::string encodeTaskRecord(const TaskRecordDoc &doc);
JsonDecodeResult decodeTaskRecord(std::string_view input, TaskRecordDoc &out);

} // namespace castor::json
