import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Virtualized memory-mapped code editor powered by TreeSitterHighlighter and WinDirWatcher.
Rectangle {
    id: viewer
    property string paneId: ""
    property string filePath: ""
    property string zoomCategory: "code"
    property real codeScale: Theme.codeScale
    property bool isActivePane: true
    property int cornerActionsInset: 0
    property var contextMenuHost: null
    signal paneActivated()

    property int pendingFocusLine: -1
    property int pendingFocusColumn: -1
    property string _syncedPaneId: ""

    readonly property int codePixelSize: Theme.codeFontSize
    readonly property int lineHeightPx: Math.max(15, Math.round(codePixelSize * 1.55))
    readonly property font editorFont: layoutStore.codeEditorFont(viewer.codePixelSize)
    readonly property int gutterWidth: Math.ceil(gutterMetrics.width) + Math.round(22 * Theme.uiScale)
    readonly property bool isDirty: codeDoc.dirty
    readonly property string displayFileName: {
        if (!filePath || filePath.length === 0) return ""
        const normalized = filePath.replace(/\\/g, "/")
        const idx = normalized.lastIndexOf("/")
        return idx >= 0 ? normalized.slice(idx + 1) : normalized
    }

    color: Theme.centerBg

    onActiveFocusChanged: if (activeFocus) paneActivated()

    PointHandler {
        acceptedButtons: Qt.LeftButton | Qt.RightButton
        onActiveChanged: if (active) viewer.paneActivated()
    }

    function formatSize(bytes) {
        if (bytes < 1024) return bytes + " B"
        if (bytes < 1024 * 1024) return (bytes / 1024).toFixed(1) + " KB"
        return (bytes / (1024 * 1024)).toFixed(2) + " MB"
    }

    function applyThemePalette() {
        codeDoc.setPalette({
            text: Theme.codeText.toString(),
            keyword: Theme.syntaxKeyword.toString(),
            type: Theme.syntaxType.toString(),
            string: Theme.syntaxString.toString(),
            number: Theme.syntaxNumber.toString(),
            comment: Theme.syntaxComment.toString(),
            function: Theme.syntaxFunction.toString(),
            operator: Theme.syntaxOperator.toString(),
            property: Theme.syntaxProperty.toString(),
            constant: Theme.syntaxNumber.toString(),
            punctuation: Theme.textSecondary.toString()
        })
    }

    function syncDirtyToTab() {
        if (_syncedPaneId.length > 0 && _syncedPaneId !== paneId) {
            layoutStore.setTabDirty(_syncedPaneId, false)
        }
        _syncedPaneId = paneId
        if (paneId && paneId.length > 0) {
            layoutStore.setTabDirty(paneId, codeDoc.dirty)
        }
    }

    function saveDocument() {
        return codeDoc.save(false)
    }

    function discardEdits() {
        codeDoc.reload()
    }

    function focusLine(lineIndex, column) {
        if (codeDoc.isBinary || lineIndex < 0 || lineIndex >= codeDoc.lineCount) return
        const targetCol = Math.max(0, column === undefined ? 0 : column)
        pendingFocusLine = lineIndex
        pendingFocusColumn = targetCol
        codeList.positionViewAtIndex(lineIndex, ListView.Contain)
        const item = codeList.itemAtIndex(lineIndex)
        if (item && item.focusEditor) {
            pendingFocusLine = -1
            pendingFocusColumn = -1
            Qt.callLater(function() {
                if (item && item.focusEditor) {
                    item.focusEditor(targetCol)
                }
            })
        }
    }

    function scrollToLine(line, col) {
        codeDoc.scrollToLine(line, col || 0)
    }

    function reload() {
        pendingFocusLine = -1
        pendingFocusColumn = -1
        if (filePath && filePath.length > 0) {
            codeDoc.openFile(filePath)
        } else {
            codeDoc.openFile("")
        }
    }

    onFilePathChanged: reload()
    onPaneIdChanged: syncDirtyToTab()

    Component.onCompleted: {
        applyThemePalette()
        reload()
        syncDirtyToTab()
    }

    Component.onDestruction: {
        if (_syncedPaneId.length > 0) {
            layoutStore.setTabDirty(_syncedPaneId, false)
        }
    }

    Connections {
        target: Theme
        function onSkinChanged() { viewer.applyThemePalette() }
    }

    CodeDocumentModel {
        id: codeDoc
        onDirtyChanged: viewer.syncDirtyToTab()
        onScrollRequested: function(lineIndex, column) {
            codeList.positionViewAtIndex(lineIndex, ListView.Center)
            highlightTimer.restart()
        }
    }

    Timer {
        id: highlightTimer
        interval: 1800
        repeat: false
        onTriggered: codeDoc.clearHighlightLine()
    }

    Shortcut {
        sequence: StandardKey.Save
        enabled: viewer.visible && viewer.isActivePane && !codeDoc.isBinary && codeDoc.dirty
        onActivated: codeDoc.save(false)
    }

    TextMetrics {
        id: gutterMetrics
        font: viewer.editorFont
        text: String(Math.max(999, codeDoc.lineCount))
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Compact top toolbar displaying file metadata and save/reload actions.
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.paneHeaderHeight
            color: Theme.codeHeaderBg

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale) + viewer.cornerActionsInset
                spacing: Math.round(8 * Theme.uiScale)

                Rectangle {
                    radius: Theme.radiusControl
                    color: Theme.accentSoft
                    implicitHeight: Math.round(20 * Theme.uiScale)
                    implicitWidth: langLabel.implicitWidth + Math.round(12 * Theme.uiScale)

                    Text {
                        id: langLabel
                        anchors.centerIn: parent
                        text: (codeDoc.languageId || "text").toUpperCase()
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontXs
                        font.weight: Font.Medium
                        color: Theme.accent
                        renderType: Text.NativeRendering
                    }
                }

                Text {
                    text: codeDoc.isBinary
                          ? viewer.formatSize(codeDoc.fileSizeBytes)
                          : (codeDoc.lineCount + " lines  " + viewer.formatSize(codeDoc.fileSizeBytes))
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textSecondary
                    renderType: Text.NativeRendering
                }

                Text {
                    visible: codeDoc.dirty
                    text: "Modified"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    font.weight: Font.Medium
                    color: Theme.calloutWarningAccent
                    renderType: Text.NativeRendering
                }

                Item { Layout.fillWidth: true }

                CastorButton {
                    objectName: "code_viewer_save_btn"
                    accessibleName: "Save File"
                    text: "Save"
                    iconName: "check"
                    variant: codeDoc.dirty ? "accent" : "surface"
                    visible: !codeDoc.isBinary
                    onClicked: codeDoc.save(false)
                }

                CastorIconButton {
                    objectName: "code_viewer_reload_btn"
                    accessibleName: "Reload File"
                    iconName: "refresh"
                    onClicked: codeDoc.reload()
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.border
            }
        }

        // Compact error and external-conflict banner displayed when save or watcher reports an issue.
        Rectangle {
            id: errorBanner
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(30 * Theme.uiScale)
            visible: codeDoc.errorMessage.length > 0
            color: Theme.centerSubtleBg

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: Math.round(8 * Theme.uiScale)

                Rectangle {
                    Layout.preferredWidth: 3
                    Layout.fillHeight: true
                    Layout.topMargin: 5
                    Layout.bottomMargin: 5
                    radius: 1
                    color: Theme.calloutDangerAccent
                }

                Text {
                    Layout.fillWidth: true
                    text: codeDoc.errorMessage
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textPrimary
                    elide: Text.ElideRight
                    renderType: Text.NativeRendering
                }

                CastorButton {
                    objectName: "code_viewer_force_save_btn"
                    accessibleName: "Force Save File"
                    text: "Force Save"
                    variant: "accent"
                    visible: codeDoc.externalConflict
                    onClicked: codeDoc.save(true)
                }

                CastorIconButton {
                    objectName: "code_viewer_dismiss_error_btn"
                    accessibleName: "Dismiss Error"
                    iconName: "close"
                    onClicked: codeDoc.clearError()
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.border
            }
        }

        // Code surface hosting virtualized lines or a binary placeholder.
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            Rectangle {
                anchors.fill: parent
                color: Theme.centerBg
                visible: codeDoc.isBinary

                ColumnLayout {
                    anchors.centerIn: parent
                    spacing: Math.round(8 * Theme.uiScale)

                    VectorIcon {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.preferredWidth: Math.round(28 * Theme.uiScale)
                        Layout.preferredHeight: Math.round(28 * Theme.uiScale)
                        name: "doc"
                        color: Theme.textMuted
                    }

                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        text: "Binary file (" + viewer.formatSize(codeDoc.fileSizeBytes) + ")"
                        font.family: Theme.uiFont
                        font.pixelSize: Theme.fontSm
                        color: Theme.textSecondary
                        renderType: Text.NativeRendering
                    }
                }
            }

            ListView {
                id: codeList
                objectName: "code_viewer_list"
                anchors.fill: parent
                visible: !codeDoc.isBinary
                clip: true
                model: codeDoc
                cacheBuffer: 240
                boundsBehavior: Flickable.StopAtBounds
                flickDeceleration: 3600
                maximumFlickVelocity: 3200

                ScrollBar.vertical: CastorScrollBar {}

                ScrollBar.horizontal: CastorScrollBar {}

                TapHandler {
                    acceptedButtons: Qt.RightButton
                    onTapped: function(eventPoint) {
                        if (!viewer.contextMenuHost) return
                        const localPt = codeList.mapFromItem(null, eventPoint.scenePosition.x, eventPoint.scenePosition.y)
                        const path = viewer.filePath || ""
                        viewer.contextMenuHost.openContextMenu(codeList, localPt.x, localPt.y, [
                            { id: "code_save", label: "保存文件", icon: "check", shortcut: "Ctrl+S", enabled: codeDoc.dirty, action: function() { codeDoc.save(false) } },
                            { id: "code_reload", label: "重新加载", icon: "refresh", action: function() { codeDoc.reload() } },
                            { separator: true },
                            { id: "code_copy_path", label: "复制文件路径", icon: "copy", enabled: path.length > 0, action: function() { agentBridge.copyToClipboard(path) } },
                            { separator: true },
                            { id: "code_split_right", label: "向右拆分", icon: "splitV", shortcut: "Ctrl+Shift+D", action: function() { viewer.contextMenuHost.splitTabRight(viewer.paneId) } },
                            { id: "code_split_down", label: "向下拆分", icon: "splitH", shortcut: "Alt+Shift+D", action: function() { viewer.contextMenuHost.splitTabDown(viewer.paneId) } },
                            { separator: true },
                            { id: "code_close", label: "关闭选项卡", icon: "close", shortcut: "Ctrl+W", danger: true, action: function() { viewer.contextMenuHost.requestCloseTab(viewer.paneId) } }
                        ])
                    }
                }

                delegate: Rectangle {
                    id: codeRow
                    required property int index
                    required property int lineNumber
                    required property string rawText
                    required property string highlightedHtml
                    required property bool isHighlightedLine

                    function focusEditor(col) {
                        lineInput.forceActiveFocus()
                        lineInput.cursorPosition = Math.max(0, Math.min(col, lineInput.text.length))
                    }

                    onRawTextChanged: {
                        if (lineInput.text !== codeRow.rawText) {
                            lineInput.text = codeRow.rawText
                        }
                    }

                    Component.onCompleted: {
                        lineInput.text = codeRow.rawText
                        if (viewer.pendingFocusLine === codeRow.index) {
                            const targetCol = viewer.pendingFocusColumn
                            viewer.pendingFocusLine = -1
                            viewer.pendingFocusColumn = -1
                            Qt.callLater(function() { codeRow.focusEditor(targetCol) })
                        }
                    }

                    width: Math.max(
                        codeList.width,
                        Math.max(codeTextItem.implicitWidth, lineInput.contentWidth) + viewer.gutterWidth + Math.round(28 * Theme.uiScale)
                    )
                    height: viewer.lineHeightPx
                    color: (codeRow.isHighlightedLine || lineInput.activeFocus) ? Theme.lineHighlightBg : "transparent"

                    Rectangle {
                        width: viewer.gutterWidth
                        height: parent.height
                        color: Theme.gutterBg

                        Text {
                            anchors.right: parent.right
                            anchors.rightMargin: Math.round(10 * Theme.uiScale)
                            anchors.verticalCenter: parent.verticalCenter
                            text: codeRow.lineNumber
                            font: viewer.editorFont
                            color: (codeRow.isHighlightedLine || lineInput.activeFocus) ? Theme.accent : Theme.gutterText
                            renderType: Text.NativeRendering
                        }

                        Rectangle {
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            anchors.right: parent.right
                            width: 1
                            color: Theme.borderSoft
                        }
                    }

                    Text {
                        id: codeTextItem
                        visible: !lineInput.activeFocus
                        anchors.left: parent.left
                        anchors.leftMargin: viewer.gutterWidth + Math.round(12 * Theme.uiScale)
                        anchors.verticalCenter: parent.verticalCenter
                        textFormat: Text.RichText
                        text: codeRow.highlightedHtml.length > 0 ? codeRow.highlightedHtml : " "
                        font: viewer.editorFont
                        color: Theme.codeText
                        renderType: Text.NativeRendering
                    }

                    TextInput {
                        id: lineInput
                        objectName: "code_line_input_" + codeRow.index
                        Accessible.name: "Line " + codeRow.lineNumber
                        visible: !codeDoc.isBinary
                        anchors.left: parent.left
                        anchors.leftMargin: viewer.gutterWidth + Math.round(12 * Theme.uiScale)
                        anchors.right: parent.right
                        anchors.rightMargin: Math.round(12 * Theme.uiScale)
                        anchors.verticalCenter: parent.verticalCenter
                        font: viewer.editorFont
                        color: lineInput.activeFocus ? Theme.codeText : "transparent"
                        cursorVisible: lineInput.activeFocus
                        selectionColor: Theme.accentSelection
                        selectedTextColor: Theme.textPrimary
                        selectByMouse: true
                        renderType: Text.NativeRendering
                        onTextEdited: codeDoc.setLineText(codeRow.index, text)
                        onActiveFocusChanged: if (activeFocus) viewer.paneActivated()
                        Keys.onUpPressed: function(event) {
                            if (codeRow.index > 0) {
                                viewer.focusLine(codeRow.index - 1, lineInput.cursorPosition)
                                event.accepted = true
                            }
                        }
                        Keys.onDownPressed: function(event) {
                            if (codeRow.index + 1 < codeDoc.lineCount) {
                                viewer.focusLine(codeRow.index + 1, lineInput.cursorPosition)
                                event.accepted = true
                            }
                        }
                        Keys.onReturnPressed: function(event) {
                            const nextLine = codeDoc.insertLineBreak(codeRow.index, lineInput.cursorPosition)
                            if (nextLine >= 0) {
                                viewer.focusLine(nextLine, 0)
                            }
                            event.accepted = true
                        }
                        Keys.onEnterPressed: function(event) {
                            const nextLine = codeDoc.insertLineBreak(codeRow.index, lineInput.cursorPosition)
                            if (nextLine >= 0) {
                                viewer.focusLine(nextLine, 0)
                            }
                            event.accepted = true
                        }
                        Keys.onPressed: function(event) {
                            if (event.key === Qt.Key_Backspace
                                    && lineInput.cursorPosition === 0
                                    && lineInput.selectionStart === lineInput.selectionEnd
                                    && codeRow.index > 0) {
                                const joinCol = codeDoc.joinWithPreviousLine(codeRow.index)
                                if (joinCol >= 0) {
                                    viewer.focusLine(codeRow.index - 1, joinCol)
                                    event.accepted = true
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
