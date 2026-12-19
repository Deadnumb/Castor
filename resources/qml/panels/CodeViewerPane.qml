import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"
import "../ui"

// Virtualized memory-mapped code viewer powered by TreeSitterHighlighter and WinDirWatcher.
Rectangle {
    id: viewer
    property string paneId: ""
    property string filePath: ""
    property string zoomCategory: "code"
    property real codeScale: Theme.codeScale
    property bool isActivePane: true

    readonly property int codePixelSize: Theme.codeFontSize
    readonly property int lineHeightPx: Math.max(15, Math.round(codePixelSize * 1.55))
    readonly property string monoFont: "Cascadia Mono"
    readonly property int gutterWidth: Math.ceil(gutterMetrics.width) + Math.round(22 * Theme.uiScale)

    color: Theme.centerBg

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

    function scrollToLine(line, col) {
        codeDoc.scrollToLine(line, col || 0)
    }

    function reload() {
        if (filePath && filePath.length > 0) {
            codeDoc.openFile(filePath)
        } else {
            codeDoc.openFile("")
        }
    }

    onFilePathChanged: reload()
    Component.onCompleted: {
        applyThemePalette()
        reload()
    }

    Connections {
        target: Theme
        function onSkinChanged() { viewer.applyThemePalette() }
    }

    CodeDocumentModel {
        id: codeDoc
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
        enabled: viewer.visible && viewer.isActivePane && codeDoc.editable && codeDoc.dirty
        onActivated: codeDoc.save(false)
    }

    TextMetrics {
        id: gutterMetrics
        font.family: viewer.monoFont
        font.pixelSize: viewer.codePixelSize
        text: String(Math.max(999, codeDoc.lineCount))
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Compact top toolbar displaying file metadata and edit/reload actions.
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Theme.paneHeaderHeight
            color: Theme.codeHeaderBg

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(10 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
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
                    objectName: "code_viewer_edit_btn"
                    accessibleName: codeDoc.editable ? "Finish Editing" : "Edit File"
                    text: codeDoc.editable ? "Read" : "Edit"
                    variant: codeDoc.editable ? "accent" : "ghost"
                    visible: !codeDoc.isBinary && codeDoc.lineCount >= 0
                    onClicked: codeDoc.editable = !codeDoc.editable
                }

                CastorButton {
                    objectName: "code_viewer_save_btn"
                    accessibleName: "Save File"
                    text: "Save"
                    iconName: "check"
                    variant: codeDoc.dirty ? "accent" : "surface"
                    visible: codeDoc.editable && !codeDoc.isBinary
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
                        width: Math.round(28 * Theme.uiScale)
                        height: Math.round(28 * Theme.uiScale)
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

                ScrollBar.vertical: ScrollBar {
                    policy: ScrollBar.AsNeeded
                    width: 6
                }

                ScrollBar.horizontal: ScrollBar {
                    policy: ScrollBar.AsNeeded
                    height: 6
                }

                delegate: Rectangle {
                    id: codeRow
                    required property int index
                    required property int lineNumber
                    required property string rawText
                    required property string highlightedHtml
                    required property bool isHighlightedLine

                    width: Math.max(codeList.width, codeTextItem.implicitWidth + viewer.gutterWidth + Math.round(28 * Theme.uiScale))
                    height: viewer.lineHeightPx
                    color: codeRow.isHighlightedLine ? Theme.lineHighlightBg : "transparent"

                    Rectangle {
                        width: viewer.gutterWidth
                        height: parent.height
                        color: Theme.gutterBg

                        Text {
                            anchors.right: parent.right
                            anchors.rightMargin: Math.round(10 * Theme.uiScale)
                            anchors.verticalCenter: parent.verticalCenter
                            text: codeRow.lineNumber
                            font.family: viewer.monoFont
                            font.pixelSize: viewer.codePixelSize
                            color: codeRow.isHighlightedLine ? Theme.accent : Theme.gutterText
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
                        visible: !codeDoc.editable
                        anchors.left: parent.left
                        anchors.leftMargin: viewer.gutterWidth + Math.round(12 * Theme.uiScale)
                        anchors.verticalCenter: parent.verticalCenter
                        textFormat: Text.RichText
                        text: codeRow.highlightedHtml.length > 0 ? codeRow.highlightedHtml : " "
                        font.family: viewer.monoFont
                        font.pixelSize: viewer.codePixelSize
                        color: Theme.codeText
                        renderType: Text.NativeRendering
                    }

                    TextInput {
                        objectName: "code_line_input_" + codeRow.index
                        Accessible.name: "Line " + codeRow.lineNumber
                        visible: codeDoc.editable
                        anchors.left: parent.left
                        anchors.leftMargin: viewer.gutterWidth + Math.round(12 * Theme.uiScale)
                        anchors.right: parent.right
                        anchors.rightMargin: Math.round(12 * Theme.uiScale)
                        anchors.verticalCenter: parent.verticalCenter
                        text: codeRow.rawText
                        font.family: viewer.monoFont
                        font.pixelSize: viewer.codePixelSize
                        color: Theme.codeText
                        selectionColor: Theme.accentSelection
                        selectedTextColor: Theme.textPrimary
                        selectByMouse: true
                        renderType: Text.NativeRendering
                        onTextEdited: codeDoc.setLineText(codeRow.index, text)
                    }
                }
            }
        }
    }
}
