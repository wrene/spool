import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 960
    height: 640
    minimumWidth: 680
    minimumHeight: 480
    visible: true
    title: "Spool"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property color surfaceTint: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, theme.light ? 0.04 : 0.05)
    readonly property color dividerColor: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.12)
    readonly property var selected: backend.selectedItem || ({})
    readonly property bool hasSelection: backend.selectedIndex >= 0 && selected.kind !== undefined
    readonly property bool selectedIsPrinter: hasSelection && selected.kind === "printer"
    readonly property bool selectedIsDetected: hasSelection && selected.kind === "detected"
    // 0: empty state, 1: configured printer detail, 2: detected device setup card
    readonly property int paneMode: selectedIsPrinter ? 1 : (selectedIsDetected ? 2 : 0)

    // Single-key shortcuts are disabled while a modal dialog owns the keyboard.
    readonly property bool typing: addDialog.opened || confirmRemoveDialog.opened

    function stateColor(state) {
        if (state === "printing")
            return theme.accent
        if (state === "paused")
            return theme.colors.orange
        if (state === "unconfigured")
            return theme.colors.blue
        return theme.colors.green
    }

    function stateLabel(state) {
        if (state === "printing")
            return qsTr("Printing")
        if (state === "paused")
            return qsTr("Paused")
        if (state === "unconfigured")
            return qsTr("Ready to set up")
        return qsTr("Ready")
    }

    function formatSize(bytes, lang) {
        // Touch lang so bindings re-evaluate when Omarchy switches language.
        void lang
        if (bytes >= 1048576)
            return qsTr("%1 MB").arg((bytes / 1048576).toLocaleString(Qt.locale(), 'f', 1))
        if (bytes >= 1024)
            return qsTr("%1 KB").arg((bytes / 1024).toLocaleString(Qt.locale(), 'f', 0))
        return qsTr("%1 B").arg(Number(bytes).toLocaleString(Qt.locale(), 'f', 0))
    }

    function fileNameOf(path) {
        const idx = path.lastIndexOf("/")
        return idx >= 0 ? path.slice(idx + 1) : path
    }

    function openAddDialog(item) {
        backend.clearPickedPpd()
        backend.loadDrivers()
        driverFilterField.text = ""
        backend.setDriverFilter("")
        if (item && item.kind === "detected") {
            nameField.text = item.suggestedName || backend.sanitizeName(item.title || "")
            uriField.text = item.uri || ""
            uriField.cursorPosition = 0
            descField.text = item.title || ""
            backend.setDriverHint((item.manufacturer || "") + " " + (item.product || "") + " " + (item.title || ""))
        } else {
            nameField.text = ""
            uriField.text = ""
            descField.text = ""
            backend.setDriverHint("")
        }
        defaultCheck.checked = true
        addDialog.syncDriverSelection()
        addDialog.open()
    }

    function runPrimaryAction() {
        if (win.selectedIsDetected)
            win.openAddDialog(win.selected)
        else if (win.selectedIsPrinter && win.selected.enabled)
            backend.printTestPageForSelected()
        else
            win.openAddDialog(null)
    }

    Connections {
        target: backend
        function onPrinterAdded() {
            if (addDialog.opened)
                addDialog.close()
        }
        function onDriversChanged() {
            addDialog.syncDriverSelection()
        }
    }

    Shortcut { sequence: "?"; enabled: !win.typing; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; enabled: !win.typing; onActivated: Qt.quit() }
    Shortcut { sequence: "Space"; enabled: !win.typing && !help.opened; onActivated: win.runPrimaryAction() }
    Shortcut { sequence: "N"; enabled: !win.typing && !help.opened; onActivated: win.openAddDialog(win.selectedIsDetected ? win.selected : null) }
    Shortcut { sequence: "R"; enabled: !win.typing && !help.opened; onActivated: backend.refresh() }
    Shortcut { sequence: "T"; enabled: !win.typing && !help.opened && win.selectedIsPrinter && win.selected.enabled; onActivated: backend.printTestPageForSelected() }
    Shortcut { sequence: "D"; enabled: !win.typing && !help.opened && win.selectedIsPrinter && !win.selected.isDefault; onActivated: backend.setSelectedAsDefault() }
    Shortcut { sequence: "P"; enabled: !win.typing && !help.opened && win.selectedIsPrinter; onActivated: backend.toggleSelectedEnabled() }
    Shortcut { sequence: "Delete"; enabled: !win.typing && !help.opened && win.selectedIsPrinter; onActivated: confirmRemoveDialog.open() }
    Shortcut { sequence: "Up"; enabled: !win.typing && !help.opened; onActivated: backend.selectPrevious() }
    Shortcut { sequence: "Down"; enabled: !win.typing && !help.opened; onActivated: backend.selectNext() }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // Left pane: configured printers and detected USB devices.
            Rectangle {
                Layout.preferredWidth: 300
                Layout.fillHeight: true
                color: win.surfaceTint

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.margins: 14
                        spacing: 8

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Printers")
                            font.pixelSize: 16
                            font.bold: true
                            elide: Text.ElideRight
                        }

                        ToolButton {
                            id: refreshBtn
                            objectName: "refreshButton"
                            text: "\u21BB"
                            font.pixelSize: 16
                            implicitWidth: 34
                            implicitHeight: 32
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Refresh")
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: backend.refresh()
                        }

                        Button {
                            id: sidebarAddBtn
                            objectName: "sidebarAddButton"
                            text: qsTr("Add")
                            highlighted: true
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            implicitHeight: 32
                            onClicked: win.openAddDialog(win.selectedIsDetected ? win.selected : null)
                            contentItem: Label {
                                text: sidebarAddBtn.text
                                font.pixelSize: 12
                                font.bold: true
                                color: theme.accentForeground
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: win.dividerColor
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        ListView {
                            id: printerList
                            objectName: "printerList"
                            anchors.fill: parent
                            anchors.margins: 8
                            clip: true
                            spacing: 4
                            model: backend.items
                            currentIndex: backend.selectedIndex

                            delegate: Rectangle {
                                required property int index
                                required property var modelData
                                width: ListView.view.width
                                height: 64
                                radius: Math.min(4, theme.radius)
                                color: index === backend.selectedIndex ? theme.colors.selection : "transparent"

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    spacing: 10

                                    Rectangle {
                                        Layout.preferredWidth: 8
                                        Layout.preferredHeight: 8
                                        radius: 4
                                        color: win.stateColor(modelData.state)
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        spacing: 2

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 6

                                            Label {
                                                Layout.fillWidth: true
                                                text: modelData.title
                                                font.pixelSize: 14
                                                font.bold: true
                                                elide: Text.ElideRight
                                            }

                                            Rectangle {
                                                visible: modelData.isDefault === true || modelData.kind === "detected"
                                                radius: Math.min(4, theme.radius)
                                                color: modelData.kind === "detected" ? theme.colors.blue : theme.accent
                                                implicitWidth: badgeText.implicitWidth + 10
                                                implicitHeight: badgeText.implicitHeight + 4

                                                Label {
                                                    id: badgeText
                                                    anchors.centerIn: parent
                                                    text: modelData.kind === "detected" ? qsTr("USB") : qsTr("Default")
                                                    font.pixelSize: 10
                                                    font.bold: true
                                                    color: modelData.kind === "detected" ? "white" : theme.accentForeground
                                                }
                                            }
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: win.stateLabel(modelData.state)
                                            font.pixelSize: 12
                                            opacity: 0.72
                                            elide: Text.ElideRight
                                        }
                                    }
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.selectIndex(index)
                                    onDoubleClicked: {
                                        backend.selectIndex(index)
                                        if (modelData.kind === "detected")
                                            win.openAddDialog(modelData)
                                    }
                                }
                            }
                        }

                        Label {
                            anchors.centerIn: parent
                            width: parent.width - 32
                            visible: backend.items.length === 0
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            text: qsTr("No printers found")
                            opacity: 0.6
                        }
                    }
                }
            }

            Rectangle {
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: win.dividerColor
            }

            // Right pane: CUPS alert, active printer/device detail, and status bar.
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                Rectangle {
                    Layout.fillWidth: true
                    visible: !backend.cupsAvailable
                    implicitHeight: cupsWarnCol.implicitHeight + 20
                    color: Qt.rgba(theme.colors.red.r, theme.colors.red.g, theme.colors.red.b, 0.16)

                    ColumnLayout {
                        id: cupsWarnCol
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 4

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("CUPS printing service is not running.")
                            font.bold: true
                            color: theme.colors.red
                            wrapMode: Text.Wrap
                        }
                        Label {
                            Layout.fillWidth: true
                            text: backend.cupsError !== "" ? backend.cupsError : qsTr("Start it with: sudo systemctl enable --now cups")
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                        }
                    }
                }

                StackLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    currentIndex: win.paneMode

                    // Mode 0: Empty state.
                    Item {
                        ColumnLayout {
                            anchors.centerIn: parent
                            width: Math.min(parent.width - 64, 420)
                            spacing: 14

                            Label {
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignHCenter
                                text: qsTr("No printer selected")
                                font.pixelSize: 22
                                font.bold: true
                                wrapMode: Text.Wrap
                            }

                            Label {
                                Layout.fillWidth: true
                                horizontalAlignment: Text.AlignHCenter
                                text: qsTr("Plug in a USB printer to detect it automatically, or press N to add a printer manually.")
                                opacity: 0.75
                                wrapMode: Text.Wrap
                            }

                            Button {
                                id: emptyAddButton
                                objectName: "emptyAddButton"
                                Layout.alignment: Qt.AlignHCenter
                                Layout.topMargin: 6
                                text: qsTr("Add printer")
                                highlighted: true
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: win.openAddDialog(null)
                                contentItem: Label {
                                    text: emptyAddButton.text
                                    font: emptyAddButton.font
                                    color: theme.accentForeground
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                    }

                    // Mode 1: Configured printer detail and print queue.
                    Item {
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 28
                            spacing: 18

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 10

                                Label {
                                    objectName: "detailTitle"
                                    Layout.fillWidth: true
                                    text: win.selected.title || ""
                                    font.pixelSize: 26
                                    font.bold: true
                                    elide: Text.ElideRight
                                }

                                Rectangle {
                                    visible: win.selected.isDefault === true
                                    radius: Math.min(4, theme.radius)
                                    color: theme.accent
                                    implicitWidth: defBadge.implicitWidth + 14
                                    implicitHeight: defBadge.implicitHeight + 6

                                    Label {
                                        id: defBadge
                                        anchors.centerIn: parent
                                        text: qsTr("Default")
                                        font.pixelSize: 12
                                        font.bold: true
                                        color: theme.accentForeground
                                    }
                                }

                                Rectangle {
                                    radius: Math.min(4, theme.radius)
                                    color: Qt.rgba(win.stateColor(win.selected.state || "idle").r,
                                                   win.stateColor(win.selected.state || "idle").g,
                                                   win.stateColor(win.selected.state || "idle").b, 0.18)
                                    implicitWidth: stateBadge.implicitWidth + 14
                                    implicitHeight: stateBadge.implicitHeight + 6

                                    Label {
                                        id: stateBadge
                                        anchors.centerIn: parent
                                        text: win.stateLabel(win.selected.state || "idle")
                                        font.pixelSize: 12
                                        font.bold: true
                                        color: win.stateColor(win.selected.state || "idle")
                                    }
                                }
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: infoGrid.implicitHeight + 24
                                radius: theme.radius
                                color: win.surfaceTint
                                border.color: win.dividerColor

                                GridLayout {
                                    id: infoGrid
                                    anchors.fill: parent
                                    anchors.margins: 12
                                    columns: 2
                                    columnSpacing: 16
                                    rowSpacing: 8

                                    Label {
                                        text: qsTr("Driver")
                                        opacity: 0.68
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: (win.selected.model || "") !== "" ? win.selected.model : qsTr("System PPD")
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        text: qsTr("Device URI")
                                        opacity: 0.68
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: win.selected.uri || ""
                                        elide: Text.ElideMiddle
                                    }

                                    Label {
                                        visible: (win.selected.stateMessage || "") !== ""
                                        text: qsTr("Status")
                                        opacity: 0.68
                                    }
                                    Label {
                                        visible: (win.selected.stateMessage || "") !== ""
                                        Layout.fillWidth: true
                                        text: win.selected.stateMessage || ""
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }

                            Flow {
                                Layout.fillWidth: true
                                spacing: 10

                                Button {
                                    id: testPageButton
                                    objectName: "testPageButton"
                                    text: qsTr("Print test page")
                                    highlighted: true
                                    enabled: !backend.busy && win.selected.enabled === true
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: backend.printTestPageForSelected()
                                    contentItem: Label {
                                        text: testPageButton.text
                                        font: testPageButton.font
                                        color: theme.accentForeground
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                }

                                Button {
                                    objectName: "defaultButton"
                                    text: qsTr("Set as default")
                                    enabled: !backend.busy && win.selected.isDefault !== true
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: backend.setSelectedAsDefault()
                                }

                                Button {
                                    objectName: "pauseButton"
                                    text: win.selected.enabled === true ? qsTr("Pause") : qsTr("Resume")
                                    enabled: !backend.busy
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: backend.toggleSelectedEnabled()
                                }

                                Button {
                                    objectName: "removeButton"
                                    text: qsTr("Remove")
                                    enabled: !backend.busy
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: confirmRemoveDialog.open()
                                }
                            }

                            Label {
                                objectName: "queueHeader"
                                Layout.fillWidth: true
                                text: qsTr("%Ln print jobs", "", backend.selectedJobCount)
                                font.pixelSize: 15
                                font.bold: true
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                radius: theme.radius
                                color: win.surfaceTint
                                border.color: win.dividerColor

                                ListView {
                                    id: jobList
                                    objectName: "jobList"
                                    anchors.fill: parent
                                    anchors.margins: 8
                                    clip: true
                                    spacing: 4
                                    model: backend.selectedJobs

                                    delegate: Rectangle {
                                        required property var modelData
                                        width: ListView.view.width
                                        height: 48
                                        radius: Math.min(4, theme.radius)
                                        color: "transparent"

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 8
                                            anchors.rightMargin: 8
                                            spacing: 10

                                            ColumnLayout {
                                                Layout.fillWidth: true
                                                spacing: 2

                                                Label {
                                                    Layout.fillWidth: true
                                                    text: modelData.id
                                                    font.bold: true
                                                    elide: Text.ElideRight
                                                }
                                                Label {
                                                    Layout.fillWidth: true
                                                    text: qsTr("%1 · %2").arg(modelData.owner).arg(win.formatSize(modelData.sizeBytes, translator.language))
                                                    font.pixelSize: 12
                                                    opacity: 0.7
                                                    elide: Text.ElideRight
                                                }
                                            }

                                            Button {
                                                text: qsTr("Cancel")
                                                enabled: !backend.busy
                                                Material.roundedScale: theme.radius
                                                focusPolicy: Qt.NoFocus
                                                onClicked: backend.cancelJob(modelData.id)
                                            }
                                        }
                                    }
                                }

                                Label {
                                    anchors.centerIn: parent
                                    visible: backend.selectedJobCount === 0
                                    text: qsTr("No active print jobs")
                                    opacity: 0.65
                                }
                            }
                        }
                    }

                    // Mode 2: Detected USB or network printer ready to set up.
                    Item {
                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 28
                            spacing: 18

                            Rectangle {
                                radius: Math.min(4, theme.radius)
                                color: Qt.rgba(theme.colors.blue.r, theme.colors.blue.g, theme.colors.blue.b, 0.18)
                                implicitWidth: detectedBadge.implicitWidth + 14
                                implicitHeight: detectedBadge.implicitHeight + 6

                                Label {
                                    id: detectedBadge
                                    anchors.centerIn: parent
                                    text: (win.selected.transport || "usb") === "usb"
                                          ? qsTr("Detected USB printer")
                                          : qsTr("Detected network printer")
                                    font.pixelSize: 12
                                    font.bold: true
                                    color: theme.colors.blue
                                }
                            }

                            Label {
                                objectName: "detectedTitle"
                                Layout.fillWidth: true
                                text: win.selected.title || ""
                                font.pixelSize: 26
                                font.bold: true
                                wrapMode: Text.Wrap
                            }

                            Label {
                                Layout.fillWidth: true
                                text: qsTr("This printer is plugged in and ready to be added to CUPS.")
                                opacity: 0.78
                                wrapMode: Text.Wrap
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                implicitHeight: detectedGrid.implicitHeight + 24
                                radius: theme.radius
                                color: win.surfaceTint
                                border.color: win.dividerColor

                                GridLayout {
                                    id: detectedGrid
                                    anchors.fill: parent
                                    anchors.margins: 12
                                    columns: 2
                                    columnSpacing: 16
                                    rowSpacing: 8

                                    Label {
                                        visible: (win.selected.manufacturer || "") !== ""
                                        text: qsTr("Manufacturer")
                                        opacity: 0.68
                                    }
                                    Label {
                                        visible: (win.selected.manufacturer || "") !== ""
                                        Layout.fillWidth: true
                                        text: win.selected.manufacturer || ""
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        visible: (win.selected.serial || "") !== ""
                                        text: qsTr("Serial")
                                        opacity: 0.68
                                    }
                                    Label {
                                        visible: (win.selected.serial || "") !== ""
                                        Layout.fillWidth: true
                                        text: win.selected.serial || ""
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        text: qsTr("Device URI")
                                        opacity: 0.68
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: win.selected.uri || ""
                                        elide: Text.ElideMiddle
                                    }
                                }
                            }

                            Button {
                                id: setupDetectedButton
                                objectName: "setupDetectedButton"
                                text: qsTr("Set up printer")
                                highlighted: true
                                enabled: !backend.busy && backend.cupsAvailable
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: win.openAddDialog(win.selected)
                                contentItem: Label {
                                    text: setupDetectedButton.text
                                    font: setupDetectedButton.font
                                    color: theme.accentForeground
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }

                            Item { Layout.fillHeight: true }
                        }
                    }
                }

                // Bottom status strip.
                Rectangle {
                    Layout.fillWidth: true
                    visible: backend.statusMessage !== ""
                    implicitHeight: statusRow.implicitHeight + 16
                    color: backend.statusIsError
                           ? Qt.rgba(theme.colors.red.r, theme.colors.red.g, theme.colors.red.b, 0.14)
                           : win.surfaceTint

                    Rectangle {
                        anchors.top: parent.top
                        anchors.left: parent.left
                        anchors.right: parent.right
                        height: 1
                        color: win.dividerColor
                    }

                    RowLayout {
                        id: statusRow
                        anchors.fill: parent
                        anchors.leftMargin: 16
                        anchors.rightMargin: 12
                        anchors.topMargin: 8
                        anchors.bottomMargin: 8
                        spacing: 10

                        Label {
                            id: statusLabel
                            objectName: "statusLabel"
                            Layout.fillWidth: true
                            text: backend.statusMessage
                            color: backend.statusIsError ? theme.colors.red : theme.foreground
                            wrapMode: Text.Wrap
                        }

                        ToolButton {
                            text: qsTr("Dismiss")
                            font.pixelSize: 12
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: backend.clearStatus()
                        }
                    }
                }
            }
        }
    }

    // Add / Set up printer dialog.
    Dialog {
        id: addDialog
        objectName: "addDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        title: qsTr("Add printer")
        Material.roundedScale: theme.radius
        property string chosenDriverPpd: ""
        property string chosenDriverLabel: ""

        function selectDriverAt(index) {
            if (index < 0 || index >= backend.drivers.length) {
                driverList.currentIndex = -1
                chosenDriverPpd = ""
                chosenDriverLabel = ""
                return
            }
            driverList.currentIndex = index
            chosenDriverPpd = backend.drivers[index].ppd
            chosenDriverLabel = backend.drivers[index].description
            driverList.positionViewAtIndex(index, ListView.Contain)
        }

        function syncDriverSelection() {
            if (backend.drivers.length === 0) {
                selectDriverAt(-1)
                return
            }
            if (chosenDriverPpd !== "") {
                for (let i = 0; i < backend.drivers.length; ++i) {
                    if (backend.drivers[i].ppd === chosenDriverPpd) {
                        driverList.currentIndex = i
                        chosenDriverLabel = backend.drivers[i].description
                        return
                    }
                }
            }
            selectDriverAt(0)
        }

        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }
        onOpened: nameField.forceActiveFocus()

        ColumnLayout {
            implicitWidth: Math.min(win.width - 96, 560)
            spacing: 10
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Choose a detected device or enter a URI.")
                    font.pixelSize: 12
                    opacity: 0.72
                    wrapMode: Text.Wrap
                }

                Button {
                    text: backend.scanning ? qsTr("Scanning…") : qsTr("Scan network")
                    enabled: !backend.scanning
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: backend.scanDevices()
                }
            }

            Flow {
                Layout.fillWidth: true
                visible: backend.detectedDevices.length > 0
                spacing: 6

                Repeater {
                    model: backend.detectedDevices
                    delegate: Button {
                        required property var modelData
                        text: modelData.displayName
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: {
                            nameField.text = modelData.suggestedName
                            uriField.text = modelData.uri
                            uriField.cursorPosition = 0
                            descField.text = modelData.displayName
                            backend.setDriverHint(modelData.manufacturer + " " + modelData.product + " " + modelData.displayName)
                            addDialog.selectDriverAt(0)
                        }
                    }
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                TextField {
                    id: nameField
                    objectName: "nameField"
                    Layout.fillWidth: true
                    placeholderText: qsTr("Printer name")
                }

                TextField {
                    id: descField
                    objectName: "descField"
                    Layout.fillWidth: true
                    placeholderText: qsTr("Description (optional)")
                }
            }

            TextField {
                id: uriField
                objectName: "uriField"
                Layout.fillWidth: true
                placeholderText: qsTr("Device URI (usb:// or ipp://)")
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8

                TextField {
                    id: driverFilterField
                    objectName: "driverFilterField"
                    Layout.fillWidth: true
                    placeholderText: qsTr("Filter drivers")
                    onTextChanged: backend.setDriverFilter(text)
                    Keys.onDownPressed: {
                        if (backend.drivers.length > 0)
                            addDialog.selectDriverAt(Math.min(driverList.currentIndex + 1, backend.drivers.length - 1))
                    }
                    Keys.onUpPressed: {
                        if (backend.drivers.length > 0)
                            addDialog.selectDriverAt(Math.max(driverList.currentIndex - 1, 0))
                    }
                }

                Button {
                    objectName: "choosePpdButton"
                    text: qsTr("PPD file…")
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: backend.choosePpdFile(win)
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: backend.pickedPpdPath !== ""
                implicitHeight: ppdRow.implicitHeight + 12
                radius: Math.min(4, theme.radius)
                color: win.surfaceTint
                border.color: theme.accent

                RowLayout {
                    id: ppdRow
                    anchors.fill: parent
                    anchors.margins: 6
                    spacing: 8

                    Label {
                        objectName: "pickedPpdLabel"
                        Layout.fillWidth: true
                        text: qsTr("Using PPD file: %1").arg(win.fileNameOf(backend.pickedPpdPath))
                        elide: Text.ElideMiddle
                    }

                    ToolButton {
                        text: qsTr("Clear")
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: backend.clearPickedPpd()
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 140
                visible: backend.pickedPpdPath === ""
                radius: Math.min(4, theme.radius)
                color: win.surfaceTint
                border.color: win.dividerColor

                ListView {
                    id: driverList
                    objectName: "driverList"
                    anchors.fill: parent
                    anchors.margins: 4
                    clip: true
                    spacing: 2
                    model: backend.drivers
                    ScrollBar.vertical: ScrollBar {
                        policy: ScrollBar.AsNeeded
                    }

                    delegate: Rectangle {
                        id: driverRow
                        required property int index
                        required property var modelData
                        readonly property bool isChosen: modelData.ppd === addDialog.chosenDriverPpd
                        width: ListView.view.width
                        height: 34
                        radius: Math.min(4, theme.radius)
                        color: isChosen
                               ? theme.colors.selection
                               : (driverMouse.containsMouse ? Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.08) : "transparent")

                        Rectangle {
                            visible: driverRow.isChosen
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.bottom: parent.bottom
                            width: 3
                            color: theme.accent
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 10
                            spacing: 8

                            Label {
                                Layout.fillWidth: true
                                text: modelData.description
                                font.bold: driverRow.isChosen
                                elide: Text.ElideRight
                            }

                            Label {
                                visible: driverRow.isChosen
                                text: "\u2713"
                                color: theme.accent
                                font.bold: true
                            }
                        }

                        MouseArea {
                            id: driverMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            preventStealing: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: addDialog.selectDriverAt(index)
                        }
                    }
                }

                Label {
                    anchors.centerIn: parent
                    visible: backend.drivers.length === 0
                    text: backend.loadingDrivers ? qsTr("Loading drivers…") : qsTr("No matching drivers")
                    opacity: 0.65
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                CheckBox {
                    id: defaultCheck
                    Layout.fillWidth: true
                    text: qsTr("Set as default printer")
                    checked: true
                }

                Button {
                    text: qsTr("Cancel")
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: addDialog.close()
                }

                Button {
                    id: confirmAddButton
                    objectName: "confirmAddButton"
                    text: qsTr("Add printer")
                    highlighted: true
                    enabled: !backend.busy
                             && nameField.text.trim() !== ""
                             && uriField.text.trim() !== ""
                             && (backend.pickedPpdPath !== "" || addDialog.chosenDriverPpd !== "")
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: {
                        const ppd = backend.pickedPpdPath === "" ? addDialog.chosenDriverPpd : ""
                        backend.addPrinter(nameField.text, uriField.text, ppd, backend.pickedPpdPath, descField.text, defaultCheck.checked)
                    }
                    contentItem: Label {
                        text: confirmAddButton.text
                        font: confirmAddButton.font
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }
    }

    // Confirm remove printer dialog: Escape cancels and loses nothing.
    Dialog {
        id: confirmRemoveDialog
        objectName: "confirmRemoveDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        title: qsTr("Remove printer")
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            implicitWidth: 360
            spacing: 16
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                Layout.fillWidth: true
                text: qsTr("Remove %1 from CUPS? Active jobs for this printer will be cancelled.").arg(win.selected.title || "")
                wrapMode: Text.Wrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Item { Layout.fillWidth: true }

                Button {
                    text: qsTr("Cancel")
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: confirmRemoveDialog.close()
                }

                Button {
                    id: confirmRemoveBtn
                    objectName: "confirmRemoveButton"
                    text: qsTr("Remove")
                    highlighted: true
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: {
                        confirmRemoveDialog.close()
                        backend.removeSelectedPrinter()
                    }
                    contentItem: Label {
                        text: confirmRemoveBtn.text
                        font: confirmRemoveBtn.font
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 8
            // A popup is not an Item and doesn't inherit the window's
            // mirroring, so its content opts in.
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "Space", action: qsTr("Set up printer or print test page") },
                    { keys: "N", action: qsTr("Add a printer") },
                    { keys: "T", action: qsTr("Print test page") },
                    { keys: "D", action: qsTr("Set as default printer") },
                    { keys: "P", action: qsTr("Pause or resume printer") },
                    { keys: "Del", action: qsTr("Remove selected printer") },
                    { keys: "R", action: qsTr("Refresh printers") },
                    { keys: "Up / Down", action: qsTr("Select printer") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 84
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }
        }
    }
}
