import QtQuick
import QtQuick.Layouts
import Castor 1.0
import "../ui"

// Local Agent CLI configuration section inside SettingsView.
// Strictly configures local CLI executables (distinct from model providers):
// binary discovery (custom override -> PATH -> user dirs), version probe,
// launch overrides, and cross-platform zero-npm official installation scripts.
ColumnLayout {
    id: agentsSection
    objectName: "settings_agents_section"
    spacing: Math.round(14 * Theme.uiScale)

    property color cardBg: Theme.pure ? Theme.centerSubtleBg : Theme.activePalette.card
    property string expandedAgentId: ""

    signal installInTerminalRequested(string commandText)
    signal openDocsUrlRequested(string url)

    RowLayout {
        Layout.fillWidth: true
        spacing: Math.round(10 * Theme.uiScale)

        Text {
            text: "代理"
            font.family: Theme.uiFont
            font.pixelSize: Theme.fontH2
            font.weight: Font.DemiBold
            color: Theme.textPrimary
            renderType: Text.NativeRendering
        }

        Rectangle {
            radius: Theme.radiusSm
            color: Theme.segmentedBg
            border.width: 1
            border.color: Theme.border
            implicitWidth: platLabel.implicitWidth + Math.round(12 * Theme.uiScale)
            implicitHeight: Math.round(22 * Theme.uiScale)

            Text {
                id: platLabel
                anchors.centerIn: parent
                text: agentBridge.agentPlatformTag
                font.family: Theme.monoFont
                font.pixelSize: Theme.fontXs
                color: Theme.textSecondary
                renderType: Text.NativeRendering
            }
        }

        Item { Layout.fillWidth: true }

        CastorRingSpinner {
            visible: agentBridge.agentCliScanning
            running: visible && agentsSection.visible
            Layout.preferredWidth: Math.round(14 * Theme.uiScale)
            Layout.preferredHeight: Math.round(14 * Theme.uiScale)
        }

        CastorButton {
            objectName: "btn_agents_rescan"
            accessibleName: "Rescan Local Agent CLIs"
            iconName: "refresh"
            text: agentBridge.agentCliScanning ? "扫描中..." : "重新扫描"
            variant: "surface"
            enabled: !agentBridge.agentCliScanning
            onClicked: agentBridge.refreshAgentCliList()
        }
    }

    // Global agent execution permission policy (passthrough vs full-auto).
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: policyRow.implicitHeight + Math.round(24 * Theme.uiScale)
        radius: Theme.radiusCard
        color: agentsSection.cardBg
        border.width: 1
        border.color: Theme.border

        RowLayout {
            id: policyRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.leftMargin: Math.round(14 * Theme.uiScale)
            anchors.rightMargin: Math.round(14 * Theme.uiScale)
            spacing: Math.round(12 * Theme.uiScale)

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Math.round(2 * Theme.uiScale)

                Text {
                    text: "默认权限策略"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontSm
                    font.weight: Font.Medium
                    color: Theme.textPrimary
                    renderType: Text.NativeRendering
                }

                Text {
                    text: "控制本机代理 CLI 修改文件或执行终端命令时的审批行为"
                    font.family: Theme.uiFont
                    font.pixelSize: Theme.fontXs
                    color: Theme.textMuted
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                    renderType: Text.NativeRendering
                }
            }

            CastorButton {
                objectName: "btn_agents_policy_ask"
                accessibleName: "Follow Agent Approval Policy"
                text: "跟随代理"
                variant: agentBridge.approvalPolicy !== "never" ? "accent" : "surface"
                onClicked: agentBridge.approvalPolicy = "on-request"
            }

            CastorButton {
                objectName: "btn_agents_policy_auto"
                accessibleName: "Full Auto Approval Policy"
                text: "完全自动"
                variant: agentBridge.approvalPolicy === "never" ? "accent" : "surface"
                onClicked: agentBridge.approvalPolicy = "never"
            }
        }
    }

    // Per-agent CLI cards: resolved binary path, command/args/env override, and zero-npm official installer.
    Repeater {
        model: agentBridge.agentCliList
        delegate: Rectangle {
            id: agentCard
            required property var modelData
            required property int index

            readonly property string agentId: String(modelData.id || "")
            readonly property string agentName: String(modelData.name || agentId)
            readonly property bool isInstalled: Boolean(modelData.installed)
            readonly property string exePath: String(modelData.executablePath || "")
            readonly property string sourceLabel: String(modelData.detectionSource || "未检测到")
            readonly property string verLabel: String(modelData.version || "")
            readonly property int modelCount: Number(modelData.modelCount || 0)
            readonly property string installCmd: String(modelData.installCommand || "")
            readonly property string docsUrl: String(modelData.docsUrl || "")
            readonly property bool expanded: agentsSection.expandedAgentId === agentId
            property bool copiedCmd: false

            objectName: "agent_cli_card_" + agentId
            Layout.fillWidth: true
            implicitHeight: cardInner.implicitHeight
            radius: Theme.radiusCard
            color: agentsSection.cardBg
            border.width: 1
            border.color: expanded ? Theme.borderStrong : Theme.border

            Behavior on border.color { ColorAnimation { duration: Theme.motionInstantMs } }

            Timer {
                id: copyCmdReset
                interval: 1400
                onTriggered: agentCard.copiedCmd = false
            }

            ColumnLayout {
                id: cardInner
                anchors.left: parent.left
                anchors.right: parent.right
                spacing: 0

                // Header bar: icon + name + live status pill + quick install / expand toggle
                Item {
                    Layout.fillWidth: true
                    implicitHeight: Math.round(56 * Theme.uiScale)

                    MouseArea {
                        id: headerMa
                        objectName: "btn_agent_expand_" + agentCard.agentId
                        Accessible.role: Accessible.Button
                        Accessible.name: "Configure " + agentCard.agentName
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            agentsSection.expandedAgentId = agentCard.expanded ? "" : agentCard.agentId
                        }
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Math.round(14 * Theme.uiScale)
                        anchors.rightMargin: Math.round(12 * Theme.uiScale)
                        spacing: Math.round(10 * Theme.uiScale)

                        VectorIcon {
                            Layout.preferredWidth: Math.round(18 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(18 * Theme.uiScale)
                            name: String(agentCard.modelData.icon || "cpu")
                            color: Theme.textPrimary
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: Math.round(2 * Theme.uiScale)

                            RowLayout {
                                spacing: Math.round(8 * Theme.uiScale)

                                Text {
                                    text: agentCard.agentName
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontSm
                                    font.weight: Font.DemiBold
                                    color: Theme.textPrimary
                                    renderType: Text.NativeRendering
                                }

                                Rectangle {
                                    radius: Theme.radiusSm
                                    color: agentCard.isInstalled ? Theme.m3SecondaryContainer : Theme.segmentedBg
                                    implicitWidth: statusBadgeRow.implicitWidth + Math.round(12 * Theme.uiScale)
                                    implicitHeight: Math.round(20 * Theme.uiScale)

                                    RowLayout {
                                        id: statusBadgeRow
                                        anchors.centerIn: parent
                                        spacing: Math.round(5 * Theme.uiScale)

                                        Rectangle {
                                            readonly property int dotSz: Math.round(6 * Theme.uiScale)
                                            Layout.preferredWidth: dotSz
                                            Layout.preferredHeight: dotSz
                                            radius: dotSz / 2
                                            color: agentCard.isInstalled ? Theme.statusGreen : Theme.textMuted
                                        }

                                        Text {
                                            text: agentCard.isInstalled
                                                ? (agentCard.verLabel.length > 0 ? ("已安装 · " + agentCard.verLabel) : "已安装")
                                                : "未安装"
                                            font.family: Theme.monoFont
                                            font.pixelSize: Math.max(10, Theme.fontXs - 1)
                                            color: agentCard.isInstalled ? Theme.m3OnSecondaryContainer : Theme.textMuted
                                            renderType: Text.NativeRendering
                                        }
                                    }
                                }

                                Text {
                                    visible: agentCard.isInstalled && agentCard.modelCount > 0
                                    text: agentCard.modelCount + " 个模型"
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontXs
                                    color: Theme.textMuted
                                    renderType: Text.NativeRendering
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                text: agentCard.isInstalled
                                    ? (agentCard.sourceLabel + " · " + agentCard.exePath)
                                    : ("未在 PATH 或用户目录检测到 " + String(agentCard.modelData.binaryNames || agentCard.agentId))
                                font.family: agentCard.isInstalled ? Theme.monoFont : Theme.uiFont
                                font.pixelSize: Math.max(10, Theme.fontXs - 1)
                                color: Theme.textMuted
                                elide: Text.ElideMiddle
                                renderType: Text.NativeRendering
                            }
                        }

                        CastorButton {
                            visible: !agentCard.isInstalled && agentCard.installCmd.length > 0
                            objectName: "btn_agent_quick_install_" + agentCard.agentId
                            accessibleName: "Install " + agentCard.agentName
                            iconName: "terminal"
                            text: "官方脚本安装"
                            variant: "accent"
                            onClicked: agentsSection.installInTerminalRequested(agentCard.installCmd)
                        }

                        VectorIcon {
                            Layout.preferredWidth: Math.round(14 * Theme.uiScale)
                            Layout.preferredHeight: Math.round(14 * Theme.uiScale)
                            name: "chevronDown"
                            color: Theme.textMuted
                            rotation: agentCard.expanded ? 180 : 0
                            Behavior on rotation { NumberAnimation { duration: Theme.motionFastMs; easing.type: Easing.OutCubic } }
                        }
                    }
                }

                // Expandable per-agent configuration: Command Override, Extra Args, Env Vars, Zero-NPM Official Installer
                CastorExpandable {
                    Layout.fillWidth: true
                    expanded: agentCard.expanded

                    ColumnLayout {
                        width: parent.width
                        spacing: Math.round(10 * Theme.uiScale)

                        CastorDivider {
                            Layout.fillWidth: true
                            Layout.leftMargin: Math.round(14 * Theme.uiScale)
                            Layout.rightMargin: Math.round(14 * Theme.uiScale)
                            soft: true
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            Layout.leftMargin: Math.round(14 * Theme.uiScale)
                            Layout.rightMargin: Math.round(14 * Theme.uiScale)
                            Layout.bottomMargin: Math.round(14 * Theme.uiScale)
                            spacing: Math.round(10 * Theme.uiScale)

                            // Command / binary path override
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Math.round(4 * Theme.uiScale)

                                Text {
                                    text: "可执行文件路径覆盖（Command Override）"
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontXs
                                    font.weight: Font.Medium
                                    color: Theme.textSecondary
                                    renderType: Text.NativeRendering
                                }

                                CastorTextField {
                                    id: cmdField
                                    Layout.fillWidth: true
                                    inputObjectName: "input_agent_cmd_" + agentCard.agentId
                                    accessibleName: agentCard.agentName + " Command Override"
                                    text: String(agentCard.modelData.customCommand || "")
                                    placeholderText: agentCard.exePath.length > 0 ? agentCard.exePath : "输入可执行文件或包装脚本绝对路径"
                                }
                            }

                            // Extra launch arguments + environment overrides
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Math.round(10 * Theme.uiScale)

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: Math.round(4 * Theme.uiScale)

                                    Text {
                                        text: "额外启动参数（Arguments）"
                                        font.family: Theme.uiFont
                                        font.pixelSize: Theme.fontXs
                                        font.weight: Font.Medium
                                        color: Theme.textSecondary
                                        renderType: Text.NativeRendering
                                    }

                                    CastorTextField {
                                        id: argsField
                                        Layout.fillWidth: true
                                        inputObjectName: "input_agent_args_" + agentCard.agentId
                                        accessibleName: agentCard.agentName + " Launch Arguments"
                                        text: String(agentCard.modelData.extraArgs || "")
                                        placeholderText: "例如 --profile work"
                                    }
                                }

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: Math.round(4 * Theme.uiScale)

                                    Text {
                                        text: "环境变量（KEY=VALUE）"
                                        font.family: Theme.uiFont
                                        font.pixelSize: Theme.fontXs
                                        font.weight: Font.Medium
                                        color: Theme.textSecondary
                                        renderType: Text.NativeRendering
                                    }

                                    CastorTextField {
                                        id: envField
                                        Layout.fillWidth: true
                                        inputObjectName: "input_agent_env_" + agentCard.agentId
                                        accessibleName: agentCard.agentName + " Environment Variables"
                                        text: String(agentCard.modelData.envText || "")
                                        placeholderText: "KEY=VALUE"
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Math.round(8 * Theme.uiScale)

                                CastorButton {
                                    objectName: "btn_agent_save_" + agentCard.agentId
                                    accessibleName: "Save " + agentCard.agentName + " Override"
                                    text: "保存并重新检测"
                                    variant: "accent"
                                    onClicked: agentBridge.setAgentCliOverride(agentCard.agentId, cmdField.text, argsField.text, envField.text)
                                }

                                CastorButton {
                                    visible: cmdField.text.length > 0 || argsField.text.length > 0 || envField.text.length > 0
                                    objectName: "btn_agent_reset_" + agentCard.agentId
                                    accessibleName: "Reset " + agentCard.agentName + " Override"
                                    text: "恢复自动检测"
                                    variant: "ghost"
                                    onClicked: {
                                        cmdField.text = ""
                                        argsField.text = ""
                                        envField.text = ""
                                        agentBridge.resetAgentCliOverride(agentCard.agentId)
                                    }
                                }

                                Item { Layout.fillWidth: true }
                            }

                            // Official zero-npm standalone installer guide
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Math.round(6 * Theme.uiScale)

                                CastorDivider { Layout.fillWidth: true; soft: true }

                                Text {
                                    text: "官方安装通道（" + agentBridge.agentPlatformTag + " · 免 npm）"
                                    font.family: Theme.uiFont
                                    font.pixelSize: Theme.fontXs
                                    font.weight: Font.Medium
                                    color: Theme.textSecondary
                                    renderType: Text.NativeRendering
                                }

                                Rectangle {
                                    visible: agentCard.installCmd.length > 0
                                    Layout.fillWidth: true
                                    implicitHeight: cmdText.implicitHeight + Math.round(14 * Theme.uiScale)
                                    radius: Theme.radiusControl
                                    color: Theme.codeCardBg

                                    TextEdit {
                                        id: cmdText
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.leftMargin: Math.round(10 * Theme.uiScale)
                                        anchors.rightMargin: Math.round(10 * Theme.uiScale)
                                        readOnly: true
                                        selectByMouse: true
                                        wrapMode: TextEdit.WrapAnywhere
                                        text: agentCard.installCmd
                                        font.family: Theme.monoFont
                                        font.pixelSize: Math.max(10, Theme.fontXs - 1)
                                        color: Theme.textPrimary
                                        selectionColor: Theme.accentSelection
                                        selectedTextColor: Theme.textPrimary
                                        renderType: Text.NativeRendering
                                    }
                                }

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: Math.round(8 * Theme.uiScale)

                                    CastorButton {
                                        visible: agentCard.installCmd.length > 0
                                        objectName: "btn_agent_run_install_" + agentCard.agentId
                                        accessibleName: "Run Official Installer for " + agentCard.agentName
                                        iconName: "terminal"
                                        text: "在终端运行安装脚本"
                                        variant: "surface"
                                        onClicked: agentsSection.installInTerminalRequested(agentCard.installCmd)
                                    }

                                    CastorButton {
                                        visible: agentCard.installCmd.length > 0
                                        objectName: "btn_agent_copy_install_" + agentCard.agentId
                                        accessibleName: "Copy Installer Command for " + agentCard.agentName
                                        iconName: agentCard.copiedCmd ? "check" : "copy"
                                        text: agentCard.copiedCmd ? "已复制" : "复制命令"
                                        variant: "ghost"
                                        onClicked: {
                                            agentBridge.copyToClipboard(agentCard.installCmd)
                                            agentCard.copiedCmd = true
                                            copyCmdReset.restart()
                                        }
                                    }

                                    CastorButton {
                                        visible: agentCard.docsUrl.length > 0
                                        objectName: "btn_agent_open_docs_" + agentCard.agentId
                                        accessibleName: "Open Official Page for " + agentCard.agentName
                                        iconName: "globe"
                                        text: "官方下载页"
                                        variant: "ghost"
                                        onClicked: agentsSection.openDocsUrlRequested(agentCard.docsUrl)
                                    }

                                    Item { Layout.fillWidth: true }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
