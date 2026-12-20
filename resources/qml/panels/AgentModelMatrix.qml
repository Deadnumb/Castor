import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Reusable 3-column Agent & Model Matrix:
// Search bar + colored vertical agent icon rail + scrollable model list + reasoning effort panel.
Rectangle {
    id: matrix
    property var agentCatalog: []
    property string selectedAgentId: "claude"
    property string selectedModel: ""
    property string selectedEffort: "high"
    property string searchQuery: ""

    signal agentChosen(string agentId)
    signal modelChosen(string agentId, string modelLabel)
    signal effortChosen(string effort)

    function clearSearch() {
        searchQuery = ""
        searchInput.text = ""
    }

    readonly property var activeAgentEntry: {
        for (let i = 0; i < agentCatalog.length; ++i) {
            if (agentCatalog[i].id === selectedAgentId) return agentCatalog[i]
        }
        return agentCatalog.length > 0 ? agentCatalog[0] : ({ id: "", name: "", icon: "", preserveColor: false, models: [], efforts: [] })
    }

    readonly property var filteredModels: {
        const q = searchQuery.trim().toLowerCase()
        if (q.length === 0) return activeAgentEntry.models || []
        const hits = []
        for (let i = 0; i < agentCatalog.length; ++i) {
            const ag = agentCatalog[i]
            const models = ag.models || []
            for (let j = 0; j < models.length; ++j) {
                const m = models[j]
                if (m.label.toLowerCase().indexOf(q) >= 0 || ag.name.toLowerCase().indexOf(q) >= 0) {
                    hits.push({ id: m.id, label: m.label, agentId: ag.id })
                }
            }
        }
        return hits
    }

    implicitHeight: Math.round(252 * Theme.uiScale)
    radius: Theme.radiusCard
    color: Theme.inputBg
    border.width: 1
    border.color: Theme.border

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Math.round(10 * Theme.uiScale)
        spacing: Math.round(8 * Theme.uiScale)

        CastorTextField {
            id: searchInput
            Layout.fillWidth: true
            inputObjectName: "dialog_model_search"
            leadingIcon: "search"
            placeholderText: "Search all agents & models..."
            accessibleName: "Search Agents and Models"
            onTextChanged: matrix.searchQuery = text
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Math.round(8 * Theme.uiScale)

            // Column 1: Colored Vendor Agent Icon Rail
            ColumnLayout {
                Layout.preferredWidth: Math.round(42 * Theme.uiScale)
                Layout.fillHeight: true
                spacing: Math.round(4 * Theme.uiScale)

                Repeater {
                    model: matrix.agentCatalog
                    delegate: CastorIconButton {
                        required property var modelData
                        objectName: "btn_pick_agent_" + modelData.id
                        accessibleName: modelData.name
                        tooltipText: modelData.name
                        iconName: modelData.icon
                        preserveIconColor: modelData.preserveColor
                        iconSize: Math.round(18 * Theme.uiScale)
                        implicitWidth: Math.round(38 * Theme.uiScale)
                        implicitHeight: Math.round(34 * Theme.uiScale)
                        active: matrix.selectedAgentId === modelData.id
                        onClicked: matrix.agentChosen(modelData.id)
                    }
                }

                Item { Layout.fillHeight: true }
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
                        readonly property bool isChosen: matrix.selectedModel === modelData.label
                        objectName: "btn_model_" + modelData.id
                        Accessible.role: Accessible.ListItem
                        Accessible.name: modelData.label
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

                            Text {
                                Layout.fillWidth: true
                                text: mRow.modelData.label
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
                            onClicked: matrix.modelChosen(mRow.modelData.agentId || matrix.selectedAgentId, mRow.modelData.label)
                        }
                    }
                }
            }

            // Column 3: Reasoning Effort Selector
            Rectangle {
                Layout.preferredWidth: Math.round(132 * Theme.uiScale)
                Layout.fillHeight: true
                radius: Theme.radiusCard
                color: Theme.centerSubtleBg

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: Math.round(10 * Theme.uiScale)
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
                        visible: (matrix.activeAgentEntry.efforts || []).length === 0
                        text: "No effort levels"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textMuted
                        renderType: Text.NativeRendering
                    }

                    Repeater {
                        model: matrix.activeAgentEntry.efforts || []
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
                                text: effPill.modelData.charAt(0).toUpperCase() + effPill.modelData.slice(1)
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
