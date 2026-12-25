import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Single chat transcript row bound directly to ChatMessageModel roles.
// User prompts render as left-aligned borderless pills (max 86% measure);
// assistant turns open with a quiet model meta header and bare steps over canvas.
Item {
    id: rowRoot
    required property int index
    required property var messageSeq
    required property string role
    required property string text
    required property string traceText
    required property string traceDuration
    required property string reasoningText
    required property bool hasReasoning
    required property var notices
    required property var toolCalls
    required property var committedModel
    required property var tailModel
    required property var tailBlocks
    required property bool streaming

    property int sidePad: Math.round(24 * Theme.uiScale)
    property int maxMeasure: Math.round(740 * Theme.uiScale)
    property string providerId: ""
    signal runInTerminalRequested(string commandText)

    readonly property var vendorInfo: Theme.vendorMeta(providerId.length > 0 ? providerId : agentBridge.activeProvider)
    readonly property string modelLabel: (agentBridge.activeModelDisplayName && agentBridge.activeModelDisplayName.length > 0)
        ? agentBridge.activeModelDisplayName
        : String(agentBridge.activeModel || "")
    readonly property double msgSeq: Number(messageSeq || 0)
    readonly property bool isUser: role === "user"
    readonly property string rawText: text || ""
    readonly property bool hasRealReasoning: Boolean(hasReasoning && reasoningText && reasoningText.length > 0)
    readonly property bool hasNotices: Boolean(notices && notices.length > 0)
    readonly property bool hasTools: Boolean(toolCalls && toolCalls.length > 0)
    readonly property bool hasCommitted: Boolean(committedModel && committedModel.count > 0)
    readonly property bool hasTail: Boolean((tailModel && tailModel.count > 0) || (tailBlocks && tailBlocks.length > 0))
    readonly property bool hasBody: hasCommitted || hasTail
    readonly property int effectiveSidePad: (width > 0 && width < Math.round(160 * Theme.uiScale))
        ? Math.round(14 * Theme.uiScale)
        : sidePad
    readonly property int maxUserBubbleW: Math.max(Math.min(msgCol.width, Math.round(140 * Theme.uiScale)),
                                                   Math.round(msgCol.width * 0.86))
    readonly property int userPadH: Math.round(16 * Theme.uiScale)
    readonly property int userPadV: Math.round(10 * Theme.uiScale)
    readonly property int maxUserTextW: Math.max(60, maxUserBubbleW - userPadH * 2)
    readonly property int collapsedUserTextH: Math.round(Theme.chatFontSize * 1.48 * 8)
    readonly property bool isLongUserPrompt: isUser && (rawText.length > 600 || rawText.split("\n").length > 8)

    property bool traceExpanded: false
    property bool userPromptExpanded: false
    property bool copied: false
    property bool userCopied: false

    implicitHeight: msgCol.implicitHeight

    Timer {
        id: copyResetTimer
        interval: 1400
        onTriggered: rowRoot.copied = false
    }

    Timer {
        id: userCopyResetTimer
        interval: 1400
        onTriggered: rowRoot.userCopied = false
    }

    HoverHandler {
        id: userRowHover
        enabled: rowRoot.isUser
    }

    // Off-screen unwrapped probe measures intrinsic width for shrink-to-fit user bubbles.
    Text {
        id: userWidthProbe
        visible: false
        text: rowRoot.isUser ? rowRoot.rawText : ""
        font.family: Theme.uiFont
        font.pixelSize: Theme.chatFontSize
        renderType: Text.NativeRendering
    }

    ColumnLayout {
        id: msgCol
        width: Math.max(40, Math.min(parent.width - rowRoot.effectiveSidePad * 2, rowRoot.maxMeasure))
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: Math.round(8 * Theme.uiScale)

        // Quiet Google AI Studio assistant meta header line (ProviderIcon + Model · duration + live dot)
        RowLayout {
            visible: !rowRoot.isUser
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.maximumWidth: msgCol.width
            spacing: Math.round(6 * Theme.uiScale)

            VectorIcon {
                Layout.preferredWidth: Math.round(13 * Theme.uiScale)
                Layout.preferredHeight: Math.round(13 * Theme.uiScale)
                name: rowRoot.vendorInfo.icon
                color: rowRoot.vendorInfo.color
            }

            Text {
                text: rowRoot.modelLabel
                font.family: Theme.uiFont
                font.pixelSize: Theme.fontXs
                font.weight: Font.Medium
                color: Theme.textPrimary
                elide: Text.ElideRight
                renderType: Text.NativeRendering
            }

            Text {
                visible: Boolean(rowRoot.traceDuration && rowRoot.traceDuration.length > 0)
                text: "· " + (rowRoot.traceDuration || "")
                font.family: Theme.monoFont
                font.pixelSize: Math.max(10, Theme.fontXs - 1)
                color: Theme.textMuted
                renderType: Text.NativeRendering
            }

            Rectangle {
                id: streamingPulseDot
                visible: rowRoot.streaming
                readonly property int dotSz: Math.max(5, Math.round(6 * Theme.uiScale))
                Layout.preferredWidth: dotSz
                Layout.preferredHeight: dotSz
                radius: dotSz / 2
                color: Theme.statusGreen

                SequentialAnimation on opacity {
                    running: rowRoot.visible && rowRoot.streaming && !castorHeadlessCheck && Theme.motionScale > 0
                    loops: Animation.Infinite
                    NumberAnimation { from: 1.0; to: 0.35; duration: Math.round(Theme.motionShimmerMs * 0.45); easing.type: Easing.InOutSine }
                    NumberAnimation { from: 0.35; to: 1.0; duration: Math.round(Theme.motionShimmerMs * 0.45); easing.type: Easing.InOutSine }
                }
            }

            Item { Layout.fillWidth: true }
        }

        // Quiet collapsible reasoning disclosure (shimmer while active; bare directly on canvas)
        ColumnLayout {
            visible: !rowRoot.isUser && (rowRoot.hasRealReasoning || rowRoot.streaming)
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.maximumWidth: msgCol.width
            spacing: Math.round(4 * Theme.uiScale)

            Rectangle {
                objectName: "chat_trace_toggle_" + rowRoot.index
                Accessible.role: Accessible.Button
                Accessible.name: rowRoot.traceExpanded ? "Collapse reasoning" : "Expand reasoning"
                Layout.minimumWidth: 0
                Layout.maximumWidth: msgCol.width
                implicitWidth: reasonHeaderRow.implicitWidth + Math.round(12 * Theme.uiScale)
                implicitHeight: Math.round(24 * Theme.uiScale)
                radius: Theme.radiusControl
                color: (rowRoot.hasRealReasoning && reasonMa.containsMouse) ? Theme.sidebarHover : "transparent"

                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                RowLayout {
                    id: reasonHeaderRow
                    anchors.verticalCenter: parent.verticalCenter
                    anchors.left: parent.left
                    anchors.leftMargin: Math.round(4 * Theme.uiScale)
                    spacing: Math.round(6 * Theme.uiScale)

                    VectorIcon {
                        Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                        name: "brain"
                        color: Theme.textMuted
                    }

                    CastorThinkingShimmer {
                        text: "推理"
                        active: rowRoot.streaming
                        pixelSize: Theme.fontSm
                        baseColor: Theme.textMuted
                        shimmerColor: Theme.textPrimary
                    }

                    Text {
                        visible: Boolean(rowRoot.traceDuration && rowRoot.traceDuration.length > 0)
                        text: rowRoot.traceDuration || ""
                        font.family: Theme.monoFont
                        font.pixelSize: Theme.fontXs
                        color: Theme.textReasoning
                        renderType: Text.NativeRendering
                    }

                    VectorIcon {
                        visible: rowRoot.hasRealReasoning
                        Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                        name: "chevronDown"
                        color: Theme.textMuted
                        rotation: rowRoot.traceExpanded ? 180 : 0
                        Behavior on rotation { NumberAnimation { duration: Theme.motionFastMs; easing.type: Easing.OutCubic } }
                    }
                }

                MouseArea {
                    id: reasonMa
                    anchors.fill: parent
                    enabled: rowRoot.hasRealReasoning
                    hoverEnabled: true
                    cursorShape: rowRoot.hasRealReasoning ? Qt.PointingHandCursor : Qt.ArrowCursor
                    onClicked: rowRoot.traceExpanded = !rowRoot.traceExpanded
                }
            }

            Item {
                visible: rowRoot.traceExpanded && rowRoot.hasRealReasoning
                Layout.fillWidth: true
                Layout.bottomMargin: Math.round(4 * Theme.uiScale)
                implicitHeight: reasoningEdit.implicitHeight

                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: 2
                    color: Theme.borderSoft
                }

                TextEdit {
                    id: reasoningEdit
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.leftMargin: Math.round(12 * Theme.uiScale)
                    anchors.rightMargin: Math.round(8 * Theme.uiScale)
                    readOnly: true
                    selectByMouse: true
                    activeFocusOnPress: false
                    persistentSelection: true
                    wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
                    text: rowRoot.reasoningText || ""
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textReasoning
                    selectionColor: Theme.accentSelection
                    selectedTextColor: Theme.textPrimary
                    renderType: Text.NativeRendering

                    TranscriptUnit.messageSeq: (rowRoot.traceExpanded && rowRoot.hasRealReasoning) ? rowRoot.msgSeq : 0
                    TranscriptUnit.unitId: 100
                    TranscriptUnit.sub: 0
                    TranscriptUnit.role: TranscriptUnit.Text
                    TranscriptUnit.pieceKind: TranscriptUnit.Prose
                    TranscriptUnit.exportText: rowRoot.reasoningText || ""
                    TranscriptUnit.textItem: reasoningEdit
                }
            }
        }

        // Restrained warning/error/info notice pills (compaction, model reroute, retries, config warnings)
        ColumnLayout {
            visible: !rowRoot.isUser && rowRoot.hasNotices
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.maximumWidth: msgCol.width
            spacing: Math.round(4 * Theme.uiScale)

            Repeater {
                model: rowRoot.notices || []
                delegate: Rectangle {
                    id: noticeCard
                    required property var modelData
                    required property int index
                    readonly property string severity: (modelData && modelData.severity) ? String(modelData.severity) : "info"
                    readonly property bool isError: severity === "error"
                    readonly property bool isWarning: severity === "warning"
                    readonly property bool willRetry: Boolean(modelData && modelData.willRetry)
                    readonly property color accentColor: isError
                        ? Theme.calloutDangerAccent
                        : (isWarning ? Theme.calloutWarningAccent : Theme.calloutNoteAccent)

                    readonly property bool isUnitSelected: TranscriptUnit.selected
                    objectName: "chat_notice_" + rowRoot.index + "_" + index
                    Layout.fillWidth: true
                    implicitHeight: noticeText.implicitHeight + Math.round(12 * Theme.uiScale)
                    radius: Theme.radiusControl
                    color: isUnitSelected
                        ? Theme.accentSelection
                        : ((isError || isWarning) ? Theme.calloutBg : Theme.centerSubtleBg)
                    border.width: 1
                    border.color: isUnitSelected
                        ? Theme.linkColor
                        : ((isError || isWarning) ? Theme.border : Theme.borderSoft)

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }
                    Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }

                    TranscriptUnit.messageSeq: !rowRoot.isUser ? rowRoot.msgSeq : 0
                    TranscriptUnit.unitId: 200 + noticeCard.index
                    TranscriptUnit.sub: 0
                    TranscriptUnit.role: TranscriptUnit.Atomic
                    TranscriptUnit.pieceKind: TranscriptUnit.AtomicCard
                    TranscriptUnit.exportText: noticeText.text

                    Rectangle {
                        width: 2
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.margins: Math.round(4 * Theme.uiScale)
                        radius: 1
                        color: noticeCard.accentColor
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Math.round(12 * Theme.uiScale)
                        anchors.rightMargin: Math.round(10 * Theme.uiScale)
                        spacing: Math.round(6 * Theme.uiScale)

                        Text {
                            id: noticeText
                            Layout.fillWidth: true
                            text: (noticeCard.modelData && noticeCard.modelData.text)
                                ? String(noticeCard.modelData.text)
                                : ""
                            wrapMode: Text.Wrap
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: noticeCard.isError
                                ? Theme.calloutDangerAccent
                                : (noticeCard.isWarning ? Theme.textPrimary : Theme.textMuted)
                            renderType: Text.NativeRendering
                        }

                        Text {
                            visible: noticeCard.willRetry
                            text: "重试中"
                            font.family: Theme.uiFont
                            font.pixelSize: Theme.fontXs
                            color: Theme.calloutWarningAccent
                            renderType: Text.NativeRendering
                        }
                    }
                }
            }
        }

        // Collapsible Codex/agent tool-call timeline (command, file change, MCP, search)
        ChatToolCallList {
            visible: !rowRoot.isUser && rowRoot.hasTools
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.maximumWidth: msgCol.width
            rowIndex: rowRoot.index
            messageSeq: rowRoot.isUser ? 0 : rowRoot.msgSeq
            toolCalls: rowRoot.toolCalls
        }

        // Left-aligned borderless user bubble (max 86% measure, fold long prompts, hover copy)
        ColumnLayout {
            visible: rowRoot.isUser
            Layout.alignment: Qt.AlignLeft
            spacing: Math.round(4 * Theme.uiScale)

            Rectangle {
                id: userBubble
                Layout.alignment: Qt.AlignLeft
                readonly property int fittedTextW: Math.min(rowRoot.maxUserTextW, Math.ceil(userWidthProbe.implicitWidth) + 2)
                readonly property bool isFolded: rowRoot.isLongUserPrompt && !rowRoot.userPromptExpanded
                readonly property int textDisplayH: isFolded
                    ? Math.min(userBody.implicitHeight, rowRoot.collapsedUserTextH)
                    : userBody.implicitHeight
                implicitWidth: Math.min(rowRoot.maxUserBubbleW, Math.max(Math.round(36 * Theme.uiScale), fittedTextW + rowRoot.userPadH * 2))
                implicitHeight: textDisplayH + rowRoot.userPadV * 2 + (rowRoot.isLongUserPrompt ? Math.round(24 * Theme.uiScale) : 0)
                radius: Theme.radiusComposer
                color: Theme.userBubbleBg
                border.width: 0
                clip: true

                Item {
                    id: userBodyClip
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.leftMargin: rowRoot.userPadH
                    anchors.rightMargin: rowRoot.userPadH
                    anchors.topMargin: rowRoot.userPadV
                    height: userBubble.textDisplayH
                    clip: true

                    TextEdit {
                        id: userBody
                        width: parent.width
                        readOnly: true
                        selectByMouse: true
                        activeFocusOnPress: false
                        persistentSelection: true
                        wrapMode: TextEdit.WrapAtWordBoundaryOrAnywhere
                        text: rowRoot.rawText
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.chatFontSize
                        color: Theme.textPrimary
                        renderType: Text.NativeRendering
                        selectionColor: Theme.accentSelection
                        selectedTextColor: Theme.textPrimary

                        TranscriptUnit.messageSeq: rowRoot.isUser ? rowRoot.msgSeq : 0
                        TranscriptUnit.unitId: 1000
                        TranscriptUnit.sub: 0
                        TranscriptUnit.role: TranscriptUnit.Text
                        TranscriptUnit.pieceKind: TranscriptUnit.Prose
                        TranscriptUnit.exportText: rowRoot.rawText
                        TranscriptUnit.textItem: userBody
                        TranscriptUnit.clipContainer: userBodyClip
                    }
                }

                Rectangle {
                    id: userFoldBtn
                    visible: rowRoot.isLongUserPrompt
                    objectName: "btn_toggle_user_prompt_" + rowRoot.index
                    Accessible.role: Accessible.Button
                    Accessible.name: rowRoot.userPromptExpanded ? "Collapse Prompt" : "Expand Prompt"
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.rightMargin: Math.round(8 * Theme.uiScale)
                    anchors.bottomMargin: Math.round(6 * Theme.uiScale)
                    implicitWidth: userFoldLabel.implicitWidth + Math.round(12 * Theme.uiScale)
                    implicitHeight: Math.round(20 * Theme.uiScale)
                    radius: Theme.radiusSm
                    color: userFoldMa.containsMouse ? Theme.btnHover : "transparent"

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    Text {
                        id: userFoldLabel
                        anchors.centerIn: parent
                        text: rowRoot.userPromptExpanded ? "收起" : "展开"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        font.weight: Font.Medium
                        color: Theme.linkColor
                        renderType: Text.NativeRendering
                    }

                    MouseArea {
                        id: userFoldMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: rowRoot.userPromptExpanded = !rowRoot.userPromptExpanded
                    }
                }
            }

            RowLayout {
                Layout.alignment: Qt.AlignLeft
                spacing: Math.round(4 * Theme.uiScale)
                opacity: (userRowHover.hovered || userCopyBtn.hoveredOrCopied) ? 1.0 : 0.0
                Behavior on opacity { NumberAnimation { duration: Theme.motionFastMs; easing.type: Easing.OutCubic } }

                CastorIconButton {
                    id: userCopyBtn
                    readonly property bool hoveredOrCopied: rowRoot.userCopied
                    objectName: "btn_copy_user_" + rowRoot.index
                    accessibleName: "Copy Prompt"
                    tooltipText: rowRoot.userCopied ? "已复制" : "复制"
                    iconName: rowRoot.userCopied ? "check" : "copy"
                    iconSize: Math.round(12 * Theme.uiScale)
                    implicitWidth: Math.round(22 * Theme.uiScale)
                    implicitHeight: Math.round(22 * Theme.uiScale)
                    onClicked: {
                        agentBridge.copyToClipboard(rowRoot.rawText)
                        rowRoot.userCopied = true
                        userCopyResetTimer.restart()
                    }
                }
            }
        }

        // Committed display units stay mounted seamlessly across streaming and finalized states
        ColumnLayout {
            visible: !rowRoot.isUser && rowRoot.hasCommitted
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.maximumWidth: msgCol.width
            spacing: Math.round(8 * Theme.uiScale)

            Repeater {
                model: rowRoot.isUser ? null : rowRoot.committedModel
                delegate: MarkdownBlockView {
                    required property var blockData
                    required property int index
                    block: blockData
                    blockIndex: index
                    messageSeq: rowRoot.msgSeq
                    compact: true
                    animateEntrance: rowRoot.streaming
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.maximumWidth: msgCol.width
                    Layout.preferredHeight: implicitHeight
                    onRunInTerminalRequested: function(cmd) { rowRoot.runInTerminalRequested(cmd) }
                }
            }
        }

        // Live streaming tail display units update in place via tailModel (zero delegate teardown)
        ColumnLayout {
            visible: !rowRoot.isUser && rowRoot.streaming && rowRoot.hasTail
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.maximumWidth: msgCol.width
            spacing: Math.round(8 * Theme.uiScale)

            Repeater {
                model: (!rowRoot.isUser && rowRoot.streaming) ? rowRoot.tailModel : null
                delegate: MarkdownBlockView {
                    required property var blockData
                    required property int index
                    block: blockData
                    blockIndex: index
                    messageSeq: rowRoot.msgSeq
                    compact: true
                    animateEntrance: rowRoot.streaming
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.maximumWidth: msgCol.width
                    Layout.preferredHeight: implicitHeight
                    onRunInTerminalRequested: function(cmd) { rowRoot.runInTerminalRequested(cmd) }
                }
            }
        }

        // Minimal assistant footer (Copy + clean seconds duration)
        RowLayout {
            visible: !rowRoot.isUser && !rowRoot.streaming && (rowRoot.hasBody || rowRoot.hasTools || rowRoot.hasNotices)
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.maximumWidth: msgCol.width
            spacing: Math.round(8 * Theme.uiScale)

            CastorIconButton {
                objectName: "btn_copy_msg_" + rowRoot.index
                accessibleName: "Copy Message"
                tooltipText: rowRoot.copied ? "已复制" : "复制回复"
                iconName: rowRoot.copied ? "check" : "copy"
                iconSize: Math.round(12 * Theme.uiScale)
                implicitWidth: Math.round(24 * Theme.uiScale)
                implicitHeight: Math.round(24 * Theme.uiScale)
                onClicked: {
                    agentBridge.copyToClipboard(rowRoot.rawText)
                    rowRoot.copied = true
                    copyResetTimer.restart()
                }
            }

            Text {
                visible: Boolean(rowRoot.traceDuration && rowRoot.traceDuration.length > 0)
                text: rowRoot.traceDuration || ""
                font.family: Theme.monoFont
                font.pixelSize: Theme.fontXs
                color: Theme.textMuted
                renderType: Text.NativeRendering
            }

            Item { Layout.fillWidth: true }
        }
    }
}
