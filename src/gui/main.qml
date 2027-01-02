import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import org.mauikit.controls as Maui

Maui.ApplicationWindow {
    id: root

    title: qsTr("Nitrux Update Tool System")

    // Debug flags for testing UI states
    readonly property bool debugMode: false  // Set to true to test update UI
    readonly property bool debugUpdateAvailable: debugMode ? false : nutsClient.updateAvailable
    readonly property string debugUpdateVersion: debugMode ? "6.0.0" : nutsClient.updateVersion
    readonly property string debugUpdateSize: debugMode ? "1.5 GB" : nutsClient.updateSize
    readonly property string debugUpdateNotes: debugMode ? "Nitrux 6.0.0 combines the latest software updates, bug fixes, and performance improvements with ready-to-use hardware support. This release continues the evolution of our immutable foundation.\n\n• Improved system stability\n\n• Updated kernel to 6.18.6\n\n• Performance improvements\n\n• Bug fixes and security updates\n\n [Learn more...](https://nxos.org/changelog/release-announcement-nitrux-6-0-0/)" : nutsClient.updateNotes

    // Debug mode properties for simulated operations
    property bool debugSimulatingUpdate: false
    property bool debugSimulatingRescue: false
    property int debugProgress: 0
    property string debugProgressMessage: ""

    Timer {
        id: debugTimer
        interval: 500
        repeat: true
        running: debugMode && (debugSimulatingUpdate || debugSimulatingRescue)

        property var updateStages: [
            {percent: 5, message: "Checking connectivity"},
            {percent: 10, message: "Checking for updates"},
            {percent: 15, message: "Creating system backup"},
            {percent: 25, message: "Backup created"},
            {percent: 40, message: "Compressing backup"},
            {percent: 50, message: "Backup compressed"},
            {percent: 60, message: "Downloading update"},
            {percent: 70, message: "Verifying update"},
            {percent: 75, message: "Applying update"},
            {percent: 90, message: "Configuring packages"},
            {percent: 95, message: "Running cleanup"},
            {percent: 100, message: "Update completed"}
        ]

        property var rescueStages: [
            {percent: 5, message: "Checking environment"},
            {percent: 10, message: "Mounting partitions"},
            {percent: 20, message: "Verifying backup"},
            {percent: 30, message: "Decompressing backup"},
            {percent: 50, message: "Restoring system"},
            {percent: 70, message: "Restoring files"},
            {percent: 90, message: "Finalizing restore"},
            {percent: 100, message: "Restore completed"}
        ]

        property int currentStageIndex: 0

        onTriggered: {
            var stages = debugSimulatingUpdate ? updateStages : rescueStages

            if (currentStageIndex < stages.length) {
                var stage = stages[currentStageIndex]
                debugProgress = stage.percent
                debugProgressMessage = stage.message
                currentStageIndex++
            } else {
                // Simulation complete
                stop()
                currentStageIndex = 0
                debugSimulatingUpdate = false
                debugSimulatingRescue = false

                completionDialog.success = true
                completionDialog.dialogMessage = debugSimulatingUpdate
                    ? "[DEBUG] Update completed successfully."
                    : "[DEBUG] Rescue completed successfully."
                completionDialog.open()
            }
        }

        onRunningChanged: {
            if (running) {
                currentStageIndex = 0
                debugProgress = 0
                debugProgressMessage = ""
            }
        }
    }

    // These properties enable compositor-level transparency
    color: "transparent"
    background: null

    Maui.WindowBlur {
        view: root
        geometry: Qt.rect(0, 0, root.width, root.height)
        windowRadius: Maui.Style.radiusV
        enabled: true
    }

    Rectangle {
        anchors.fill: parent
        color: Maui.Theme.backgroundColor
        opacity: 0.76
        radius: Maui.Style.radiusV
        border.color: Qt.rgba(1, 1, 1, 0)
        border.width: 1
    }

    Maui.Page {
        id: mainPage
        anchors.fill: parent
        headerMargins: Maui.Style.contentMargins
        background: null

        headBar.visible: true
        headBar.preferredHeight: Maui.Style.rowHeightAlt
        headBar.topPadding: Maui.Style.defaultPadding
        headBar.bottomPadding: Maui.Style.defaultPadding
        footBar.preferredHeight: Maui.Style.rowHeightAlt
        footBar.topPadding: Maui.Style.defaultPadding
        footBar.bottomPadding: Maui.Style.defaultPadding

        headBar.leftContent: [
            ToolButton {
                display: AbstractButton.IconOnly
                icon.name: "folder-download"
                enabled: nutsClient.connected && !nutsClient.busy && debugUpdateAvailable
                onClicked: updateDialog.open()

                ToolTip.delay: 500
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Update System")
            },

            ToolButton {
                display: AbstractButton.IconOnly
                icon.name: "system-help"
                enabled: (debugMode || (nutsClient.connected && !nutsClient.busy && nutsClient.isLiveSession))
                onClicked: rescueDialog.open()

                ToolTip.delay: 500
                ToolTip.visible: hovered
                ToolTip.text: debugMode
                            ? qsTr("Rescue (Debug Mode)")
                            : (nutsClient.isLiveSession ? qsTr("Rescue") : qsTr("Rescue (only available in Live session)"))
            }
        ]

        headBar.rightContent: [
            ToolButton {
                display: AbstractButton.IconOnly
                icon.name: "view-refresh"
                enabled: nutsClient.connected && !nutsClient.busy
                onClicked: nutsClient.checkForUpdates()

                ToolTip.delay: 500
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Check for Updates")
            },

            ToolSeparator {
                bottomPadding: 10
                topPadding: 10
            },

            Maui.ToolButtonMenu {
                icon.name: "overflow-menu"

                MenuItem {
                    text: qsTr("About")
                    icon.name: "help-about"
                    onTriggered: Maui.App.aboutDialog()
                }

                MenuItem {
                    text: qsTr("Quit")
                    icon.name: "application-exit"
                    onTriggered: Qt.quit()
                }
            }
        ]

        Maui.ScrollColumn {
            anchors.fill: parent
            spacing: Maui.Style.space.big
            visible: (debugMode && (debugSimulatingUpdate || debugSimulatingRescue)) || nutsClient.busy

            Maui.SectionHeader {
                Layout.fillWidth: true
                text1: qsTr("System Status")
                text2: qsTr("Current system information and update status.")
                label2.wrapMode: Text.Wrap
            }

            Rectangle {
                Layout.fillWidth: true
                color: Maui.Theme.alternateBackgroundColor
                radius: Maui.Style.radiusV
                border.color: Maui.Theme.backgroundColor
                border.width: 1
                implicitHeight: progressLayout.implicitHeight + Maui.Style.contentMargins * 2

                ColumnLayout {
                    id: progressLayout
                    anchors.fill: parent
                    anchors.margins: Maui.Style.contentMargins
                    spacing: Maui.Style.space.small

                    Maui.SectionHeader {
                        Layout.fillWidth: true
                        text1: qsTr("Operation Progress")
                        text2: qsTr("Track the current update or rescue operation.")
                        label2.wrapMode: Text.Wrap
                    }

                    Maui.FlexSectionItem {
                        Layout.fillWidth: true
                        flat: true
                        label1.text: qsTr("Distribution")
                        label2.text: nutsClient.distributionInfo || qsTr("Unknown")
                        label2.wrapMode: Text.Wrap
                        visible: false
                    }

                    Maui.FlexSectionItem {
                        Layout.fillWidth: true
                        flat: true
                        label1.text: qsTr("Status")
                        label2.text: (debugMode && (debugSimulatingUpdate || debugSimulatingRescue))
                                    ? debugProgressMessage
                                    : (nutsClient.statusMessage || qsTr("Ready to update"))
                        label2.color: nutsClient.connected
                                      ? Maui.Theme.positiveTextColor
                                      : Maui.Theme.neutralTextColor
                        label2.wrapMode: Text.Wrap
                    }

                    ProgressBar {
                        Layout.fillWidth: true
                        value: (debugMode && (debugSimulatingUpdate || debugSimulatingRescue))
                               ? debugProgress / 100.0
                               : nutsClient.progressPercentage / 100.0
                    }
                }
            }
        }

        Maui.Holder {
            anchors.fill: parent
            visible: !((debugMode && (debugSimulatingUpdate || debugSimulatingRescue)) || nutsClient.busy)
                     && !debugUpdateAvailable
            emoji: nutsClient.connected ? "dialog-ok-apply" : "network-disconnect"
            title: nutsClient.connected
                   ? qsTr("No Updates Available")
                   : qsTr("Helper Disconnected")
            body: nutsClient.connected
                  ? qsTr("Your system is up to date.")
                  : qsTr("The update helper service is not running.")
        }

        Maui.ScrollColumn {
            anchors.fill: parent
            spacing: Maui.Style.space.big
            visible: !((debugMode && (debugSimulatingUpdate || debugSimulatingRescue)) || nutsClient.busy)
                     && debugUpdateAvailable

            Maui.SectionHeader {
                Layout.fillWidth: true
                text1: qsTr("Software Update")
                text2: qsTr("A new system update is available.")
                label2.wrapMode: Text.Wrap
            }

            Rectangle {
                Layout.fillWidth: true
                color: Maui.Theme.alternateBackgroundColor
                radius: Maui.Style.radiusV
                border.color: Maui.Theme.backgroundColor
                border.width: 1
                implicitHeight: updateDetailsLayout.implicitHeight + Maui.Style.contentMargins * 2

                ColumnLayout {
                    id: updateDetailsLayout
                    anchors.fill: parent
                    anchors.margins: Maui.Style.contentMargins
                    spacing: Maui.Style.space.small

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Maui.Style.space.medium

                        Maui.Icon {
                            source: "live-installer"
                            implicitHeight: Maui.Style.iconSizes.big
                            implicitWidth: Maui.Style.iconSizes.big
                        }

                        Maui.SectionHeader {
                            Layout.fillWidth: true
                            text1: qsTr("Nitrux ") + debugUpdateVersion
                            text2: debugUpdateSize
                            label2.wrapMode: Text.Wrap
                        }
                    }

                    Label {
                        Layout.fillWidth: true
                        text: debugUpdateNotes
                        wrapMode: Text.WordWrap
                        textFormat: Text.MarkdownText
                    }
                }
            }
        }
    }

    Maui.InfoDialog {
        id: updateDialog
        implicitWidth: Maui.Style.units.gridUnit * 22
        template.label2.wrapMode: Text.Wrap
        template.iconSource: "system-software-update"
        template.iconSizeHint: 32
        template.iconVisible: true
        template.visible: true
        Binding {
            target: updateDialog.footer.contentItem
            property: "layoutDirection"
            value: Qt.RightToLeft
        }
        Component.onCompleted: {
            standardButton(Dialog.Apply).text = qsTr("Update")
            standardButton(Dialog.Apply).Maui.Controls.status = Maui.Controls.Positive
        }
        padding: 0
        spacing: Maui.Style.space.small
        width: parent ? Math.min(implicitWidth, parent.width - leftMargin - rightMargin) : implicitWidth
        height: parent ? Math.min(implicitHeight, parent.height - topMargin - bottomMargin) : implicitHeight
        Binding {
            target: updateDialog.contentItem
            property: "leftPadding"
            value: updateDialog.footer.leftPadding
        }
        Binding {
            target: updateDialog.contentItem
            property: "rightPadding"
            value: updateDialog.footer.rightPadding + updateDialog.contentItem.effectiveScrollBarWidth
        }
        Binding {
            target: updateDialog.footer
            property: "padding"
            value: Maui.Style.contentMargins
        }
        title: qsTr("System Update")
        message: debugMode
                ? qsTr("[DEBUG]: Nitrux will reboot automatically after updating. Save any work before proceeding.\n\nContinue?")
                : qsTr("Nitrux will reboot automatically after updating. Save any work before proceeding.\n\nContinue?")
        standardButtons: Dialog.Apply | Dialog.Cancel
        onApplied: {
            close()
            if (debugMode) {
                debugSimulatingUpdate = true
                debugTimer.restart()
            } else {
                nutsClient.performUpdate()
            }
        }
    }

    Maui.InfoDialog {
        id: rescueDialog
        implicitWidth: Maui.Style.units.gridUnit * 22
        template.label2.wrapMode: Text.Wrap
        template.iconSource: "drive-harddisk"
        template.iconSizeHint: 32
        template.iconVisible: true
        template.visible: true
        Binding {
            target: rescueDialog.footer.contentItem
            property: "layoutDirection"
            value: Qt.RightToLeft
        }
        Component.onCompleted: {
            standardButton(Dialog.Apply).text = qsTr("Rescue")
            standardButton(Dialog.Apply).Maui.Controls.status = Maui.Controls.Negative
        }
        padding: 0
        spacing: Maui.Style.space.small
        width: parent ? Math.min(implicitWidth, parent.width - leftMargin - rightMargin) : implicitWidth
        height: parent ? Math.min(implicitHeight, parent.height - topMargin - bottomMargin) : implicitHeight
        Binding {
            target: rescueDialog.contentItem
            property: "leftPadding"
            value: rescueDialog.footer.leftPadding
        }
        Binding {
            target: rescueDialog.contentItem
            property: "rightPadding"
            value: rescueDialog.footer.rightPadding + rescueDialog.contentItem.effectiveScrollBarWidth
        }
        Binding {
            target: rescueDialog.footer
            property: "padding"
            value: Maui.Style.contentMargins
        }
        title: qsTr("System Rescue")
        message: debugMode
                ? qsTr("[DEBUG]: Rescuing will restore the backup of the XFS root partition.\n\nContinue?")
                : qsTr("Rescuing will restore the backup of the XFS root partition.\n\nContinue?")
        standardButtons: Dialog.Apply | Dialog.Cancel
        onApplied: {
            close()
            if (debugMode) {
                debugSimulatingRescue = true
                debugTimer.restart()
            } else {
                nutsClient.performRescue()
            }
        }
    }

    Maui.InfoDialog {
        id: completionDialog
        implicitWidth: Maui.Style.units.gridUnit * 22
        template.label2.wrapMode: Text.Wrap
        template.iconSizeHint: 32
        template.iconVisible: true
        template.visible: true
        template.iconSource: success ? "emblem-success" : "emblem-information"
        padding: 0
        spacing: Maui.Style.space.small
        width: parent ? Math.min(implicitWidth, parent.width - leftMargin - rightMargin) : implicitWidth
        height: parent ? Math.min(implicitHeight, parent.height - topMargin - bottomMargin) : implicitHeight
        Binding {
            target: completionDialog.contentItem
            property: "leftPadding"
            value: completionDialog.footer.leftPadding
        }
        Binding {
            target: completionDialog.contentItem
            property: "rightPadding"
            value: completionDialog.footer.rightPadding + completionDialog.contentItem.effectiveScrollBarWidth
        }
        Binding {
            target: completionDialog.footer
            property: "padding"
            value: Maui.Style.contentMargins
        }
        property bool success: true
        property string dialogMessage: ""
        title: success ? qsTr("Success") : qsTr("Completed")
        message: completionDialog.dialogMessage
        standardButtons: Dialog.Ok
        Component.onCompleted: standardButton(Dialog.Ok).Maui.Controls.status = Maui.Controls.Normal
    }

    Maui.InfoDialog {
        id: errorDialog
        implicitWidth: Maui.Style.units.gridUnit * 22
        template.label2.wrapMode: Text.Wrap
        template.iconSizeHint: 32
        template.iconVisible: true
        template.visible: true
        template.iconSource: "emblem-error"
        padding: 0
        spacing: Maui.Style.space.small
        width: parent ? Math.min(implicitWidth, parent.width - leftMargin - rightMargin) : implicitWidth
        height: parent ? Math.min(implicitHeight, parent.height - topMargin - bottomMargin) : implicitHeight
        Binding {
            target: errorDialog.contentItem
            property: "leftPadding"
            value: errorDialog.footer.leftPadding
        }
        Binding {
            target: errorDialog.contentItem
            property: "rightPadding"
            value: errorDialog.footer.rightPadding + errorDialog.contentItem.effectiveScrollBarWidth
        }
        Binding {
            target: errorDialog.footer
            property: "padding"
            value: Maui.Style.contentMargins
        }
        property string errorMessage: ""
        title: qsTr("Error")
        message: {
            switch (errorMessage) {
            case "Failed to download update information": return i18n("Failed to download update information")
            case "Update keyring not found": return i18n("Update keyring not found")
            case "Failed to start gpgv": return i18n("Failed to start gpgv")
            case "Update signature verification timed out": return i18n("Update signature verification timed out")
            case "Invalid update signature": return i18n("Invalid update signature")
            case "Failed to verify the update signature": return i18n("Failed to verify the update signature")
            case "Failed to create the update cache directory": return i18n("Failed to create the update cache directory")
            case "Failed to download the update signature": return i18n("Failed to download the update signature")
            case "Failed to parse update information": return i18n("Failed to parse update information")
            default: return errorMessage
            }
        }
        standardButtons: Dialog.Ok
        Component.onCompleted: standardButton(Dialog.Ok).Maui.Controls.status = Maui.Controls.Normal
    }

    Connections {
        target: nutsClient
        function onOperationCompleted(success, message) {
            completionDialog.success = success
            completionDialog.dialogMessage = message
            completionDialog.open()
        }
        function onOperationFailed(error) {
            errorDialog.errorMessage = error
            errorDialog.open()
        }
        function onNoUpdatesAvailable(message) {
            completionDialog.success = true
            completionDialog.dialogMessage = message
            completionDialog.open()
        }
    }

    Component.onCompleted: {
        nutsClient.refreshSystemInfo()
        nutsClient.checkForUpdates()
    }
}
