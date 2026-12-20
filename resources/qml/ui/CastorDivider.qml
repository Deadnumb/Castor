import QtQuick
import Castor 1.0

Rectangle {
    property bool vertical: false
    property bool darkSurface: false
    property bool soft: false
    implicitWidth: vertical ? 1 : 10
    implicitHeight: vertical ? 10 : 1
    color: darkSurface ? Theme.termDivider : (soft ? Theme.borderSoft : Theme.border)
}
