import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Castor 1.0
import "../components"

// Standard accessible rounded input field with optional leading icon, prefix text, and clear button.
Rectangle {
    id: fieldRoot
    property alias text: input.text
    property alias placeholderText: input.placeholderText
    property string leadingIcon: ""
    property string leadingText: ""
    property string inputObjectName: ""
    property string accessibleName: placeholderText
    property bool clearable: true
    signal accepted()

    function focusInput() {
        input.forceActiveFocus()
    }

    implicitHeight: Math.round(34 * Theme.uiScale)
    radius: Theme.radiusControl
    color: Theme.inputBg
    border.width: 1
    border.color: input.activeFocus ? Theme.borderStrong : Theme.border

    Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: Math.round(10 * Theme.uiScale)
        anchors.rightMargin: Math.round(6 * Theme.uiScale)
        spacing: Math.round(7 * Theme.uiScale)

        VectorIcon {
            visible: fieldRoot.leadingIcon.length > 0
            Layout.preferredWidth: Math.round(14 * Theme.uiScale)
            Layout.preferredHeight: Math.round(14 * Theme.uiScale)
            name: fieldRoot.leadingIcon
            color: Theme.textMuted
        }

        Text {
            visible: fieldRoot.leadingText.length > 0
            text: fieldRoot.leadingText
            font.family: Theme.uiFont
            font.pixelSize: Theme.fontSm
            font.weight: Font.Medium
            color: Theme.textMuted
            renderType: Text.NativeRendering
        }

        TextField {
            id: input
            objectName: fieldRoot.inputObjectName.length > 0 ? fieldRoot.inputObjectName : (fieldRoot.objectName + "_input")
            Layout.fillWidth: true
            Layout.fillHeight: true
            placeholderTextColor: Theme.textMuted
            color: Theme.textPrimary
            font.family: Theme.uiFont
            font.pixelSize: Theme.fontSm
            verticalAlignment: TextInput.AlignVCenter
            leftPadding: 0
            rightPadding: 0
            topPadding: 0
            bottomPadding: 0
            selectionColor: Theme.accentSelection
            selectedTextColor: Theme.textPrimary
            background: Item {}
            Accessible.role: Accessible.EditableText
            Accessible.name: fieldRoot.accessibleName
            onAccepted: fieldRoot.accepted()
        }

        CastorIconButton {
            visible: fieldRoot.clearable && input.text.length > 0
            objectName: (fieldRoot.inputObjectName.length > 0 ? fieldRoot.inputObjectName : "field") + "_clear"
            accessibleName: "Clear Input"
            iconName: "close"
            iconSize: Math.round(10 * Theme.uiScale)
            implicitWidth: Math.round(20 * Theme.uiScale)
            implicitHeight: Math.round(20 * Theme.uiScale)
            onClicked: input.text = ""
        }
    }
}
