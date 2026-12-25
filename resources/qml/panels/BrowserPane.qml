import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Embedded out-of-process CEF browser pane with compact M3 navigation bar and Bing search fallback.
Rectangle {
    id: browserPane
    objectName: "browser_pane_" + paneId
    color: Theme.centerBg

    property string paneId: "browser_pane"
    property string initialUrl: "https://www.bing.com"
    property string zoomCategory: "markdown"
    property bool isActivePane: false
    property var contextMenuHost: null

    signal titleUpdated(string title)
    signal paneActivated()

    onActiveFocusChanged: if (activeFocus) paneActivated()

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Compact 38px Material 3 navigation & search bar
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.round(38 * Theme.uiScale)
            color: Theme.centerBg

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Math.round(8 * Theme.uiScale)
                anchors.rightMargin: Math.round(8 * Theme.uiScale)
                spacing: Math.round(4 * Theme.uiScale)

                CastorIconButton {
                    objectName: "btn_browser_back_" + browserPane.paneId
                    accessibleName: "Browser Back"
                    tooltipText: "后退"
                    iconName: "back"
                    iconSize: Math.round(13 * Theme.uiScale)
                    implicitWidth: Math.round(28 * Theme.uiScale)
                    implicitHeight: Math.round(28 * Theme.uiScale)
                    enabled: surface.canGoBack
                    opacity: enabled ? 1.0 : 0.42
                    onClicked: surface.goBack()
                }

                CastorIconButton {
                    objectName: "btn_browser_forward_" + browserPane.paneId
                    accessibleName: "Browser Forward"
                    tooltipText: "前进"
                    iconName: "chevronRight"
                    iconSize: Math.round(13 * Theme.uiScale)
                    implicitWidth: Math.round(28 * Theme.uiScale)
                    implicitHeight: Math.round(28 * Theme.uiScale)
                    enabled: surface.canGoForward
                    opacity: enabled ? 1.0 : 0.42
                    onClicked: surface.goForward()
                }

                CastorIconButton {
                    objectName: "btn_browser_reload_" + browserPane.paneId
                    accessibleName: "Browser Reload"
                    tooltipText: "刷新"
                    iconName: "refresh"
                    iconSize: Math.round(13 * Theme.uiScale)
                    implicitWidth: Math.round(28 * Theme.uiScale)
                    implicitHeight: Math.round(28 * Theme.uiScale)
                    onClicked: surface.reload()
                }

                CastorTextField {
                    id: addressField
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.round(28 * Theme.uiScale)
                    inputObjectName: "browser_address_input_" + browserPane.paneId
                    accessibleName: "Browser Address Bar"
                    leadingIcon: "globe"
                    placeholderText: "输入网址或使用 Bing 搜索"
                    text: surface.url
                    onAccepted: {
                        surface.navigate(addressField.text)
                        surface.focusPage()
                    }
                }
            }

            // Subtle M3 loading indicator bar along the bottom hairline
            Rectangle {
                visible: surface.loading
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 2
                color: Theme.m3Primary
                opacity: 0.75
            }

            CastorDivider {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                soft: true
            }
        }

        // Live CEF off-screen rendered viewport
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            CastorBrowser {
                id: surface
                objectName: "browser_surface_" + browserPane.paneId
                Accessible.role: Accessible.Pane
                Accessible.name: "Embedded Browser Viewport"
                anchors.fill: parent
                initialUrl: browserPane.initialUrl
                isActivePane: browserPane.isActivePane
                onInteractionActivated: browserPane.paneActivated()
                onStateChanged: {
                    if (!addressField.activeFocus) {
                        addressField.text = surface.url
                    }
                    const nextTitle = (surface.title && surface.title.length > 0) ? surface.title : "Bing"
                    browserPane.titleUpdated(nextTitle)
                }
            }

            // Quiet centered loading/error state until the first frame arrives
            ColumnLayout {
                visible: !surface.hasFrame
                anchors.centerIn: parent
                spacing: Math.round(10 * Theme.uiScale)

                CastorRingSpinner {
                    Layout.alignment: Qt.AlignHCenter
                    visible: surface.errorText.length === 0
                    running: visible && browserPane.visible
                    Layout.preferredWidth: Math.round(22 * Theme.uiScale)
                    Layout.preferredHeight: Math.round(22 * Theme.uiScale)
                }

                Text {
                    Layout.alignment: Qt.AlignHCenter
                    text: surface.errorText.length > 0 ? surface.errorText : "正在启动内置浏览器…"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontSm
                    color: surface.errorText.length > 0 ? Theme.calloutDangerAccent : Theme.textMuted
                    renderType: Text.NativeRendering
                }
            }
        }
    }
}
