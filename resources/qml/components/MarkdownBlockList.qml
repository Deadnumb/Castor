import QtQuick
import QtQuick.Layouts
import Castor 1.0

// Compact non-virtualized Markdown block list for inline chat turns.
ColumnLayout {
    id: root
    property var blocks: []
    property bool compact: false
    spacing: Math.round((compact ? 9 : 12) * Theme.uiScale)

    Repeater {
        model: root.blocks || []
        delegate: MarkdownBlockView {
            required property var modelData
            required property int index
            block: modelData
            blockIndex: index
            compact: root.compact
            Layout.fillWidth: true
            Layout.preferredHeight: implicitHeight
        }
    }
}
