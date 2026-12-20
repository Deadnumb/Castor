import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Upward spring-animated model and reasoning-effort picker anchored above the composer trigger.
CastorPopup {
    id: picker
    objectName: "model_picker_popup"
    modal: false
    padding: 0
    transformOrigin: Item.Bottom
    width: Math.round(376 * Theme.uiScale)
    implicitHeight: contentCol.implicitHeight

    property string browsedProviderId: ""
    property string searchQuery: searchField.text
    property real targetY: 0

    readonly property var catalogItems: agentBridge.agentCatalog || []
    readonly property string normalizedQuery: searchQuery.trim().toLowerCase()

    readonly property var displayedModels: {
        const list = catalogItems
        const out = []
        if (normalizedQuery.length > 0) {
            for (let i = 0; i < list.length; ++i) {
                const prov = list[i]
                const provId = String(prov.id || "")
                const provName = String(prov.name || provId)
                const models = prov.models || []
                for (let j = 0; j < models.length; ++j) {
                    const m = models[j]
                    const mId = String(m.id || "")
                    const mLabel = String(m.label || mId)
                    const hay = (mLabel + " " + mId + " " + provName + " " + provId).toLowerCase()
                    if (hay.indexOf(normalizedQuery) >= 0) {
                        out.push({
                            providerId: provId,
                            providerName: provName,
                            providerIcon: String(prov.icon || "openai"),
                            providerPreserveColor: Boolean(prov.preserveColor),
                            id: mId,
                            label: mLabel,
                            efforts: m.efforts || [],
                            defaultEffort: String(m.defaultEffort || ""),
                            contextWindow: Number(m.contextWindow || 0)
                        })
                    }
                }
            }
            return out
        }

        const activeProv = findProvider(browsedProviderId)
        if (!activeProv) return out
        const provId = String(activeProv.id || "")
        const provName = String(activeProv.name || provId)
        const models = activeProv.models || []
        for (let k = 0; k < models.length; ++k) {
            const m = models[k]
            const mId = String(m.id || "")
            const mLabel = String(m.label || mId)
            out.push({
                providerId: provId,
                providerName: provName,
                providerIcon: String(activeProv.icon || "openai"),
                providerPreserveColor: Boolean(activeProv.preserveColor),
                id: mId,
                label: mLabel,
                efforts: m.efforts || [],
                defaultEffort: String(m.defaultEffort || ""),
                contextWindow: Number(m.contextWindow || 0)
            })
        }
        return out
    }

    readonly property var selectedModelMeta: {
        const prov = findProvider(agentBridge.activeProvider)
        if (!prov || !prov.models) return null
        const targetId = String(agentBridge.activeModel || "")
        for (let i = 0; i < prov.models.length; ++i) {
            if (String(prov.models[i].id || "") === targetId) {
                return prov.models[i]
            }
        }
        return null
    }

    readonly property var activeEfforts: {
        const bridgeList = agentBridge.activeModelEfforts
        if (bridgeList && bridgeList.length > 0) return bridgeList
        if (selectedModelMeta && selectedModelMeta.efforts && selectedModelMeta.efforts.length > 0) {
            return selectedModelMeta.efforts
        }
        return []
    }

    readonly property int selectedEffortIdx: {
        if (activeEfforts.length === 0) return -1
        const cur = String(agentBridge.activeEffort || "").toLowerCase()
        for (let i = 0; i < activeEfforts.length; ++i) {
            if (String(activeEfforts[i] || "").toLowerCase() === cur) {
                return i
            }
        }
        return 0
    }

    function findProvider(providerId) {
        const target = String(providerId || "")
        for (let i = 0; i < catalogItems.length; ++i) {
            if (String(catalogItems[i].id || "") === target) {
                return catalogItems[i]
            }
        }
        return catalogItems.length > 0 ? catalogItems[0] : null
    }

    function effortLabel(code) {
        const c = String(code || "").toLowerCase()
        if (c === "minimal") return "Minimal"
        if (c === "low") return "Low"
        if (c === "medium") return "Medium"
        if (c === "high") return "High"
        if (c === "xhigh") return "Extra High"
        if (c === "max") return "Max"
        if (c === "none") return "Off"
        if (c.length === 0) return ""
        return c.charAt(0).toUpperCase() + c.slice(1)
    }

    function effortShortLabel(code) {
        const c = String(code || "").toLowerCase()
        if (c === "xhigh") return "XHigh"
        return effortLabel(code)
    }

    function pickEffort(efforts, defaultEffort) {
        if (!efforts || efforts.length === 0) return ""
        const cur = String(agentBridge.activeEffort || "").toLowerCase()
        for (let i = 0; i < efforts.length; ++i) {
            if (String(efforts[i] || "").toLowerCase() === cur) {
                return String(efforts[i])
            }
        }
        if (defaultEffort && defaultEffort.length > 0) return String(defaultEffort)
        return String(efforts[0])
    }

    function setEffortByIndex(idx) {
        if (activeEfforts.length === 0) return
        const clamped = Math.max(0, Math.min(activeEfforts.length - 1, idx))
        const nextVal = String(activeEfforts[clamped])
        if (agentBridge.activeEffort !== nextVal) {
            agentBridge.activeEffort = nextVal
        }
    }

    function openAbove(anchorItem) {
        const overlay = Overlay.overlay
        if (!anchorItem || !overlay) return

        searchField.text = ""
        const prov = findProvider(agentBridge.activeProvider)
        browsedProviderId = prov ? String(prov.id || "") : ""

        const w = Math.min(Math.round(376 * Theme.uiScale), Math.max(260, overlay.width - 16))
        picker.width = w
        const h = Math.round(contentCol.implicitHeight > 0 ? contentCol.implicitHeight : 360 * Theme.uiScale)
        const rightPt = anchorItem.mapToItem(overlay, anchorItem.width, 0)
        const clampedX = Math.max(8, Math.min(overlay.width - w - 8, Math.round(rightPt.x - w)))
        const clampedY = Math.max(8, Math.round(rightPt.y - h - 8 * Theme.uiScale))

        picker.targetY = clampedY
        picker.x = clampedX
        picker.y = clampedY
        picker.open()
        Qt.callLater(function() { searchField.focusInput() })
    }

    onCatalogItemsChanged: {
        if (!findProvider(browsedProviderId) && catalogItems.length > 0) {
            browsedProviderId = String(catalogItems[0].id || "")
        }
    }

    enter: Transition {
        ParallelAnimation {
            NumberAnimation {
                property: "y"
                from: picker.targetY + Math.round(14 * Theme.uiScale)
                to: picker.targetY
                duration: Theme.motionModelPopOpenMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeModelPopUpCurve
            }
            NumberAnimation {
                property: "scale"
                from: 0.90
                to: 1.0
                duration: Theme.motionModelPopOpenMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeModelPopUpCurve
            }
            NumberAnimation {
                property: "opacity"
                from: 0.0
                to: 1.0
                duration: Theme.motionFastMs
                easing.type: Easing.OutCubic
            }
        }
    }

    exit: Transition {
        ParallelAnimation {
            NumberAnimation {
                property: "y"
                to: picker.targetY + Math.round(8 * Theme.uiScale)
                duration: Theme.motionModelPopCloseMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSnappyCloseCurve
            }
            NumberAnimation {
                property: "scale"
                to: 0.95
                duration: Theme.motionModelPopCloseMs
                easing.type: Easing.BezierSpline
                easing.bezierCurve: Theme.easeSnappyCloseCurve
            }
            NumberAnimation {
                property: "opacity"
                to: 0.0
                duration: Theme.motionModelPopCloseMs
                easing.type: Easing.OutCubic
            }
        }
    }

    ColumnLayout {
        id: contentCol
        anchors.fill: parent
        spacing: 0

        // Zone 1: Global search + local discovery refresh
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Math.round(8 * Theme.uiScale)
            spacing: Math.round(6 * Theme.uiScale)

            CastorTextField {
                id: searchField
                Layout.fillWidth: true
                implicitHeight: Math.round(30 * Theme.uiScale)
                inputObjectName: "model_picker_search"
                leadingIcon: "search"
                placeholderText: "搜索所有模型与代理..."
                accessibleName: "Search Models"
            }

            Item {
                Layout.preferredWidth: Math.round(30 * Theme.uiScale)
                Layout.preferredHeight: Math.round(30 * Theme.uiScale)

                CastorIconButton {
                    anchors.fill: parent
                    visible: !agentBridge.agentCatalogLoading
                    objectName: "btn_model_picker_refresh"
                    accessibleName: "Refresh Discovered Models"
                    tooltipText: "刷新本机模型"
                    iconName: "refresh"
                    iconSize: Math.round(13 * Theme.uiScale)
                    onClicked: agentBridge.refreshAgentCatalog()
                }

                CastorRingSpinner {
                    anchors.centerIn: parent
                    visible: agentBridge.agentCatalogLoading
                    running: picker.opened && agentBridge.agentCatalogLoading
                    implicitWidth: Math.round(14 * Theme.uiScale)
                    implicitHeight: Math.round(14 * Theme.uiScale)
                }
            }
        }

        CastorDivider {
            Layout.fillWidth: true
            soft: true
        }

        // Zone 2: Provider icon rail + model list
        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(236 * Theme.uiScale)
            spacing: 0

            Flickable {
                id: providerRail
                Layout.preferredWidth: Math.round(46 * Theme.uiScale)
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: railCol.implicitHeight + Math.round(12 * Theme.uiScale)
                boundsBehavior: Flickable.StopAtBounds

                Column {
                    id: railCol
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: Math.round(6 * Theme.uiScale)
                    spacing: Math.round(6 * Theme.uiScale)

                    Repeater {
                        model: picker.catalogItems
                        delegate: CastorIconButton {
                            required property var modelData
                            readonly property string provId: String(modelData.id || "")
                            objectName: "btn_picker_provider_" + provId
                            accessibleName: String(modelData.name || provId)
                            tooltipText: String(modelData.name || provId)
                            iconName: String(modelData.icon || "openai")
                            iconSize: Math.round(16 * Theme.uiScale)
                            implicitWidth: Math.round(32 * Theme.uiScale)
                            implicitHeight: Math.round(32 * Theme.uiScale)
                            preserveIconColor: Boolean(modelData.preserveColor)
                            active: picker.normalizedQuery.length === 0 && picker.browsedProviderId === provId
                            onClicked: {
                                if (picker.normalizedQuery.length > 0) {
                                    searchField.text = ""
                                }
                                picker.browsedProviderId = provId
                            }
                        }
                    }
                }
            }

            CastorDivider {
                Layout.fillHeight: true
                vertical: true
                soft: true
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                ListView {
                    id: modelList
                    objectName: "model_picker_list"
                    anchors.fill: parent
                    anchors.margins: Math.round(6 * Theme.uiScale)
                    clip: true
                    spacing: Math.round(2 * Theme.uiScale)
                    boundsBehavior: Flickable.StopAtBounds
                    model: picker.displayedModels

                    ScrollBar.vertical: CastorScrollBar {}

                    delegate: Rectangle {
                        id: modelRow
                        required property var modelData
                        readonly property bool isCurrentModel:
                            String(agentBridge.activeProvider || "") === modelData.providerId &&
                            String(agentBridge.activeModel || "") === modelData.id
                        readonly property var vendor: Theme.vendorMeta(modelData.providerId)

                        objectName: "btn_picker_model_" + modelData.id
                        Accessible.role: Accessible.ListItem
                        Accessible.name: modelData.label
                        width: modelList.width
                        implicitHeight: Math.round(34 * Theme.uiScale)
                        radius: Theme.radiusControl
                        color: {
                            if (isCurrentModel) return Theme.sidebarActiveBg
                            if (rowMa.containsMouse) return Theme.sidebarHover
                            return "transparent"
                        }

                        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Math.round(9 * Theme.uiScale)
                            anchors.rightMargin: Math.round(9 * Theme.uiScale)
                            spacing: Math.round(8 * Theme.uiScale)

                            VectorIcon {
                                visible: picker.normalizedQuery.length > 0
                                Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                                Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                                name: modelRow.modelData.providerIcon || modelRow.vendor.icon
                                color: modelRow.vendor.color
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 1

                                Text {
                                    Layout.fillWidth: true
                                    text: modelRow.modelData.label
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontSm
                                    font.weight: modelRow.isCurrentModel ? Font.DemiBold : Font.Normal
                                    color: Theme.textPrimary
                                    elide: Text.ElideRight
                                    renderType: Text.NativeRendering
                                }

                                Text {
                                    visible: picker.normalizedQuery.length > 0
                                    Layout.fillWidth: true
                                    text: modelRow.modelData.providerName
                                    font.family: Theme.uiFont
                                    font.pixelSize: Math.max(9, Theme.fontXs - 1)
                                    color: Theme.textMuted
                                    elide: Text.ElideRight
                                    renderType: Text.NativeRendering
                                }
                            }

                            VectorIcon {
                                visible: modelRow.isCurrentModel
                                Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                                Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                                name: "check"
                                color: Theme.accent
                            }
                        }

                        MouseArea {
                            id: rowMa
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                const nextEffort = picker.pickEffort(modelRow.modelData.efforts, modelRow.modelData.defaultEffort)
                                picker.browsedProviderId = modelRow.modelData.providerId
                                agentBridge.selectModelConfig(
                                    modelRow.modelData.providerId,
                                    modelRow.modelData.id,
                                    modelRow.modelData.label,
                                    nextEffort
                                )
                            }
                        }
                    }
                }

                Text {
                    anchors.centerIn: parent
                    visible: picker.displayedModels.length === 0
                    text: agentBridge.agentCatalogLoading
                          ? "正在探测本机代理..."
                          : (picker.normalizedQuery.length > 0 ? "没有匹配的模型" : "未发现本机代理模型")
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontSm
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }
            }
        }

        CastorDivider {
            Layout.fillWidth: true
            soft: true
        }

        // Zone 3: Reasoning effort readout + tick-dot slider
        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Math.round(12 * Theme.uiScale)
            Layout.rightMargin: Math.round(12 * Theme.uiScale)
            Layout.topMargin: Math.round(10 * Theme.uiScale)
            Layout.bottomMargin: Math.round(10 * Theme.uiScale)
            spacing: Math.round(8 * Theme.uiScale)

            RowLayout {
                Layout.fillWidth: true
                spacing: Math.round(8 * Theme.uiScale)

                Text {
                    text: "推理强度"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textSecondary
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                Rectangle {
                    readonly property real effortRatio: picker.activeEfforts.length > 1
                        ? (Math.max(0, picker.selectedEffortIdx) / (picker.activeEfforts.length - 1))
                        : 0.0
                    visible: effortValueLabel.text.length > 0
                    implicitHeight: Math.round(20 * Theme.uiScale)
                    implicitWidth: effortValueLabel.implicitWidth + Math.round(14 * Theme.uiScale)
                    radius: implicitHeight * 0.5
                    color: Theme.effortPillBgAt(effortRatio)

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    Text {
                        id: effortValueLabel
                        objectName: "model_picker_effort_value"
                        anchors.centerIn: parent
                        text: picker.activeEfforts.length > 1
                              ? picker.effortLabel(picker.activeEfforts[Math.max(0, picker.selectedEffortIdx)])
                              : (picker.activeEfforts.length === 1 ? picker.effortLabel(picker.activeEfforts[0]) : "")
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        font.weight: Font.DemiBold
                        color: Theme.effortColorAt(parent.effortRatio)
                        renderType: Text.NativeRendering

                        Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
                    }
                }
            }

            CastorEffortSlider {
                id: effortSlider
                objectName: "model_picker_effort_slider"
                Accessible.role: Accessible.Slider
                Accessible.name: "Reasoning Effort"
                visible: picker.activeEfforts.length > 1
                Layout.fillWidth: true
                efforts: picker.activeEfforts
                selectedIndex: Math.max(0, picker.selectedEffortIdx)
                onEffortSelected: function(index, effort) {
                    picker.setEffortByIndex(index)
                }
            }

            Text {
                visible: picker.activeEfforts.length <= 1
                Layout.fillWidth: true
                text: "当前模型不支持推理强度调节"
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontXs
                color: Theme.textMuted
                renderType: Text.NativeRendering
            }
        }
    }
}
