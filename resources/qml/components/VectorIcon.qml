import QtQuick
import Qcm.Material as MD
import Castor 1.0

// Unified icon component: routes standard UI glyphs through Qcm.Material's bundled
// Material Symbols Rounded font (CurveRendering, outline/filled toggle), while keeping
// custom brand and vendor marks on the native SVG image provider.
Item {
    id: root
    property string name: ""
    property color color: Theme.textSecondary
    property real strokeWidth: 1.65
    property bool fill: false

    readonly property bool mirrorHorizontal: name === "menuOpenRight"

    readonly property string mdSymbol: {
        switch (name) {
        case "arrowUp": return MD.Token.icon.arrow_upward
        case "back": return MD.Token.icon.arrow_back
        case "box": return MD.Token.icon.inventory_2
        case "brain": return MD.Token.icon.psychology
        case "branch":
        case "gitBranch": return MD.Token.icon.account_tree
        case "check": return MD.Token.icon.check
        case "chevronDown": return MD.Token.icon.keyboard_arrow_down
        case "chevronRight": return MD.Token.icon.chevron_right
        case "close": return MD.Token.icon.close
        case "code": return MD.Token.icon.code
        case "copy": return MD.Token.icon.content_copy
        case "cpu": return MD.Token.icon.memory
        case "doc": return MD.Token.icon.description
        case "folder": return MD.Token.icon.folder
        case "folderPlus": return MD.Token.icon.create_new_folder
        case "globe": return MD.Token.icon.language
        case "layers": return MD.Token.icon.layers
        case "loader": return MD.Token.icon.progress_activity
        case "maximize": return MD.Token.icon.open_in_full
        case "menu": return MD.Token.icon.menu
        case "menuOpen":
        case "menuOpenRight": return MD.Token.icon.menu_open
        case "messageSquare": return MD.Token.icon.chat_bubble
        case "minimize": return MD.Token.icon.remove
        case "monitor": return MD.Token.icon.monitor
        case "moon": return MD.Token.icon.dark_mode
        case "panelLeft": return MD.Token.icon.dock_to_right
        case "panelLeftClose": return MD.Token.icon.left_panel_close
        case "panelLeftOpen": return MD.Token.icon.left_panel_open
        case "panelRight": return MD.Token.icon.dock_to_left
        case "play": return MD.Token.icon.play_arrow
        case "plus": return MD.Token.icon.add
        case "projects": return MD.Token.icon.folder_open
        case "refresh": return MD.Token.icon.refresh
        case "restore": return MD.Token.icon.close_fullscreen
        case "search": return MD.Token.icon.search
        case "settings": return MD.Token.icon.settings
        case "shield": return MD.Token.icon.shield
        case "slidersHorizontal": return MD.Token.icon.tune
        case "spark": return MD.Token.icon.auto_awesome
        case "splitH": return MD.Token.icon.horizontal_split
        case "splitV": return MD.Token.icon.vertical_split
        case "stop": return MD.Token.icon.stop
        case "sun": return MD.Token.icon.light_mode
        case "terminal": return MD.Token.icon.terminal
        case "tools": return MD.Token.icon.build
        case "workspaces": return MD.Token.icon.workspaces
        case "zap": return MD.Token.icon.bolt
        default: return ""
        }
    }
    readonly property bool useMaterialSymbol: mdSymbol.length > 0

    implicitWidth: 16
    implicitHeight: 16

    MD.Icon {
        id: mdIcon
        visible: root.useMaterialSymbol
        anchors.centerIn: parent
        name: root.mdSymbol
        fill: root.fill
        color: root.color
        // Material Symbols carry a ~2px optical inset inside their 24px em-box.
        size: Math.max(10, Math.round(
            Math.min(root.width > 0 ? root.width : root.implicitWidth,
                     root.height > 0 ? root.height : root.implicitHeight) * 1.12))
        transform: Scale {
            origin.x: mdIcon.width * 0.5
            origin.y: mdIcon.height * 0.5
            xScale: root.mirrorHorizontal ? -1 : 1
        }
    }

    Image {
        visible: !root.useMaterialSymbol && root.name.length > 0
        anchors.fill: parent
        smooth: true
        mipmap: false
        fillMode: Image.PreserveAspectFit
        readonly property real dpr: Screen.devicePixelRatio || 1.0
        // Request exact physical pixel dimensions (4x supersampled in CastorIconProvider)
        // so brand marks and vendor icons blit 1:1 without mipmap blur.
        sourceSize: Qt.size(
            Math.max(16, Math.round((root.width > 0 ? root.width : root.implicitWidth) * dpr)),
            Math.max(16, Math.round((root.height > 0 ? root.height : root.implicitHeight) * dpr))
        )
        source: (!root.useMaterialSymbol && root.name.length > 0)
                ? ("image://castor-icon/" + root.name + "?c=" + encodeURIComponent(root.color.toString()) + "&s=" + root.strokeWidth)
                : ""
    }
}
