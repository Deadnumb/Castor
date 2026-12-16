import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Recursive binary split node: uses dynamic Loader URL to support arbitrary N-pane split trees in QML
Item {
    id: nodeRoot
    property var nodeData: ({})

    readonly property bool isSplit: nodeData && nodeData.type === "split"
    readonly property string paneKind: (!isSplit && nodeData && nodeData.kind) ? nodeData.kind : "terminal"
    readonly property string paneId: (!isSplit && nodeData && nodeData.id) ? nodeData.id : "pane"
    readonly property string paneTitle: (!isSplit && nodeData && nodeData.title) ? nodeData.title : ""

    Loader {
        id: branchLoader
        anchors.fill: parent
        sourceComponent: nodeRoot.isSplit ? splitComp : paneComp
    }

    Component {
        id: splitComp
        SplitView {
            id: sv
            anchors.fill: parent
            orientation: (nodeRoot.nodeData && nodeRoot.nodeData.orientation === "vertical")
                         ? Qt.Vertical
                         : Qt.Horizontal

            handle: Rectangle {
                implicitWidth: sv.orientation === Qt.Horizontal ? 1 : 0
                implicitHeight: sv.orientation === Qt.Vertical ? 1 : 0
                color: SplitHandle.pressed ? Theme.accent
                                           : (SplitHandle.hovered ? Theme.accent : Theme.splitterHairline)
            }

            Loader {
                id: firstChild
                source: "qrc:/qml/panels/SplitNodeView.qml"
                SplitView.preferredWidth: sv.orientation === Qt.Horizontal
                                          ? Math.max(180, sv.width * (nodeRoot.nodeData.ratio || 0.5))
                                          : sv.width
                SplitView.preferredHeight: sv.orientation === Qt.Vertical
                                           ? Math.max(140, sv.height * (nodeRoot.nodeData.ratio || 0.5))
                                           : sv.height
                SplitView.minimumWidth: 180
                SplitView.minimumHeight: 130
                onLoaded: if (item) item.nodeData = Qt.binding(function() { return nodeRoot.nodeData ? nodeRoot.nodeData.first : ({}) })
            }

            Loader {
                id: secondChild
                source: "qrc:/qml/panels/SplitNodeView.qml"
                SplitView.fillWidth: true
                SplitView.fillHeight: true
                SplitView.minimumWidth: 180
                SplitView.minimumHeight: 130
                onLoaded: if (item) item.nodeData = Qt.binding(function() { return nodeRoot.nodeData ? nodeRoot.nodeData.second : ({}) })
            }
        }
    }

    Component {
        id: paneComp
        Item {
            anchors.fill: parent

            Loader {
                anchors.fill: parent
                sourceComponent: {
                    if (nodeRoot.paneKind === "chat") return chatLeafComp
                    if (nodeRoot.paneKind === "markdown") return mdLeafComp
                    return termLeafComp
                }
            }

            Component {
                id: chatLeafComp
                AgentChatPane {
                    objectName: nodeRoot.paneId
                    paneId: nodeRoot.paneId
                    onSplitHorizontalRequested: layoutStore.splitPane(nodeRoot.paneId, "horizontal", "terminal")
                    onSplitVerticalRequested: layoutStore.splitPane(nodeRoot.paneId, "vertical", "terminal")
                    onCloseRequested: layoutStore.closePane(nodeRoot.paneId)
                }
            }

            Component {
                id: mdLeafComp
                MarkdownPane {
                    objectName: nodeRoot.paneId
                    paneId: nodeRoot.paneId
                    onSplitHorizontalRequested: layoutStore.splitPane(nodeRoot.paneId, "horizontal", "terminal")
                    onSplitVerticalRequested: layoutStore.splitPane(nodeRoot.paneId, "vertical", "terminal")
                    onCloseRequested: layoutStore.closePane(nodeRoot.paneId)
                }
            }

            Component {
                id: termLeafComp
                TerminalPane {
                    paneId: nodeRoot.paneId
                    paneTitle: nodeRoot.paneTitle
                    onSplitHorizontalRequested: layoutStore.splitPane(nodeRoot.paneId, "horizontal", "terminal")
                    onSplitVerticalRequested: layoutStore.splitPane(nodeRoot.paneId, "vertical", "terminal")
                    onCloseRequested: layoutStore.closePane(nodeRoot.paneId)
                }
            }
        }
    }
}
