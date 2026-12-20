#pragma once

#include "core/json/storage_docs.h"

#include <QString>
#include <QVariantList>
#include <QVariantMap>

namespace castor::storage {

// Converts persisted ProjectRegistryDoc entries to/from QVariant structures
// while keeping runtime-only session fields out of projects.json.
bool loadProjectsDoc(const QString &filePath, castor::json::ProjectRegistryDoc &out);
void saveProjectsDoc(const QString &filePath, const castor::json::ProjectRegistryDoc &doc);

castor::json::ProjectDoc projectMapToDoc(const QVariantMap &proj, const QString &schemaProviderFallback = QString());
QVariantMap projectDocToMap(const castor::json::ProjectDoc &projDoc);

// Converts recursive LayoutNodeDoc and TabDoc values to/from QVariant structures.
castor::json::LayoutNodeDoc layoutNodeFromMap(const QVariantMap &node);
QVariantMap layoutNodeToMap(const castor::json::LayoutNodeDoc &node);

castor::json::TabDoc tabDocFromMap(const QVariantMap &tab);
QVariantMap tabDocToMap(const castor::json::TabDoc &tab);

castor::json::WorkspaceSplitLayoutDoc splitLayoutFromMap(const QVariantMap &rootNode,
                                                         const QVariantList &allTabs,
                                                         const QString &activeGroupId,
                                                         const QString &zoomedGroupId);
QVariantMap splitLayoutDocToMap(const castor::json::LayoutNodeDoc &node,
                                const std::vector<castor::json::TabDoc> &tabs,
                                const std::string &activeGroupId,
                                const std::optional<std::string> &zoomedGroupId);

bool loadWorkspaceLayoutDoc(const QString &filePath, castor::json::WorkspaceLayoutDoc &out);
void saveWorkspaceLayoutDoc(const QString &filePath, const castor::json::WorkspaceLayoutDoc &doc);

// Pure QVariantMap tree helpers shared by WorkspaceLayoutStore.
int countLayoutGroups(const QVariantMap &node);
bool layoutHasGroup(const QVariantMap &node, const QString &groupId);
QString firstLayoutGroupId(const QVariantMap &node);
QVariantMap findLayoutGroup(const QVariantMap &node, const QString &groupId);
QString findLayoutGroupContainingTab(const QVariantMap &node, const QString &tabId);
QVariantMap makeLayoutGroup(const QString &id, const QVariantList &tabIds, const QString &activeTabId);
QVariantMap makeLayoutSplit(const QString &id,
                            const QString &orientation,
                            double ratio,
                            const QVariantMap &first,
                            const QVariantMap &second);
QVariantMap addTabToLayoutGroup(const QVariantMap &node, const QString &groupId, const QString &tabId, bool &added);
QVariantMap setLayoutGroupActiveTab(const QVariantMap &node, const QString &groupId, const QString &tabId);
QVariantMap removeTabFromLayoutTree(const QVariantMap &node, const QString &tabId, bool collapseEmpty, bool &removed);
QVariantMap wrapLayoutGroupInSplit(const QVariantMap &node,
                                   const QString &targetGroupId,
                                   const QString &orientation,
                                   bool placeFirst,
                                   const QVariantMap &newGroup,
                                   int &nextId,
                                   bool &wrapped);
QVariantMap replaceTabIdInLayoutGroup(const QVariantMap &node,
                                      const QString &groupId,
                                      const QString &oldTabId,
                                      const QString &newTabId,
                                      bool &replaced);
QVariantMap updateLayoutSplitRatio(const QVariantMap &node, const QString &splitId, double ratio);

// Builds or updates the default main workspace id for a project.
QString defaultWorkspaceIdForProject(const QString &projectId);
void ensureProjectDefaultWorkspace(QVariantMap &proj);
QString inferProjectVendorHint(const QString &hint);
QString inferProjectSessionVendor(const QVariantMap &sess, const QString &fallbackHint = QString());
QString normalizeProjectSessionStatus(const QString &raw, bool liveFallback = false);
QString projectMonogramLetter(const QString &name);

} // namespace castor::storage
