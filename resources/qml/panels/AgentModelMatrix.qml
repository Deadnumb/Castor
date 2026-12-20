import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Reusable 3-column Agent & Model Matrix:
// Search bar + refresh button + vertical agent icon rail + scrollable model list + reasoning effort panel.
Rectangle {
    id: matrix
    property var agentCatalog: []
    property string selectedAgentId: ""
    property string selectedModel: ""
    property string selectedEffort: ""
    property string searchQuery: ""

    signal agentChosen(string agentId)
    signal modelChosen(string agentId, string modelId, string modelLabel, string defaultEffort)
    signal effortChosen(string effort)

    function clearSearch() {
        searchQuery = ""
        searchInput.text = ""
    }

    function modelMatchesSelection(modelEntry) {
        if (!modelEntry) return false
        const owner = modelEntry.agentId || selectedAgentId
        if (owner !== selectedAgentId) return false
        if (selectedModel.length === 0) return false
        return modelEntry.id === selectedModel || modelEntry.label === selectedModel
    }

    readonly property var activeAgentEntry: {
        const list = agentCatalog || []
        for (let i = 0; i < list.length; ++i) {
            if (list[i] && list[i].id === selectedAgentId) return list[i]
        }
        return list.length > 0 ? list[0] : ({ id: "", name: "", icon: "", preserveColor: false, models: [], efforts: [] })
    }

    readonly property var activeModelEntry: {
        const models = (activeAgentEntry && activeAgentEntry.models) ? activeAgentEntry.models : []
        for (let i = 0; i < models.length; ++i) {
            const m = models[i]
            if (m && (m.id === selectedModel || m.label === selectedModel)) return m
        }
        return models.length > 0 ? models[0] : null
    }

    readonly property var activeEfforts: {
        if (activeModelEntry && activeModelEntry.efforts && activeModelEntry.efforts.length > 0) {
            return activeModelEntry.efforts
        }
        if (activeAgentEntry && activeAgentEntry.efforts && activeAgentEntry.efforts.length > 0) {
            return activeAgentEntry.efforts
        }
        return []
    }

    readonly property bool catalogLoading: Boolean(agentBridge && agentBridge.agentCatalogLoading)

    readonly property var filteredModels: {
        const q = searchQuery.trim().toLowerCase()
        if (q.length === 0) return (activeAgentEntry && activeAgentEntry.models) ? activeAgentEntry.models : []
        const list = agentCatalog || []
        const hits = []
        for (let i = 0; i < list.length; ++i) {
            const ag = list[i]
            if (!ag) continue
            const agName = String(ag.name || "").toLowerCase()
            const models = ag.models || []
            for (let j = 0; j < models.length; ++j) {
                const m = models[j]
                if (!m) continue
                const mLabel = String(m.label || m.id || "")
                const mId = String(m.id || "")
                if (mLabel.toLowerCase().indexOf(q) >= 0 || mId.toLowerCase().indexOf(q) >= 0 || agName.indexOf(q) >= 0) {
                    hits.push({
                        id: mId,
                        label: mLabel,
                        efforts: m.efforts || ag.efforts || [],
                        defaultEffort: m.defaultEffort || ag.defaultEffort || "",
                        contextWindow: m.contextWindow || 0,
                        agentId: ag.id,
                        agentName: ag.name || ag.id,
                        agentIcon: ag.icon || "",
                        preserveColor: Boolean(ag.preserveColor)
                    })
                }
            }
        }
        return hits
    }

    readonly property int fixedMatrixHeight: Math.round(252 * Theme.uiScale)
    implicitHeight: fixedMatrixHeight
    Layout.preferredHeight: fixedMatrixHeight
    Layout.minimumHeight: fixedMatrixHeight
    Layout.maximumHeight: fixedMatrixHeight
    radius: Theme.radiusCard
    color: Theme.inputBg
    border.width: 1
    border.color: Theme.border

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Math.round(10 * Theme.uiScale)
        spacing: Math.round(8 * Theme.uiScale)

        // Top search bar + refresh control
        RowLayout {
            Layout.fillWidth: true
            spacing: Math.round(6 * Theme.uiScale)

            CastorTextField {
                id: searchInput
                Layout.fillWidth: true
                inputObjectName: "dialog_model_search"
                leadingIcon: "search"
                placeholderText: "搜索模型..."
                accessibleName: "Search Agents and Models"
                onTextChanged: matrix.searchQuery = text
            }

            Item {
                Layout.preferredWidth: Math.round(32 * Theme.uiScale)
                Layout.preferredHeight: Math.round(32 * Theme.uiScale)

                CastorIconButton {
                    objectName: "btn_matrix_refresh"
                    anchors.fill: parent
                    accessibleName: "Refresh Discovered Models"
                    tooltipText: "刷新模型"
                    iconName: "refresh"
                    iconSize: Math.round(14 * Theme.uiScale)
                    opacity: matrix.catalogLoading ? 0.0 : 1.0
                    enabled: !matrix.catalogLoading
                    onClicked: agentBridge.refreshAgentCatalog()
                }

                CastorRingSpinner {
                    anchors.centerIn: parent
                    visible: matrix.catalogLoading
                    running: matrix.catalogLoading
                    width: Math.round(14 * Theme.uiScale)
                    height: Math.round(14 * Theme.uiScale)
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Math.round(8 * Theme.uiScale)

            // Column 1: Scrollable Vendor Agent Icon Rail
            Flickable {
                Layout.preferredWidth: Math.round(42 * Theme.uiScale)
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: agentRailCol.implicitHeight
                boundsBehavior: Flickable.StopAtBounds

                ColumnLayout {
                    id: agentRailCol
                    width: parent.width
                    spacing: Math.round(4 * Theme.uiScale)

                    Repeater {
                        model: matrix.agentCatalog || []
                        delegate: CastorIconButton {
                            required property var modelData
                            objectName: "btn_pick_agent_" + modelData.id
                            accessibleName: modelData.name || modelData.id
                            tooltipText: modelData.name || modelData.id
                            iconName: modelData.icon || Theme.vendorMeta(modelData.id).icon
                            preserveIconColor: Boolean(modelData.preserveColor)
                            iconSize: Math.round(18 * Theme.uiScale)
                            implicitWidth: Math.round(38 * Theme.uiScale)
                            implicitHeight: Math.round(34 * Theme.uiScale)
                            active: matrix.selectedAgentId === modelData.id
                            onClicked: matrix.agentChosen(modelData.id)
                        }
                    }

                    Item { Layout.fillHeight: true }
                }
            }

            // Column 2: Model List
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: Theme.radiusCard
                color: Theme.centerSubtleBg

                ListView {
                    id: modelList
                    anchors.fill: parent
                    anchors.margins: Math.round(6 * Theme.uiScale)
                    clip: true
                    spacing: Math.round(2 * Theme.uiScale)
                    boundsBehavior: Flickable.StopAtBounds
                    model: matrix.filteredModels

                    ScrollBar.vertical: CastorScrollBar {}

                    delegate: Rectangle {
                        id: mRow
                        required property var modelData
                        readonly property bool isChosen: matrix.modelMatchesSelection(modelData)
                        readonly property bool crossSearchHit: matrix.searchQuery.trim().length > 0 && Boolean(modelData.agentIcon)
                        objectName: "btn_model_" + (modelData.id || modelData.label)
                        Accessible.role: Accessible.ListItem
                        Accessible.name: modelData.label || modelData.id
                        width: modelList.width
                        height: Math.round(32 * Theme.uiScale)
                        radius: Theme.radiusControl
                        color: isChosen ? Theme.sidebarActiveBg
                                        : (mRowMa.containsMouse ? Theme.sidebarHover : "transparent")

                        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Math.round(10 * Theme.uiScale)
                            anchors.rightMargin: Math.round(8 * Theme.uiScale)
                            spacing: Math.round(6 * Theme.uiScale)

                            VectorIcon {
                                visible: mRow.crossSearchHit
                                Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                                Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                                name: mRow.modelData.agentIcon || ""
                                color: mRow.modelData.preserveColor ? Theme.textPrimary : Theme.vendorMeta(mRow.modelData.agentId).color
                            }

                            Text {
                                Layout.fillWidth: true
                                text: mRow.modelData.label || mRow.modelData.id
                                font.family: Theme.uiFont
                                font.pixelSize: Theme.fontSm
                                font.weight: mRow.isChosen ? Font.DemiBold : Font.Normal
                                color: mRow.isChosen ? Theme.textPrimary : Theme.textSecondary
                                elide: Text.ElideRight
                                renderType: Text.NativeRendering
                            }

                            VectorIcon {
                                visible: mRow.isChosen
                                Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                                Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                                name: "check"
                                color: Theme.textPrimary
                            }
                        }

                        MouseArea {
                            id: mRowMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                const targetAgent = mRow.modelData.agentId || matrix.selectedAgentId
                                const effList = mRow.modelData.efforts || []
                                const defEff = (mRow.modelData.defaultEffort && mRow.modelData.defaultEffort.length > 0)
                                               ? mRow.modelData.defaultEffort
                                               : (effList.length > 0 ? effList[Math.min(2, effList.length - 1)] : "")
                                matrix.modelChosen(targetAgent, mRow.modelData.id || "", mRow.modelData.label || mRow.modelData.id || "", defEff)
                            }
                        }
                    }
                }

                ColumnLayout {
                    visible: matrix.filteredModels.length === 0
                    anchors.centerIn: parent
                    width: parent.width - Math.round(24 * Theme.uiScale)
                    spacing: Math.round(6 * Theme.uiScale)

                    CastorRingSpinner {
                        Layout.alignment: Qt.AlignHCenter
                        visible: matrix.catalogLoading
                        running: matrix.catalogLoading
                    }

                    Text {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.WordWrap
                        text: matrix.catalogLoading
                              ? "正在扫描本机模型..."
                              : (matrix.searchQuery.trim().length > 0 ? "没有匹配的模型" : "暂无可用模型")
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textMuted
                        renderType: Text.NativeRendering
                    }
                }
            }

            // Column 3: Reasoning Effort Selector
            Rectangle {
                Layout.preferredWidth: Math.round(132 * Theme.uiScale)
                Layout.fillHeight: true
                radius: Theme.radiusCard
                color: Theme.centerSubtleBg

                Flickable {
                    anchors.fill: parent
                    anchors.margins: Math.round(10 * Theme.uiScale)
                    clip: true
                    contentWidth: width
                    contentHeight: effortCol.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds

                    ColumnLayout {
                        id: effortCol
                        width: parent.width
                        spacing: Math.round(6 * Theme.uiScale)

                        Text {
                            text: "推理强度"
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            font.weight: Font.Medium
                            color: Theme.textSecondary
                            renderType: Text.NativeRendering
                        }

                        Text {
                            visible: matrix.activeEfforts.length === 0
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                            text: "无推理档位"
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.textMuted
                            renderType: Text.NativeRendering
                        }

                        Repeater {
                            model: matrix.activeEfforts
                            delegate: Rectangle {
                                id: effPill
                                required property string modelData
                                readonly property bool active: matrix.selectedEffort === modelData
                                objectName: "btn_effort_" + modelData
                                Accessible.role: Accessible.RadioButton
                                Accessible.name: "Effort " + modelData
                                Layout.fillWidth: true
                                implicitHeight: Math.round(28 * Theme.uiScale)
                                radius: Theme.radiusControl
                                color: active ? Theme.sidebarActiveBg
                                              : (effMa.containsMouse ? Theme.sidebarHover : "transparent")

                                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                                Text {
                                    anchors.verticalCenter: parent.verticalCenter
                                    anchors.left: parent.left
                                    anchors.leftMargin: Math.round(8 * Theme.uiScale)
                                    text: effPill.modelData.length > 0
                                          ? (effPill.modelData.charAt(0).toUpperCase() + effPill.modelData.slice(1))
                                          : ""
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontSm
                                    font.weight: effPill.active ? Font.DemiBold : Font.Normal
                                    color: effPill.active ? Theme.textPrimary : Theme.textSecondary
                                    renderType: Text.NativeRendering
                                }

                                MouseArea {
                                    id: effMa
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: matrix.effortChosen(effPill.modelData)
                                }
                            }
                        }

                        Item { Layout.fillHeight: true }
                    }
                }
            }
        }
    }
}
