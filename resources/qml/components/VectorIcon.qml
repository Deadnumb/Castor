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
        mipmap: true
        fillMode: Image.PreserveAspectFit
        // Fixed raster target decouples icon texture uploads from live uiScale zoom ticks.
        sourceSize: Qt.size(48, 48)
        source: root.name.length > 0
                ? ("image://castor-icon/" + root.name + "?c=" + encodeURIComponent(root.color.toString()) + "&s=" + root.strokeWidth)
                : ""
    }
}
