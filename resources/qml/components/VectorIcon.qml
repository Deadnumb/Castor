import QtQuick
import Castor 1.0

Item {
    id: root
    property string name: ""
    property color color: Theme.textSecondary
    property real strokeWidth: 1.65

    implicitWidth: 16
    implicitHeight: 16

    Image {
        anchors.fill: parent
        smooth: true
        mipmap: false
        fillMode: Image.PreserveAspectFit
        sourceSize: Qt.size(Math.max(16, Math.round(root.width * 2)), Math.max(16, Math.round(root.height * 2)))
        source: root.name.length > 0
                ? ("image://castor-icon/" + root.name + "?c=" + encodeURIComponent(root.color.toString()) + "&s=" + root.strokeWidth)
                : ""
    }
}
