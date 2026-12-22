#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace castor::json {

struct JsonDecodeResult {
    bool ok = false;
    std::string error;
};

// Persisted summary of a session entry in projects.json (schema v1).
struct ProjectSessionDoc {
    std::string id;
    std::string title;
    std::optional<std::string> worktree;
    std::optional<bool> live;
    std::optional<std::string> updatedAt;
    std::optional<std::string> provider;
    std::optional<std::string> threadId;
    // Workspace the session belongs to; documents without it resolve to the
    // project default on load so every session always has an owner.
    std::optional<std::string> workspaceId;
};

// Persisted workspace entry nested under a project in projects.json (schema v2).
struct ProjectWorkspaceDoc {
    std::string id;
    std::string name;
    std::string path;
    std::optional<std::string> worktree;
    std::optional<std::string> branch;
    bool isDefault = false;
    // Icon token rendered by the workspace switcher; empty falls back to the
    // store's default icon.
    std::optional<std::string> iconName;
};

// Persisted project entry in projects.json (schema v1/v2).
struct ProjectDoc {
    std::string id;
    std::string name;
    std::string path;
    std::optional<std::string> badgeLetter;
    std::optional<std::string> icon;
    std::optional<std::string> iconName;
    int colorIndex = 0;
    std::optional<std::string> branch;
    std::optional<std::vector<std::string>> worktrees;
    std::optional<std::vector<ProjectWorkspaceDoc>> workspaces;
    std::vector<ProjectSessionDoc> sessions;
};

// Root document for <dataDir>/projects.json (schema/projects.schema.json).
struct ProjectRegistryDoc {
    int version = 2;
    std::string activeProjectId;
    std::string activeSessionId;
    std::optional<int> nextSessionNum;
    std::optional<std::string> activeWorkspaceId;
    std::vector<ProjectDoc> projects;
};

// Optional per-category UI zoom factors in workspace-layout.json (schema v2).
struct CategoryScalesDoc {
    std::optional<double> terminal;
    std::optional<double> chat;
    std::optional<double> markdown;
    std::optional<double> code;
    std::optional<double> sidebar;
};

// Flat metadata pool entry in workspace-layout.json (schema v2).
struct TabDoc {
    std::string id;
    std::string kind;
    std::string title;
    std::optional<std::string> icon;
    std::optional<std::string> filePath;
    std::optional<std::string> sessionId;
    std::optional<std::string> projectPath;
    std::optional<bool> isPreview;
};

// Recursive binary tree node in workspace-layout.json (type "group" or "split").
struct LayoutNodeDoc {
    std::string type;
    std::string id;
    // Populated when type == "group".
    std::optional<std::vector<std::string>> tabIds;
    std::optional<std::string> activeTabId;
    // Populated when type == "split".
    std::optional<std::string> orientation;
    std::optional<double> ratio;
    std::shared_ptr<LayoutNodeDoc> first;
    std::shared_ptr<LayoutNodeDoc> second;
};

// Isolated per-workspace split tree and tab pool snapshot.
struct WorkspaceSplitLayoutDoc {
    std::string activeGroupId = "grp-1";
    std::optional<std::string> zoomedGroupId;
    LayoutNodeDoc rootNode;
    std::vector<TabDoc> allTabs;
};

// Root document for <dataDir>/workspace-layout.json (schema/workspace-layout.schema.json).
struct WorkspaceLayoutDoc {
    int version = 2;
    std::string skin = "light";
    std::optional<std::string> terminalTheme;
    std::optional<std::string> uiFont;
    double uiScale = 1.0;
    std::optional<CategoryScalesDoc> categoryScales;
    bool sidebarCollapsed = false;
    std::optional<int> sidebarWidth;
    bool rightSidebarOpen = true;
    std::optional<int> rightSidebarWidth;
    std::optional<std::vector<std::string>> leftPanels;
    std::optional<std::vector<std::string>> rightPanels;
    std::optional<std::string> activeLeftPanel;
    std::optional<std::string> activeRightPanel;
    bool worktreesEnabled = false;
    std::string activeGroupId = "grp-1";
    std::optional<std::string> activeWorkspaceId;
    std::optional<std::string> zoomedGroupId;
    std::optional<int> nextId;
    LayoutNodeDoc rootNode;
    std::vector<TabDoc> allTabs;
    std::optional<std::map<std::string, WorkspaceSplitLayoutDoc>> layoutsByWorkspace;
};

// Append-only JSONL record in <dataDir>/sessions/<id>.jsonl (schema/session-event.schema.json).
struct SessionEventDoc {
    int version = 1;
    std::string sessionId;
    std::int64_t seq = 1;
    std::string ts;
    std::string kind;
    std::optional<std::string> role;
    std::optional<std::string> text;
    std::optional<std::string> projectPath;
    std::optional<std::string> provider;
    std::optional<std::string> threadId;
    std::optional<std::string> codeTitle;
    std::optional<std::string> codeBody;
    std::optional<std::string> toolName;
    std::optional<std::int64_t> durationMs;
    std::optional<std::string> traceIcon;
    std::optional<std::string> traceText;
    std::optional<std::string> traceMs;
};

// Terminal preferences override file at <dataDir>/terminal-prefs.json (schema/terminal-prefs.schema.json).
struct TerminalPrefsDoc {
    int version = 1;
    std::optional<std::string> source;
    std::optional<std::string> shellCommand;
    std::string fontFamily = "Consolas";
    int fontSizePx = 13;
    std::string fontWeight = "normal";
    std::optional<std::string> cursorShape;
};

// Storage codec functions (implemented strictly inside src/core/json/storage_codec.cpp).
std::string encodeProjectsJson(const ProjectRegistryDoc &doc, bool pretty = true);
JsonDecodeResult decodeProjectsJson(std::string_view input, ProjectRegistryDoc &out);

std::string encodeWorkspaceLayoutJson(const WorkspaceLayoutDoc &doc, bool pretty = true);
JsonDecodeResult decodeWorkspaceLayoutJson(std::string_view input, WorkspaceLayoutDoc &out);

std::string encodeSessionEventJson(const SessionEventDoc &doc, bool pretty = false);
JsonDecodeResult decodeSessionEventJson(std::string_view input, SessionEventDoc &out);

std::string encodeTerminalPrefsJson(const TerminalPrefsDoc &doc, bool pretty = true);
JsonDecodeResult decodeTerminalPrefsJson(std::string_view input, TerminalPrefsDoc &out);

// Compile-time reflected JSON Schemas generated via glz::write_json_schema<T>().
std::string writeProjectsJsonSchema(bool pretty = true);
std::string writeWorkspaceLayoutJsonSchema(bool pretty = true);
std::string writeSessionEventJsonSchema(bool pretty = true);
std::string writeTerminalPrefsJsonSchema(bool pretty = true);

} // namespace castor::json
