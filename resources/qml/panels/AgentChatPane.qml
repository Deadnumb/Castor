import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Agent chat pane with editorial transcript, bare reasoning/tool disclosures,
// and single-row outlined Google AI Studio composer.
Rectangle {
    id: chatPane
    property string paneId: "chat_pane"
    property string sessionId: ""
    property string zoomCategory: "chat"
    property var contextMenuHost: null
    signal paneActivated()
    onActiveFocusChanged: if (activeFocus) paneActivated()
    color: Theme.centerBg

    function showChatContextMenu(anchorItem, localX, localY, msgText) {
        if (!contextMenuHost) return
        const sid = sessionId.length > 0 ? sessionId : agentBridge.activeSessionId
        const copyText = (msgText && msgText.length > 0) ? msgText : ""
        const items = []
        if (msgList.hasSelection) {
            items.push({ id: "chat_copy_selection", label: "复制所选", icon: "copy", shortcut: "Ctrl+C", action: function() { msgList.copySelection() } })
        }
        if (copyText.length > 0) {
            items.push({ id: "chat_copy_msg", label: "复制消息", icon: "copy", action: function() { agentBridge.copyToClipboard(copyText) } })
        }
        if (msgList.hasSelection || copyText.length > 0) {
            items.push({ separator: true })
        }
        items.push({ id: "chat_split_right", label: "向右拆分", icon: "splitV", shortcut: "Ctrl+Shift+D", action: function() { contextMenuHost.splitTabRight(chatPane.paneId) } })
        items.push({ id: "chat_split_down", label: "向下拆分", icon: "splitH", shortcut: "Alt+Shift+D", action: function() { contextMenuHost.splitTabDown(chatPane.paneId) } })
        items.push({ separator: true })
        items.push({ id: "chat_copy_sid", label: "复制会话 ID", icon: "copy", enabled: sid.length > 0, action: function() { agentBridge.copyToClipboard(sid) } })
        items.push({ separator: true })
        items.push({ id: "chat_close_tab", label: "关闭选项卡", icon: "close", shortcut: "Ctrl+W", danger: true, action: function() { layoutStore.closeTab(chatPane.paneId) } })
        contextMenuHost.openContextMenu(anchorItem, localX, localY, items)
    }

    readonly property int sidePad: Math.round(24 * Theme.uiScale)
    readonly property int effectiveSidePad: width < Math.round(160 * Theme.uiScale)
        ? Math.round(14 * Theme.uiScale)
        : sidePad
    readonly property int maxMeasure: Math.round(740 * Theme.uiScale)
    readonly property int contentMeasure: Math.max(40, Math.min(width - effectiveSidePad * 2, maxMeasure))

    // Per-session independent transcript model, streaming status, and agent identity.
    readonly property var boundMessageModel: {
        if (sessionId.length > 0) return agentBridge.sessionMessageModel(sessionId)
        return agentBridge.messageModel
    }
    readonly property bool paneStreaming: {
        const _s = agentBridge.streaming
        const _sid = agentBridge.streamingSessionId
        return sessionId.length > 0 ? agentBridge.isSessionStreaming(sessionId) : agentBridge.streaming
    }
    readonly property string paneProvider: {
        const _p = agentBridge.projects.length
        const _a = agentBridge.activeProvider
        return sessionId.length > 0 ? agentBridge.sessionProvider(sessionId) : agentBridge.activeProvider
    }

    // Coalesce Markdown column width reflow while dragging a split or sidebar sash so dividers stay at 120 FPS.
    property int settledMeasureW: contentMeasure
    onContentMeasureChanged: {
        if (!Theme.resizingLayout) {
            measureReflowTimer.stop()
            settledMeasureW = contentMeasure
        } else if (!measureReflowTimer.running) {
            measureReflowTimer.start()
        }
    }
    Connections {
        target: Theme
        function onResizingLayoutChanged() {
            if (!Theme.resizingLayout) {
                measureReflowTimer.stop()
                chatPane.settledMeasureW = chatPane.contentMeasure
            }
        }
    }
    Timer {
        id: measureReflowTimer
        interval: 55
        repeat: false
        onTriggered: chatPane.settledMeasureW = chatPane.contentMeasure
    }

    // Compact outlined composer height: ~54px editor area (~102px total card), grows smoothly to 228px.
    readonly property real minComposerH: Math.round(102 * Theme.uiScale)
    readonly property real maxComposerH: Math.round(Math.max(minComposerH, Math.min(228 * Theme.uiScale, height * 0.36)))
    readonly property real contentComposerH: Math.round(Math.max(50 * Theme.uiScale, promptInput.contentHeight + 10 * Theme.uiScale) + 52 * Theme.uiScale)
    readonly property real composerBoxH: Math.max(minComposerH, Math.min(maxComposerH, contentComposerH))

    function sendCurrentPrompt() {
        const trimmed = promptInput.text.trim()
        if (trimmed.length === 0 || chatPane.paneStreaming) return
        msgList.stickToBottom = true
        agentBridge.sendUserMessageToSession(chatPane.sessionId, promptInput.text)
        promptInput.text = ""
        promptInput.forceActiveFocus()
        msgList.scrollToBottom()
    }

    function submitPromptText(text) {
        const trimmed = String(text || "").trim()
        if (trimmed.length === 0) return
        if (chatPane.paneStreaming) {
            promptInput.text = trimmed
            promptInput.forceActiveFocus()
            return
        }
        msgList.stickToBottom = true
        agentBridge.sendUserMessageToSession(chatPane.sessionId, trimmed)
        promptInput.text = ""
        promptInput.forceActiveFocus()
        msgList.scrollToBottom()
    }

    readonly property var approvalPolicies: [
        { id: "on-request", label: "跟随 Agent", icon: "shield", desc: "按 Agent 自身设置原样透传权限询问" },
        { id: "never", label: "完全自动", icon: "zap", desc: "自动批准全部权限请求，零阻塞执行" }
    ]

    function approvalMeta(policyId) {
        const target = String(policyId || "on-request")
        for (let i = 0; i < approvalPolicies.length; ++i) {
            if (approvalPolicies[i].id === target) return approvalPolicies[i]
        }
        return approvalPolicies[0]
    }

    function approvalColor(policyId) {
        const target = String(policyId || "on-request")
        if (target === "never") return Theme.statusGreen
        return Theme.textSecondary
    }

    function effortShortLabel(code) {
        const c = String(code || "").toLowerCase()
        if (c === "minimal") return "Minimal"
        if (c === "low") return "Low"
        if (c === "medium") return "Medium"
        if (c === "high") return "High"
        if (c === "xhigh") return "XHigh"
        if (c === "max") return "Max"
        if (c === "none") return "Off"
        if (c.length === 0) return ""
        return c.charAt(0).toUpperCase() + c.slice(1)
    }

    function insertPromptSnippet(snippet) {
        const pos = promptInput.cursorPosition
        const prevChar = pos > 0 ? promptInput.text.charAt(pos - 1) : " "
        const prefix = (pos > 0 && prevChar !== " " && prevChar !== "\n") ? " " : ""
        promptInput.insert(pos, prefix + snippet)
        promptInput.forceActiveFocus()
    }

    function openPopupAbove(popupItem, anchorItem, alignRight) {
        const overlay = Overlay.overlay
        if (!popupItem || !anchorItem || !overlay) return
        const pt = anchorItem.mapToItem(overlay, alignRight ? anchorItem.width : 0, 0)
        const w = popupItem.width
        const h = popupItem.implicitHeight > 0 ? popupItem.implicitHeight : popupItem.height
        const rawX = alignRight ? (pt.x - w) : pt.x
        popupItem.x = Math.max(8, Math.min(overlay.width - w - 8, Math.round(rawX)))
        popupItem.y = Math.max(8, Math.round(pt.y - h - 8 * Theme.uiScale))
        popupItem.open()
    }

    function contextFilesList() {
        const raw = agentBridge.projectFiles || []
        const out = []
        for (let i = 0; i < raw.length && out.length < 12; ++i) {
            const entry = raw[i]
            if (entry && entry.relPath) {
                out.push(entry)
            }
        }
        return out
    }

    TapHandler {
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        gesturePolicy: TapHandler.ReleaseWithinBounds
        onPressedChanged: if (pressed) { chatPane.paneActivated(); chatPane.forceActiveFocus() }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        ChatTranscriptView {
            id: msgList
            Layout.fillWidth: true
            Layout.fillHeight: true
            sessionId: chatPane.sessionId
            messageModel: chatPane.boundMessageModel
            isStreaming: chatPane.paneStreaming
            providerId: chatPane.paneProvider
            sidePad: chatPane.effectiveSidePad
            maxMeasure: chatPane.settledMeasureW
            onPaneActivated: chatPane.paneActivated()
            onTypeAheadRequested: function(text) {
                promptInput.insert(promptInput.cursorPosition, text)
                promptInput.forceActiveFocus()
            }
            onContextMenuRequested: function(anchorItem, localX, localY, msgText) {
                chatPane.showChatContextMenu(anchorItem, localX, localY, msgText)
            }
            onRunInTerminalRequested: function(cmd) {
                if (chatPane.contextMenuHost && chatPane.contextMenuHost.runCommandInTerminal) {
                    chatPane.contextMenuHost.runCommandInTerminal(cmd)
                }
            }
        }

        // Single-row outlined Google AI Studio composer (Enter sends, Shift+Enter newline)
        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: chatPane.composerBoxH + Math.round(20 * Theme.uiScale)

            Rectangle {
                id: composerCard
                objectName: "chat_composer_box"
                width: chatPane.contentMeasure
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.top: parent.top
                anchors.topMargin: Math.round(4 * Theme.uiScale)
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Math.round(16 * Theme.uiScale)
                radius: Theme.radiusComposer
                color: Theme.composerBg
                border.width: 1
                border.color: promptInput.activeFocus ? Theme.composerFocusBorder : Theme.composerBorder

                Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Math.round(14 * Theme.uiScale)
                    anchors.rightMargin: Math.round(12 * Theme.uiScale)
                    anchors.topMargin: Math.round(10 * Theme.uiScale)
                    anchors.bottomMargin: Math.round(8 * Theme.uiScale)
                    spacing: Math.round(6 * Theme.uiScale)

                    ScrollView {
                        id: inputScroll
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                        ScrollBar.vertical: CastorScrollBar {}

                        TextArea {
                            id: promptInput
                            objectName: "chat_input"
                            Accessible.role: Accessible.EditableText
                            Accessible.name: "Chat Input"
                            placeholderText: "向 Agent 下达任务…"
                            placeholderTextColor: Theme.textMuted
                            color: Theme.textPrimary
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.chatFontSize
                            wrapMode: TextArea.Wrap
                            renderType: Text.NativeRendering
                            selectionColor: Theme.accentSelection
                            selectedTextColor: Theme.textPrimary
                            background: Item {}
                            padding: 2

                            onActiveFocusChanged: if (activeFocus) chatPane.paneActivated()

                            TapHandler {
                                acceptedButtons: Qt.RightButton
                                onTapped: function(eventPoint) {
                                    chatPane.paneActivated()
                                    if (!chatPane.contextMenuHost) return
                                    const localPt = promptInput.mapFromItem(null, eventPoint.scenePosition.x, eventPoint.scenePosition.y)
                                    const hasSel = promptInput.selectedText.length > 0
                                    const hasText = promptInput.text.length > 0
                                    chatPane.contextMenuHost.openContextMenu(promptInput, localPt.x, localPt.y, [
                                        { id: "input_cut", label: "剪切", icon: "code", shortcut: "Ctrl+X", enabled: hasSel, action: function() { promptInput.cut() } },
                                        { id: "input_copy", label: "复制", icon: "copy", shortcut: "Ctrl+C", enabled: hasSel, action: function() { promptInput.copy() } },
                                        { id: "input_paste", label: "粘贴", icon: "doc", shortcut: "Ctrl+V", action: function() { promptInput.paste() } },
                                        { id: "input_select_all", label: "全选", icon: "layers", shortcut: "Ctrl+A", enabled: hasText, action: function() { promptInput.selectAll() } },
                                        { separator: true },
                                        { id: "input_clear", label: "清空输入", icon: "close", danger: true, enabled: hasText, action: function() { promptInput.text = "" } }
                                    ])
                                }
                            }

                            Keys.onReturnPressed: function(event) {
                                if (event.modifiers & Qt.ShiftModifier) {
                                    event.accepted = false
                                    return
                                }
                                event.accepted = true
                                chatPane.sendCurrentPrompt()
                            }
                        }
                    }

                    RowLayout {
                        id: composerBottomBar
                        readonly property bool showPolicyLabel: composerCard.width >= Math.round(480 * Theme.uiScale)
                        readonly property bool compactModelBtn: composerCard.width < Math.round(360 * Theme.uiScale)
                        readonly property var vendorInfo: Theme.vendorMeta(chatPane.paneProvider)
                        readonly property var policyInfo: chatPane.approvalMeta(agentBridge.approvalPolicy)
                        readonly property string modelDisplay: (agentBridge.activeModelDisplayName && agentBridge.activeModelDisplayName.length > 0)
                                                               ? agentBridge.activeModelDisplayName
                                                               : String(agentBridge.activeModel || "")
                        readonly property string effortShort: chatPane.effortShortLabel(agentBridge.activeEffort)
                        readonly property bool hasPromptText: promptInput.text.trim().length > 0
                        readonly property bool isAutoPolicy: String(agentBridge.approvalPolicy || "on-request") === "never"

                        Layout.fillWidth: true
                        spacing: Math.round(4 * Theme.uiScale)

                        // Left group: [ProviderIcon + Model · Effort] + [Policy] + [+]
                        Rectangle {
                            id: modelTriggerBtn
                            objectName: "btn_chat_model_picker"
                            Accessible.role: Accessible.Button
                            Accessible.name: composerBottomBar.effortShort.length > 0
                                             ? (composerBottomBar.modelDisplay + " " + composerBottomBar.effortShort)
                                             : composerBottomBar.modelDisplay
                            readonly property int reserveW: Math.round((composerBottomBar.showPolicyLabel ? 240 : 165) * Theme.uiScale)
                            readonly property int maxTriggerW: Math.max(Math.round(28 * Theme.uiScale), Math.min(Math.round(260 * Theme.uiScale), composerCard.width - reserveW))
                            Layout.minimumWidth: Math.round(28 * Theme.uiScale)
                            Layout.maximumWidth: composerBottomBar.compactModelBtn ? Math.round(28 * Theme.uiScale) : maxTriggerW
                            implicitWidth: composerBottomBar.compactModelBtn ? Math.round(28 * Theme.uiScale) : Math.min(maxTriggerW, modelTriggerRow.implicitWidth + Math.round(14 * Theme.uiScale))
                            implicitHeight: Math.round(28 * Theme.uiScale)
                            radius: Theme.radiusControl
                            color: modelPickerPopover.opened ? Theme.sidebarActiveBg : (modelTriggerMa.containsMouse ? Theme.sidebarHover : "transparent")
                            border.width: 0
                            scale: modelTriggerMa.pressed ? 0.95 : 1.0
                            clip: true

                            Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
                            Behavior on scale { NumberAnimation { duration: Theme.motionFastMs; easing.type: Easing.BezierSpline; easing.bezierCurve: Theme.easeSpringPopCurve } }

                            RowLayout {
                                id: modelTriggerRow
                                anchors.fill: parent
                                anchors.leftMargin: composerBottomBar.compactModelBtn ? 0 : Math.round(7 * Theme.uiScale)
                                anchors.rightMargin: composerBottomBar.compactModelBtn ? 0 : Math.round(6 * Theme.uiScale)
                                spacing: Math.round(5 * Theme.uiScale)

                                Item { visible: composerBottomBar.compactModelBtn; Layout.fillWidth: true }
                                VectorIcon {
                                    objectName: "chat_provider_icon"
                                    Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                                    Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                                    name: composerBottomBar.vendorInfo.icon
                                    color: composerBottomBar.vendorInfo.color
                                }
                                Item { visible: composerBottomBar.compactModelBtn; Layout.fillWidth: true }

                                Text {
                                    visible: !composerBottomBar.compactModelBtn
                                    objectName: "chat_provider_label"
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                    text: composerBottomBar.modelDisplay
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontXs
                                    font.weight: Font.Medium
                                    color: Theme.textPrimary
                                    elide: Text.ElideRight
                                    renderType: Text.NativeRendering
                                }

                                Text {
                                    visible: !composerBottomBar.compactModelBtn && composerBottomBar.effortShort.length > 0 && composerCard.width >= Math.round(420 * Theme.uiScale)
                                    text: "· " + composerBottomBar.effortShort
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontXs
                                    color: Theme.textSecondary
                                    renderType: Text.NativeRendering
                                }

                                VectorIcon {
                                    visible: !composerBottomBar.compactModelBtn
                                    Layout.preferredWidth: Math.round(11 * Theme.uiScale)
                                    Layout.preferredHeight: Math.round(11 * Theme.uiScale)
                                    name: "chevronDown"
                                    color: Theme.textMuted
                                    rotation: modelPickerPopover.opened ? 180 : 0
                                    Behavior on rotation { NumberAnimation { duration: Theme.motionFastMs; easing.type: Easing.OutCubic } }
                                }
                            }

                            CastorTooltip {
                                visible: !modelPickerPopover.opened && composerBottomBar.compactModelBtn && modelTriggerMa.containsMouse && !modelTriggerMa.pressed
                                text: composerBottomBar.effortShort.length > 0 ? (composerBottomBar.modelDisplay + " · " + composerBottomBar.effortShort) : composerBottomBar.modelDisplay
                            }

                            MouseArea {
                                id: modelTriggerMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (modelPickerPopover.opened) { modelPickerPopover.close() }
                                    else {
                                        contextPopup.close()
                                        approvalPopup.close()
                                        modelPickerPopover.openAbove(modelTriggerBtn)
                                    }
                                }
                            }
                        }

                        Rectangle {
                            id: approvalPolicyBtn
                            objectName: "btn_chat_approval_policy"
                            Accessible.role: Accessible.Button
                            Accessible.name: "Approval Policy"
                            implicitWidth: composerBottomBar.showPolicyLabel ? (policyRow.implicitWidth + Math.round(14 * Theme.uiScale)) : Math.round(28 * Theme.uiScale)
                            implicitHeight: Math.round(28 * Theme.uiScale)
                            radius: Theme.radiusControl
                            color: approvalPopup.opened
                                ? Theme.sidebarActiveBg
                                : (policyMa.containsMouse
                                   ? Theme.sidebarHover
                                   : (composerBottomBar.isAutoPolicy ? Theme.calloutBg : "transparent"))
                            scale: policyMa.pressed ? 0.94 : 1.0

                            Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
                            Behavior on scale { NumberAnimation { duration: Theme.motionFastMs; easing.type: Easing.BezierSpline; easing.bezierCurve: Theme.easeSpringPopCurve } }

                            RowLayout {
                                id: policyRow
                                anchors.centerIn: parent
                                spacing: Math.round(5 * Theme.uiScale)

                                VectorIcon {
                                    Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                                    Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                                    name: composerBottomBar.policyInfo.icon
                                    color: chatPane.approvalColor(agentBridge.approvalPolicy)
                                }

                                Text {
                                    visible: composerBottomBar.showPolicyLabel
                                    text: composerBottomBar.policyInfo.label
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontXs
                                    color: chatPane.approvalColor(agentBridge.approvalPolicy)
                                    renderType: Text.NativeRendering
                                }
                            }

                            CastorTooltip {
                                visible: !approvalPopup.opened && policyMa.containsMouse && !policyMa.pressed
                                text: composerBottomBar.policyInfo.label + " · " + composerBottomBar.policyInfo.desc
                            }

                            MouseArea {
                                id: policyMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    if (approvalPopup.opened) { approvalPopup.close() }
                                    else {
                                        contextPopup.close()
                                        modelPickerPopover.close()
                                        chatPane.openPopupAbove(approvalPopup, approvalPolicyBtn, false)
                                    }
                                }
                            }
                        }

                        CastorIconButton {
                            id: addContextBtn
                            objectName: "btn_chat_add_context"
                            accessibleName: "Add Context"
                            tooltipText: "添加上下文"
                            iconName: "plus"
                            iconSize: Math.round(14 * Theme.uiScale)
                            implicitWidth: Math.round(28 * Theme.uiScale)
                            implicitHeight: Math.round(28 * Theme.uiScale)
                            active: contextPopup.opened
                            suppressTooltip: contextPopup.opened
                            onClicked: {
                                if (contextPopup.opened) {
                                    contextPopup.close()
                                } else {
                                    approvalPopup.close()
                                    modelPickerPopover.close()
                                    chatPane.openPopupAbove(contextPopup, addContextBtn, false)
                                }
                            }
                        }

                        Item { Layout.fillWidth: true }

                        // Right group: discreet context ring + crisp M3 filled pill send/stop button
                        CastorContextRing {
                            objectName: "chat_context_ring"
                            progress: agentBridge.contextUsageRatio
                            usedTokens: agentBridge.contextUsedTokens
                            limitTokens: agentBridge.contextLimitTokens
                        }

                        Rectangle {
                            id: sendBtn
                            objectName: "btn_chat_send"
                            Accessible.role: Accessible.Button
                            Accessible.name: chatPane.paneStreaming ? "Stop Response" : "Send Message"
                            readonly property bool canSend: chatPane.paneStreaming || composerBottomBar.hasPromptText
                            implicitWidth: sendBtnLabel.implicitWidth + Math.round(26 * Theme.uiScale)
                            implicitHeight: Math.round(30 * Theme.uiScale)
                            radius: Theme.radiusControl
                            color: chatPane.paneStreaming
                                ? Theme.statusFailed
                                : (composerBottomBar.hasPromptText ? Theme.accent : Theme.centerSubtleBg)
                            border.width: 0
                            scale: sendBtn.canSend ? (sendMa.pressed ? 0.94 : 1.0) : 1.0

                            Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
                            Behavior on scale { NumberAnimation { duration: Theme.motionFastMs; easing.type: Easing.BezierSpline; easing.bezierCurve: Theme.easeSpringPopCurve } }

                            Text {
                                id: sendBtnLabel
                                anchors.centerIn: parent
                                text: chatPane.paneStreaming ? "停止" : "发送"
                                font.family: Theme.uiFont
                                font.pixelSize: Theme.fontSm
                                font.weight: Font.Medium
                                color: chatPane.paneStreaming
                                    ? Theme.dangerHoverFg
                                    : (composerBottomBar.hasPromptText ? Theme.accentForeground : Theme.textMuted)
                                renderType: Text.NativeRendering
                            }

                            MouseArea {
                                id: sendMa
                                anchors.fill: parent
                                hoverEnabled: true
                                enabled: sendBtn.canSend
                                cursorShape: sendBtn.canSend ? Qt.PointingHandCursor : Qt.ArrowCursor
                                onClicked: {
                                    if (chatPane.paneStreaming) {
                                        agentBridge.stopStreamingForSession(chatPane.sessionId)
                                        promptInput.forceActiveFocus()
                                    } else {
                                        chatPane.sendCurrentPrompt()
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    // Upward context reference menu
    CastorPopup {
        id: contextPopup
        objectName: "chat_context_popup"
        modal: false
        padding: Math.round(6 * Theme.uiScale)
        width: Math.round(280 * Theme.uiScale)
        transformOrigin: Item.BottomLeft
        readonly property var fileEntries: chatPane.contextFilesList()

        ColumnLayout {
            width: parent.width
            spacing: Math.round(2 * Theme.uiScale)

            Rectangle {
                objectName: "btn_context_ref_project"
                Accessible.role: Accessible.MenuItem
                Accessible.name: "Reference Project Path"
                Layout.fillWidth: true
                implicitHeight: Math.round(30 * Theme.uiScale)
                radius: Theme.radiusControl
                color: refProjMa.containsMouse ? Theme.sidebarHover : "transparent"

                RowLayout {
                    anchors.fill: parent; anchors.leftMargin: Math.round(8 * Theme.uiScale); anchors.rightMargin: Math.round(8 * Theme.uiScale)
                    spacing: Math.round(8 * Theme.uiScale)
                    VectorIcon { Layout.preferredWidth: Math.round(13 * Theme.uiScale); Layout.preferredHeight: Math.round(13 * Theme.uiScale); name: "projects"; color: Theme.textSecondary }
                    Text { Layout.fillWidth: true; text: "引用当前项目路径"; font.family: Theme.uiFont; font.pixelSize: Theme.fontSm; color: Theme.textPrimary; renderType: Text.NativeRendering }
                }

                MouseArea {
                    id: refProjMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                    onClicked: { chatPane.insertPromptSnippet("@./ "); contextPopup.close() }
                }
            }

            CastorDivider { visible: contextPopup.fileEntries.length > 0; Layout.fillWidth: true; soft: true }

            Repeater {
                model: contextPopup.fileEntries
                delegate: Rectangle {
                    required property var modelData
                    required property int index
                    objectName: "btn_context_file_" + index
                    Accessible.role: Accessible.MenuItem
                    Accessible.name: String(modelData.relPath || modelData.name || "")
                    Layout.fillWidth: true
                    implicitHeight: Math.round(28 * Theme.uiScale)
                    radius: Theme.radiusControl
                    color: fileRowMa.containsMouse ? Theme.sidebarHover : "transparent"

                    RowLayout {
                        anchors.fill: parent; anchors.leftMargin: Math.round(8 * Theme.uiScale); anchors.rightMargin: Math.round(8 * Theme.uiScale)
                        spacing: Math.round(7 * Theme.uiScale)
                        VectorIcon { Layout.preferredWidth: Math.round(13 * Theme.uiScale); Layout.preferredHeight: Math.round(13 * Theme.uiScale); name: modelData.isDir ? "projects" : "doc"; color: Theme.textMuted }
                        Text { Layout.fillWidth: true; text: String(modelData.relPath || modelData.name || ""); font.family: Theme.monoFont; font.pixelSize: Theme.fontXs; color: Theme.textPrimary; elide: Text.ElideMiddle; renderType: Text.NativeRendering }
                    }

                    MouseArea {
                        id: fileRowMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: { chatPane.insertPromptSnippet("@" + String(modelData.relPath || "") + " "); contextPopup.close() }
                    }
                }
            }
        }
    }

    // Upward approval policy menu
    CastorPopup {
        id: approvalPopup
        objectName: "chat_approval_popup"
        modal: false
        padding: Math.round(6 * Theme.uiScale)
        width: Math.round(256 * Theme.uiScale)
        transformOrigin: Item.BottomLeft

        ColumnLayout {
            width: parent.width
            spacing: Math.round(2 * Theme.uiScale)

            Repeater {
                model: chatPane.approvalPolicies
                delegate: Rectangle {
                    required property var modelData
                    readonly property bool isActive: String(agentBridge.approvalPolicy || "on-request") === modelData.id
                    objectName: "btn_approval_" + modelData.id
                    Accessible.role: Accessible.MenuItem
                    Accessible.name: modelData.label
                    Layout.fillWidth: true
                    implicitHeight: Math.round(42 * Theme.uiScale)
                    radius: Theme.radiusControl
                    color: isActive ? Theme.sidebarActiveBg : (polItemMa.containsMouse ? Theme.sidebarHover : "transparent")

                    RowLayout {
                        anchors.fill: parent; anchors.leftMargin: Math.round(9 * Theme.uiScale); anchors.rightMargin: Math.round(9 * Theme.uiScale)
                        spacing: Math.round(8 * Theme.uiScale)
                        VectorIcon { Layout.preferredWidth: Math.round(14 * Theme.uiScale); Layout.preferredHeight: Math.round(14 * Theme.uiScale); name: modelData.icon; color: chatPane.approvalColor(modelData.id) }
                        ColumnLayout {
                            Layout.fillWidth: true; spacing: 1
                            Text { text: modelData.label; font.family: Theme.uiFont; font.pixelSize: Theme.fontSm; font.weight: isActive ? Font.Bold : Font.Normal; color: Theme.textPrimary; renderType: Text.NativeRendering }
                            Text { Layout.fillWidth: true; text: modelData.desc; font.family: Theme.uiFont; font.pixelSize: Math.max(9, Theme.fontXs - 1); color: Theme.textMuted; elide: Text.ElideRight; renderType: Text.NativeRendering }
                        }
                        VectorIcon { visible: isActive; Layout.preferredWidth: Math.round(13 * Theme.uiScale); Layout.preferredHeight: Math.round(13 * Theme.uiScale); name: "check"; color: Theme.accent }
                    }

                    MouseArea {
                        id: polItemMa; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
                        onClicked: { agentBridge.approvalPolicy = modelData.id; approvalPopup.close() }
                    }
                }
            }
        }
    }

    ModelPickerPopover { id: modelPickerPopover }
}
