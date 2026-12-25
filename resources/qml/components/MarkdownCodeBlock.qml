import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Syntax-highlighted flat code card with quiet 30px header, shell run trigger, wrap toggle, and copy feedback.
Rectangle {
    id: codeCard
    property var block: null
    property real messageSeq: 0
    property int unitId: 1000
    property real categoryScale: 1.0
    property bool copied: false
    property bool wrapLines: false
    property bool expanded: false
    signal runInTerminalRequested(string commandText)

    readonly property font codeFont: layoutStore.codeEditorFont(codeCard.sf(Theme.fontCode))
    readonly property int maxCollapsedH: Math.round(440 * Theme.uiScale)
    readonly property int padH: Math.round(14 * Theme.uiScale)
    readonly property int padV: Math.round(12 * Theme.uiScale)
    readonly property int naturalContentH: Math.max(Math.round(28 * Theme.uiScale), codeText.implicitHeight + padV * 2)
    readonly property bool isOverflowing: naturalContentH > maxCollapsedH
    readonly property string rawLanguage: ((codeCard.block && codeCard.block.language) || "text").trim()
    readonly property bool isShellLang: {
        const lower = rawLanguage.toLowerCase()
        return lower === "bash" || lower === "sh" || lower === "shell" || lower === "zsh"
            || lower === "pwsh" || lower === "powershell" || lower === "cmd"
            || lower === "console" || lower === "terminal"
    }

    function extractRunnableCommand(raw) {
        const text = String(raw || "")
        const lines = text.split("\n")
        for (let i = 0; i < lines.length; ++i) {
            const trimmed = lines[i].trim()
            if (trimmed.length > 0 && !trimmed.startsWith("#")) {
                return trimmed
            }
        }
        return text.trim()
    }

    function sf(px) {
        return Math.max(9, Math.round(px * categoryScale))
    }

    implicitHeight: codeCol.implicitHeight
    radius: Theme.radiusCard
    color: Theme.codeCardBg
    border.width: 0
    clip: true

    Timer {
        id: resetTimer
        interval: 1400
        onTriggered: codeCard.copied = false
    }

    ColumnLayout {
        id: codeCol
        width: parent.width
        spacing: 0

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(30 * Theme.uiScale)
            color: "transparent"

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: codeCard.padH
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: Math.round(6 * Theme.uiScale)

                Text {
                    text: codeCard.rawLanguage
                    font.family: Theme.codeFont
                    font.pixelSize: codeCard.sf(Theme.fontXs)
                    font.weight: Font.Medium
                    color: Theme.textMuted
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                Rectangle {
                    id: runInTermBtn
                    visible: codeCard.isShellLang
                    objectName: "btn_run_code_in_terminal"
                    Accessible.role: Accessible.Button
                    Accessible.name: "Run in Terminal"
                    implicitWidth: runInTermRow.implicitWidth + Math.round(12 * Theme.uiScale)
                    implicitHeight: Math.round(22 * Theme.uiScale)
                    radius: Theme.radiusSm
                    color: runInTermMa.containsMouse ? Theme.btnHover : "transparent"

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    RowLayout {
                        id: runInTermRow
                        anchors.centerIn: parent
                        spacing: Math.round(4 * Theme.uiScale)

                        VectorIcon {
                            Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                            name: "play"
                            color: Theme.m3Primary
                        }

                        Text {
                            text: "在终端运行"
                            font.family: Theme.uiFont
                            font.pixelSize: Math.max(9, codeCard.sf(Theme.fontXs) - 1)
                            font.weight: Font.Medium
                            color: Theme.m3Primary
                            renderType: Text.NativeRendering
                        }
                    }

                    CastorTooltip {
                        visible: runInTermMa.containsMouse && !runInTermMa.pressed
                        text: "发送到终端运行"
                    }

                    MouseArea {
                        id: runInTermMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            const cmd = codeCard.extractRunnableCommand((codeCard.block && codeCard.block.rawCode) || "")
                            if (cmd.length > 0) {
                                codeCard.runInTerminalRequested(cmd)
                            }
                        }
                    }
                }

                Rectangle {
                    id: wrapToggleBtn
                    objectName: "btn_toggle_code_wrap"
                    Accessible.role: Accessible.Button
                    Accessible.name: "Toggle Code Wrap"
                    implicitWidth: wrapToggleLabel.implicitWidth + Math.round(12 * Theme.uiScale)
                    implicitHeight: Math.round(22 * Theme.uiScale)
                    radius: Theme.radiusSm
                    color: codeCard.wrapLines
                        ? Theme.m3SecondaryContainer
                        : (wrapMa.containsMouse ? Theme.btnHover : "transparent")

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    Text {
                        id: wrapToggleLabel
                        anchors.centerIn: parent
                        text: codeCard.wrapLines ? "已换行" : "换行"
                        font.family: Theme.uiFont
                        font.pixelSize: Math.max(9, codeCard.sf(Theme.fontXs) - 1)
                        font.weight: codeCard.wrapLines ? Font.Medium : Font.Normal
                        color: codeCard.wrapLines ? Theme.m3OnSecondaryContainer : Theme.textMuted
                        renderType: Text.NativeRendering
                    }

                    CastorTooltip {
                        visible: wrapMa.containsMouse && !wrapMa.pressed
                        text: codeCard.wrapLines ? "关闭自动换行" : "开启自动换行"
                    }

                    MouseArea {
                        id: wrapMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: codeCard.wrapLines = !codeCard.wrapLines
                    }
                }

                Rectangle {
                    id: copyCodeBtn
                    objectName: "btn_copy_code"
                    Accessible.role: Accessible.Button
                    Accessible.name: "Copy Code"
                    implicitWidth: copyCodeRow.implicitWidth + Math.round(10 * Theme.uiScale)
                    implicitHeight: Math.round(22 * Theme.uiScale)
                    radius: Theme.radiusSm
                    color: copyCodeMa.containsMouse ? Theme.btnHover : "transparent"

                    Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                    RowLayout {
                        id: copyCodeRow
                        anchors.centerIn: parent
                        spacing: Math.round(4 * Theme.uiScale)

                        VectorIcon {
                            Layout.preferredWidth: Math.round(12 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(12 * Theme.uiScale)
                            name: codeCard.copied ? "check" : "copy"
                            color: codeCard.copied ? Theme.statusGreen : Theme.textMuted
                        }

                        Text {
                            text: codeCard.copied ? "已复制" : "复制"
                            font.family: Theme.uiFont
                            font.pixelSize: Math.max(9, codeCard.sf(Theme.fontXs) - 1)
                            color: codeCard.copied ? Theme.statusGreen : Theme.textMuted
                            renderType: Text.NativeRendering
                        }
                    }

                    MouseArea {
                        id: copyCodeMa
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            agentBridge.copyToClipboard((codeCard.block && codeCard.block.rawCode) || "")
                            codeCard.copied = true
                            resetTimer.restart()
                        }
                    }
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.borderSoft
            }
        }

        Flickable {
            id: codeFlick
            readonly property bool canScrollV: contentHeight > height + 1
            readonly property bool canScrollH: !codeCard.wrapLines && contentWidth > width + 1
            Layout.fillWidth: true
            Layout.preferredHeight: codeCard.expanded
                ? codeCard.naturalContentH
                : Math.min(codeCard.maxCollapsedH, codeCard.naturalContentH)
            contentWidth: codeCard.wrapLines
                ? width
                : Math.max(width, codeText.implicitWidth + codeCard.padH * 2)
            contentHeight: codeCard.naturalContentH
            clip: true
            interactive: false
            flickableDirection: canScrollV ? Flickable.VerticalFlick : Flickable.HorizontalFlick
            boundsBehavior: Flickable.StopAtBounds

            ScrollBar.horizontal: CastorScrollBar {}
            ScrollBar.vertical: CastorScrollBar {}

            WheelHandler {
                enabled: codeFlick.canScrollH || codeFlick.canScrollV
                target: null
                blocking: false
                acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
                onWheel: function(event) {
                    const hasShift = Boolean(event.modifiers & Qt.ShiftModifier)
                    const dx = event.pixelDelta.x !== 0 ? event.pixelDelta.x : event.angleDelta.x
                    const dy = event.pixelDelta.y !== 0 ? event.pixelDelta.y : event.angleDelta.y
                    if (codeFlick.canScrollH && (hasShift || Math.abs(dx) > Math.abs(dy))) {
                        const rawDelta = hasShift && dy !== 0 ? dy : dx
                        const step = (event.pixelDelta.x !== 0 || (hasShift && event.pixelDelta.y !== 0))
                            ? rawDelta
                            : (rawDelta * 0.6)
                        const maxX = Math.max(0, codeFlick.contentWidth - codeFlick.width)
                        codeFlick.contentX = Math.max(0, Math.min(maxX, codeFlick.contentX - step))
                        event.accepted = true
                        return
                    }
                    if (codeFlick.canScrollV && dy !== 0) {
                        if ((dy > 0 && codeFlick.atYBeginning) || (dy < 0 && codeFlick.atYEnd)) {
                            event.accepted = false
                            return
                        }
                        const maxY = Math.max(0, codeFlick.contentHeight - codeFlick.height)
                        const stepY = event.pixelDelta.y !== 0 ? event.pixelDelta.y : (event.angleDelta.y * 0.55)
                        codeFlick.contentY = Math.max(0, Math.min(maxY, codeFlick.contentY - stepY))
                        event.accepted = true
                        return
                    }
                    event.accepted = false
                }
            }

            TextEdit {
                id: codeText
                x: codeCard.padH
                y: codeCard.padV
                width: codeCard.wrapLines
                    ? Math.max(20, codeFlick.width - codeCard.padH * 2)
                    : Math.max(codeFlick.width - codeCard.padH * 2, implicitWidth)
                readOnly: true
                selectByMouse: true
                activeFocusOnPress: false
                persistentSelection: true
                wrapMode: codeCard.wrapLines ? TextEdit.WrapAnywhere : TextEdit.NoWrap
                textFormat: TextEdit.RichText
                text: "<pre style=\"margin:0;white-space:" + (codeCard.wrapLines ? "pre-wrap" : "pre") + ";line-height:" + (markdownStyle ? markdownStyle.codeLineHeightPercent : 152) + "%;\">" + ((codeCard.block && codeCard.block.html) || "") + "</pre>"
                font: codeCard.codeFont
                color: Theme.codeText
                selectionColor: Theme.accentSelection
                selectedTextColor: Theme.codeText
                renderType: Text.NativeRendering

                TranscriptUnit.messageSeq: codeCard.messageSeq
                TranscriptUnit.unitId: codeCard.unitId
                TranscriptUnit.sub: 0
                TranscriptUnit.role: TranscriptUnit.Text
                TranscriptUnit.pieceKind: TranscriptUnit.Code
                TranscriptUnit.exportText: (codeCard.block && codeCard.block.rawCode) || ""
                TranscriptUnit.codeLanguage: (codeCard.block && codeCard.block.language) || "text"
                TranscriptUnit.textItem: codeText
                TranscriptUnit.clipContainer: codeFlick
            }
        }

        Rectangle {
            visible: codeCard.isOverflowing
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(26 * Theme.uiScale)
            color: "transparent"

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: Theme.borderSoft
            }

            Rectangle {
                id: expandCodeBtn
                objectName: "btn_expand_code"
                Accessible.role: Accessible.Button
                Accessible.name: codeCard.expanded ? "Collapse Code" : "Expand Code"
                anchors.fill: parent
                color: expandMa.containsMouse ? Theme.btnHover : "transparent"

                Behavior on color { ColorAnimation { duration: Theme.motionInstantMs } }

                Text {
                    anchors.centerIn: parent
                    text: codeCard.expanded ? "收起代码" : "展开全部"
                    font.family: Theme.uiFont
                    font.pixelSize: Math.max(9, codeCard.sf(Theme.fontXs) - 1)
                    font.weight: Font.Medium
                    color: Theme.textSecondary
                    renderType: Text.NativeRendering
                }

                MouseArea {
                    id: expandMa
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: codeCard.expanded = !codeCard.expanded
                }
            }
        }
    }
}
