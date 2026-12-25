import QtQuick
import QtQuick.Layouts
import Castor 1.0

// Non-virtualized Markdown block list forwarding display units to MarkdownBlockView.
ColumnLayout {
    id: root
    property real messageSeq: 0
    property var blocks: []
    property bool compact: false
    signal runInTerminalRequested(string commandText)

    spacing: Math.round((compact
        ? (markdownStyle ? markdownStyle.blockSpacingChat : 6)
        : (markdownStyle ? markdownStyle.blockSpacingDoc : 10)) * Theme.uiScale)

    Repeater {
        model: root.blocks || []
        delegate: MarkdownBlockView {
            required property var modelData
            required property int index
            block: modelData
            blockIndex: index
            messageSeq: root.messageSeq
            compact: root.compact
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
            onRunInTerminalRequested: function(cmd) { root.runInTerminalRequested(cmd) }
        }
    }
}
