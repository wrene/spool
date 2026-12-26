import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1020
    height: 680
    minimumWidth: 740
    minimumHeight: 520
    visible: true
    title: "Spool"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    onActiveChanged: backend.windowActive = active

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property color surfaceTint: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, theme.light ? 0.04 : 0.05)
    readonly property color surfaceRaised: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, theme.light ? 0.07 : 0.08)
    readonly property color dividerColor: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.12)
    readonly property var selected: backend.selectedItem || ({})
    readonly property bool hasSelection: backend.selectedIndex >= 0 && selected.kind !== undefined
    readonly property bool selectedIsPrinter: hasSelection && selected.kind === "printer"
    readonly property bool selectedIsDetected: hasSelection && selected.kind === "detected"
    readonly property bool selectedHasScanner: selectedIsPrinter && backend.selectedScanner.available === true
    // 0: empty state, 1: configured printer detail, 2: detected device setup card
    readonly property int paneMode: selectedIsPrinter ? 1 : (selectedIsDetected ? 2 : 0)

    property string detailTab: "printer" // "printer" or "scan"
    property string queueTab: "active"   // "active" or "recent"
    property bool settingsOpen: false
    property bool extraSuppliesOpen: false

    // Scan tab form state
    property string scanSource: "Auto"
    property string scanColor: "Colour"
    property int scanDpi: 300
    property string scanPageSize: "A4"
    property string scanFormat: "PDF"
    property bool scanOpenAfter: true

    // Inline defaults form state (synced whenever selection/options change)
    property string optColorMode: "color"
    property string optDuplex: "none"
    property string optPaperSize: "A4"
    property string optQuality: "normal"

    // Quick print dialog form state
    property int printCopies: 1
    property string printColorMode: "color"
    property string printDuplex: "none"
    property string printPaperSize: "A4"

    // Single-key shortcuts are disabled while a modal dialog or text field owns the keyboard.
    readonly property bool typing: addDialog.opened || confirmRemoveDialog.opened || quickPrintDialog.opened || snmpHostField.activeFocus

    function syncPrinterOptionsFromBackend() {
        const opts = backend.selectedOptions || ({})
        optColorMode = opts.colorMode || "color"
        optDuplex = opts.duplex || "none"
        optPaperSize = opts.paperSize || "A4"
        optQuality = opts.quality || "normal"

        const sc = backend.selectedScanner || ({})
        if (!sc.available && detailTab === "scan")
            detailTab = "printer"
        if (sc.sources && sc.sources.length > 0 && sc.sources.indexOf(scanSource) < 0)
            scanSource = sc.sources[0]
        if (sc.colorModes && sc.colorModes.length > 0 && sc.colorModes.indexOf(scanColor) < 0)
            scanColor = sc.colorModes[0]
        if (sc.resolutions && sc.resolutions.length > 0 && sc.resolutions.indexOf(scanDpi) < 0)
            scanDpi = sc.resolutions[0]
        if (sc.formats && sc.formats.length > 0 && sc.formats.indexOf(scanFormat) < 0)
            scanFormat = sc.formats[0]
    }

    function openQuickPrintDialog() {
        const opts = backend.selectedOptions || ({})
        printCopies = 1
        printColorMode = opts.colorMode || "color"
        printDuplex = opts.duplex || "none"
        printPaperSize = opts.paperSize || "A4"
        pageRangeField.text = ""
        quickPrintDialog.open()
    }

    function stateColor(state) {
        if (state === "printing")
            return theme.accent
        if (state === "paused")
            return theme.colors.orange
        if (state === "error" || state === "offline")
            return theme.colors.red
        if (state === "sleeping")
            return Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.55)
        if (state === "unconfigured")
            return theme.colors.blue
        return theme.colors.green
    }

    function stateIcon(state) {
        if (state === "error")
            return "warning"
        if (state === "offline")
            return "offline"
        if (state === "sleeping")
            return "moon"
        if (state === "paused")
            return "pause"
        return "printer"
    }

    function stateLabel(state) {
        if (state === "printing")
            return qsTr("Printing")
        if (state === "paused")
            return qsTr("Paused")
        if (state === "sleeping")
            return qsTr("Sleeping")
        if (state === "offline")
            return qsTr("Offline")
        if (state === "error")
            return qsTr("Attention")
        if (state === "unconfigured")
            return qsTr("Ready to set up")
        return qsTr("Ready")
    }

    function jobSubtitle(job, lang) {
        void lang
        const sizeStr = formatSize(job.sizeBytes || 0, lang)
        if (job.completed) {
            if (job.submitted && job.submitted !== "")
                return qsTr("%1 · %2").arg(job.submitted).arg(sizeStr)
            return sizeStr
        }
        if (job.state === "printing") {
            if ((job.pagesCompleted || 0) > 0 && (job.totalPages || 0) > 0)
                return qsTr("Printing · page %1 of %2").arg(job.pagesCompleted).arg(job.totalPages)
            if ((job.pagesCompleted || 0) > 0)
                return qsTr("Printing · page %1").arg(job.pagesCompleted)
            return qsTr("Printing · %1").arg(sizeStr)
        }
        if (job.state === "held")
            return qsTr("Held · %1").arg(sizeStr)
        return qsTr("Waiting · %1").arg(sizeStr)
    }

    function scanSourceLabel(src) {
        if (src === "Auto")
            return qsTr("Auto")
        if (src === "Glass")
            return qsTr("Glass")
        if (src === "Feeder")
            return qsTr("Feeder")
        return src
    }

    function scanColorLabel(mode) {
        if (mode === "Colour")
            return qsTr("Colour")
        if (mode === "Grey")
            return qsTr("Grey")
        if (mode === "B&W")
            return qsTr("B&W")
        return mode
    }

    function scanPageSizeLabel(size) {
        if (size === "Max")
            return qsTr("Max")
        return size
    }

    function formatSize(bytes, lang) {
        void lang
        if (bytes >= 1048576)
            return qsTr("%1 MB").arg((bytes / 1048576).toLocaleString(Qt.locale(), 'f', 1))
        if (bytes >= 1024)
            return qsTr("%1 KB").arg((bytes / 1024).toLocaleString(Qt.locale(), 'f', 0))
        return qsTr("%1 B").arg(Number(bytes).toLocaleString(Qt.locale(), 'f', 0))
    }

    function formatPercent(val, lang) {
        void lang
        return qsTr("%1%").arg(Number(val).toLocaleString(Qt.locale(), 'f', 0))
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

    Component.onCompleted: syncPrinterOptionsFromBackend()

    Connections {
        target: backend
        function onPrinterAdded() {
            if (addDialog.opened)
                addDialog.close()
        }
        function onDriversChanged() {
            addDialog.syncDriverSelection()
        }
        function onSelectionChanged() {
            win.syncPrinterOptionsFromBackend()
        }
        function onStateChanged() {
            win.syncPrinterOptionsFromBackend()
        }
        function onQuickPrintRequested() {
            if (win.selectedIsPrinter && backend.pendingPrintFile !== "")
                win.openQuickPrintDialog()
        }
    }

    Shortcut { sequence: "?"; enabled: !win.typing; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; enabled: !win.typing; onActivated: Qt.quit() }
    Shortcut { sequence: "Space"; enabled: !win.typing && !help.opened; onActivated: win.runPrimaryAction() }
    Shortcut { sequence: "N"; enabled: !win.typing && !help.opened; onActivated: win.openAddDialog(win.selectedIsDetected ? win.selected : null) }
    Shortcut { sequence: "R"; enabled: !win.typing && !help.opened; onActivated: backend.refresh() }
    Shortcut { sequence: "T"; enabled: !win.typing && !help.opened && win.selectedIsPrinter && win.selected.enabled; onActivated: backend.requestTestPageForSelected() }
    Shortcut { sequence: "C"; enabled: !win.typing && !help.opened && win.selectedIsPrinter && win.selected.enabled; onActivated: backend.printColorTestPageForSelected() }
    Shortcut { sequence: "O"; enabled: !win.typing && !help.opened && win.selectedIsPrinter && win.selected.enabled; onActivated: backend.choosePrintFile(win) }
    Shortcut { sequence: "D"; enabled: !win.typing && !help.opened && win.selectedIsPrinter && !win.selected.isDefault; onActivated: backend.setSelectedAsDefault() }
    Shortcut { sequence: "P"; enabled: !win.typing && !help.opened && win.selectedIsPrinter; onActivated: backend.toggleSelectedEnabled() }
    Shortcut { sequence: "W"; enabled: !win.typing && !help.opened && win.selectedIsPrinter; onActivated: backend.openSelectedWebPage() }
    Shortcut { sequence: "E"; enabled: !win.typing && !help.opened && win.selectedIsPrinter; onActivated: win.settingsOpen = !win.settingsOpen }
    Shortcut { sequence: "S"; enabled: !win.typing && !help.opened && win.selectedHasScanner; onActivated: win.detailTab = (win.detailTab === "scan" ? "printer" : "scan") }
    Shortcut { sequence: "Tab"; enabled: !win.typing && !help.opened && win.selectedHasScanner; onActivated: win.detailTab = (win.detailTab === "scan" ? "printer" : "scan") }
    Shortcut { sequence: "X"; enabled: !win.typing && !help.opened && win.selectedIsPrinter && backend.selectedJobCount > 0; onActivated: backend.cancelSelectedJob() }
    Shortcut { sequence: "Delete"; enabled: !win.typing && !help.opened && win.selectedIsPrinter; onActivated: confirmRemoveDialog.open() }
    Shortcut { sequence: "Up"; enabled: !win.typing && !help.opened; onActivated: backend.selectPrevious() }
    Shortcut { sequence: "Down"; enabled: !win.typing && !help.opened; onActivated: backend.selectNext() }
    Shortcut { sequence: "K"; enabled: !win.typing && !help.opened; onActivated: backend.selectPrevious() }
    Shortcut { sequence: "J"; enabled: !win.typing && !help.opened; onActivated: backend.selectNext() }

    function tonerBarColor(supply) {
        if (supply.isLow)
            return theme.colors.red
        if ((supply.colorHex || "").toUpperCase() === "#D4D4D8" && theme.light)
            return "#3F3F46"
        return supply.colorHex || theme.accent
    }

    // Inline pill button component for segmented selectors (Scan & Defaults).
    component PillOption: Rectangle {
        id: pill
        property string label: ""
        property bool active: false
        signal clicked()

        radius: Math.min(4, theme.radius)
        color: active ? theme.colors.selection : "transparent"
        border.color: active ? theme.accent : win.dividerColor
        implicitWidth: pillLbl.implicitWidth + 22
        implicitHeight: 30

        Label {
            id: pillLbl
            anchors.centerIn: parent
            text: pill.label
            textFormat: Text.PlainText
            font.pixelSize: 12
            font.bold: pill.active
            color: pill.active ? theme.foreground : Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.78)
        }

        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.PointingHandCursor
            onClicked: pill.clicked()
        }
    }

    // Inline icon action button matching Omarchy's crisp bordered aesthetic.
    component ActionCardButton: Rectangle {
        id: abtn
        property string iconName: "printer"
        property string label: ""
        property string keyHint: ""
        property bool accentActive: false
        property bool dangerActive: false
        property bool buttonEnabled: true
        signal clicked()

        radius: Math.min(4, theme.radius)
        implicitWidth: abtnRow.implicitWidth + 24
        implicitHeight: 40
        opacity: buttonEnabled ? 1.0 : 0.45
        color: accentActive
               ? theme.accent
               : (dangerActive
                  ? Qt.rgba(theme.colors.red.r, theme.colors.red.g, theme.colors.red.b, 0.16)
                  : (abtnMouse.containsMouse && buttonEnabled ? win.surfaceRaised : win.surfaceTint))
        border.color: accentActive
                      ? theme.accent
                      : (dangerActive ? theme.colors.red : win.dividerColor)

        RowLayout {
            id: abtnRow
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 12
            spacing: 8

            SpoolIcon {
                name: abtn.iconName
                size: 15
                color: abtn.accentActive ? theme.accentForeground
                                         : (abtn.dangerActive ? theme.colors.red : theme.foreground)
            }

            Label {
                Layout.fillWidth: true
                text: abtn.label
                textFormat: Text.PlainText
                font.pixelSize: 13
                font.bold: abtn.accentActive
                color: abtn.accentActive ? theme.accentForeground
                                         : (abtn.dangerActive ? theme.colors.red : theme.foreground)
                elide: Text.ElideRight
            }

            Rectangle {
                visible: abtn.keyHint !== ""
                radius: Math.min(3, theme.radius)
                color: abtn.accentActive
                       ? Qt.rgba(theme.accentForeground.r, theme.accentForeground.g, theme.accentForeground.b, 0.16)
                       : Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.08)
                implicitWidth: hintLbl.implicitWidth + 10
                implicitHeight: 18

                Label {
                    id: hintLbl
                    anchors.centerIn: parent
                    text: abtn.keyHint
                    textFormat: Text.PlainText
                    font.pixelSize: 10
                    font.bold: true
                    color: abtn.accentActive ? theme.accentForeground : theme.foreground
                    opacity: abtn.accentActive ? 0.9 : 0.55
                }
            }
        }

        MouseArea {
            id: abtnMouse
            anchors.fill: parent
            hoverEnabled: true
            enabled: abtn.buttonEnabled
            cursorShape: Qt.PointingHandCursor
            onClicked: abtn.clicked()
        }
    }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        id: rootContent
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // Left pane: configured printers and detected USB devices.
            Rectangle {
                Layout.preferredWidth: 310
                Layout.fillHeight: true
                color: win.surfaceTint

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    RowLayout {
                        Layout.fillWidth: true
                        Layout.margins: 14
                        spacing: 8

                        SpoolIcon {
                            name: "printer"
                            size: 18
                            color: theme.accent
                        }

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
                            implicitWidth: 34
                            implicitHeight: 32
                            ToolTip.visible: hovered
                            ToolTip.text: qsTr("Refresh")
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: backend.refresh()
                            contentItem: Item {
                                SpoolIcon {
                                    anchors.centerIn: parent
                                    name: "refresh"
                                    size: 15
                                    color: theme.foreground
                                }
                            }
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
                                id: sidebarCard
                                required property int index
                                required property var modelData
                                readonly property bool hasMiniSupplies: modelData.miniSupplies && modelData.miniSupplies.length > 0
                                width: ListView.view.width
                                height: hasMiniSupplies ? 76 : 64
                                radius: Math.min(4, theme.radius)
                                color: index === backend.selectedIndex
                                       ? theme.colors.selection
                                       : (cardDrop.containsDrag
                                          ? Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.16)
                                          : (cardMouse.containsMouse ? win.surfaceRaised : "transparent"))
                                border.color: cardDrop.containsDrag ? theme.accent : "transparent"

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    anchors.topMargin: 10
                                    anchors.bottomMargin: 8
                                    spacing: 6

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 10

                                        // Semantic status indicator dot (pulses when printing).
                                        Rectangle {
                                            id: statusDot
                                            Layout.preferredWidth: 9
                                            Layout.preferredHeight: 9
                                            radius: 5
                                            color: win.stateColor(sidebarCard.modelData.state)

                                            SequentialAnimation on opacity {
                                                running: sidebarCard.modelData.state === "printing"
                                                loops: Animation.Infinite
                                                NumberAnimation { from: 1.0; to: 0.35; duration: 700; easing.type: Easing.InOutSine }
                                                NumberAnimation { from: 0.35; to: 1.0; duration: 700; easing.type: Easing.InOutSine }
                                            }
                                        }

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            spacing: 2

                                            RowLayout {
                                                Layout.fillWidth: true
                                                spacing: 6

                                                Label {
                                                    Layout.fillWidth: true
                                                    text: sidebarCard.modelData.title
                                                    textFormat: Text.PlainText
                                                    font.pixelSize: 13
                                                    font.bold: true
                                                    elide: Text.ElideRight
                                                }

                                                // Active job count badge
                                                Rectangle {
                                                    visible: (sidebarCard.modelData.jobCount || 0) > 0
                                                    radius: 9
                                                    color: Qt.rgba(theme.accent.r, theme.accent.g, theme.accent.b, 0.22)
                                                    implicitWidth: Math.max(18, jobCountLbl.implicitWidth + 8)
                                                    implicitHeight: 18

                                                    Label {
                                                        id: jobCountLbl
                                                        anchors.centerIn: parent
                                                        text: String(sidebarCard.modelData.jobCount || 0)
                                                        textFormat: Text.PlainText
                                                        font.pixelSize: 10
                                                        font.bold: true
                                                        color: theme.accent
                                                    }
                                                }

                                                // Default or Detected transport badge
                                                Rectangle {
                                                    visible: sidebarCard.modelData.isDefault === true || sidebarCard.modelData.kind === "detected"
                                                    radius: Math.min(4, theme.radius)
                                                    color: sidebarCard.modelData.kind === "detected" ? theme.colors.blue : theme.accent
                                                    implicitWidth: badgeText.implicitWidth + 10
                                                    implicitHeight: badgeText.implicitHeight + 4

                                                    Label {
                                                        id: badgeText
                                                        anchors.centerIn: parent
                                                        text: sidebarCard.modelData.kind === "detected" ? qsTr("USB") : qsTr("Default")
                                                        font.pixelSize: 10
                                                        font.bold: true
                                                        color: sidebarCard.modelData.kind === "detected" ? "white" : theme.accentForeground
                                                    }
                                                }
                                            }

                                            RowLayout {
                                                Layout.fillWidth: true
                                                spacing: 5

                                                SpoolIcon {
                                                    name: sidebarCard.modelData.transport === "usb" ? "usb" : "wifi"
                                                    size: 11
                                                    color: theme.foreground
                                                    opacity: 0.58
                                                }

                                                Label {
                                                    Layout.fillWidth: true
                                                    text: {
                                                        const base = sidebarCard.modelData.hasAlert && sidebarCard.modelData.stateReason
                                                                     ? sidebarCard.modelData.stateReason
                                                                     : win.stateLabel(sidebarCard.modelData.state)
                                                        if (sidebarCard.modelData.loadedPaper && !sidebarCard.modelData.hasAlert)
                                                            return qsTr("%1 · %2").arg(base).arg(sidebarCard.modelData.loadedPaper)
                                                        return base
                                                    }
                                                    textFormat: Text.PlainText
                                                    font.pixelSize: 11
                                                    color: sidebarCard.modelData.hasAlert ? theme.colors.red : theme.foreground
                                                    opacity: sidebarCard.modelData.hasAlert ? 0.95 : 0.7
                                                    elide: Text.ElideRight
                                                }
                                            }
                                        }
                                    }

                                    // Mini CMYK toner bars right on the sidebar card.
                                    RowLayout {
                                        visible: sidebarCard.hasMiniSupplies
                                        Layout.fillWidth: true
                                        Layout.leftMargin: 19
                                        spacing: 4

                                        Repeater {
                                            model: sidebarCard.modelData.miniSupplies || []
                                            delegate: Rectangle {
                                                required property var modelData
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: 4
                                                radius: 2
                                                color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.14)

                                                Rectangle {
                                                    anchors.left: parent.left
                                                    anchors.top: parent.top
                                                    anchors.bottom: parent.bottom
                                                    width: Math.max(2, parent.width * Math.min(100, Math.max(0, modelData.level)) / 100)
                                                    radius: 2
                                                    color: win.tonerBarColor(modelData)
                                                }
                                            }
                                        }
                                    }
                                }

                                MouseArea {
                                    id: cardMouse
                                    anchors.fill: parent
                                    hoverEnabled: true
                                    onClicked: backend.selectIndex(sidebarCard.index)
                                    onDoubleClicked: {
                                        backend.selectIndex(sidebarCard.index)
                                        if (sidebarCard.modelData.kind === "detected")
                                            win.openAddDialog(sidebarCard.modelData)
                                    }
                                }

                                DropArea {
                                    id: cardDrop
                                    anchors.fill: parent
                                    enabled: sidebarCard.modelData.kind === "printer"
                                    onDropped: function(drop) {
                                        if (drop.hasUrls) {
                                            drop.acceptProposedAction()
                                            backend.acceptDroppedUrls(drop.urls, sidebarCard.index)
                                        }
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
                            textFormat: Text.PlainText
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

                            SpoolIcon {
                                Layout.alignment: Qt.AlignHCenter
                                name: "printer"
                                size: 42
                                color: theme.foreground
                                opacity: 0.35
                            }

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

                    // Mode 1: Configured printer detail, toner, scan tab, and print queue.
                    Flickable {
                        id: detailFlick
                        clip: true
                        contentWidth: width
                        contentHeight: detailColumn.implicitHeight + 48
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                        ColumnLayout {
                            id: detailColumn
                            width: detailFlick.width - 48
                            x: 24
                            y: 22
                            spacing: 16

                            // Segmented top tabs (Printer | Scan) when an AirScan eSCL scanner is available.
                            RowLayout {
                                visible: win.selectedHasScanner
                                Layout.fillWidth: true
                                spacing: 8

                                Rectangle {
                                    objectName: "printerTabButton"
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 36
                                    radius: Math.min(4, theme.radius)
                                    color: win.detailTab === "printer" ? theme.colors.selection : "transparent"
                                    border.color: win.detailTab === "printer" ? theme.accent : win.dividerColor

                                    RowLayout {
                                        anchors.centerIn: parent
                                        spacing: 8
                                        SpoolIcon { name: "printer"; size: 15; color: theme.foreground }
                                        Label {
                                            text: qsTr("Printer")
                                            font.pixelSize: 13
                                            font.bold: win.detailTab === "printer"
                                        }
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: win.detailTab = "printer"
                                    }
                                }

                                Rectangle {
                                    objectName: "scanTabButton"
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 36
                                    radius: Math.min(4, theme.radius)
                                    color: win.detailTab === "scan" ? theme.colors.selection : "transparent"
                                    border.color: win.detailTab === "scan" ? theme.accent : win.dividerColor

                                    RowLayout {
                                        anchors.centerIn: parent
                                        spacing: 8
                                        SpoolIcon { name: "scanner"; size: 15; color: theme.foreground }
                                        Label {
                                            text: qsTr("Scan")
                                            font.pixelSize: 13
                                            font.bold: win.detailTab === "scan"
                                        }
                                    }
                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: win.detailTab = "scan"
                                    }
                                }
                            }

                            // Printer Header
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 10

                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 3

                                    Label {
                                        objectName: "detailTitle"
                                        Layout.fillWidth: true
                                        text: win.selected.title || ""
                                        textFormat: Text.PlainText
                                        font.pixelSize: 24
                                        font.bold: true
                                        elide: Text.ElideRight
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 6

                                        SpoolIcon {
                                            name: win.selected.transport === "usb" ? "usb" : "wifi"
                                            size: 12
                                            color: theme.foreground
                                            opacity: 0.6
                                        }

                                        Label {
                                            Layout.fillWidth: true
                                            text: (win.selected.model || "") !== "" ? win.selected.model : (win.selected.uri || "")
                                            textFormat: Text.PlainText
                                            font.pixelSize: 12
                                            opacity: 0.68
                                            elide: Text.ElideRight
                                        }
                                    }
                                }

                                // Loaded Paper Pill
                                Rectangle {
                                    visible: (win.selected.loadedPaper || "") !== ""
                                    radius: Math.min(4, theme.radius)
                                    color: win.surfaceTint
                                    border.color: win.dividerColor
                                    implicitWidth: paperRow.implicitWidth + 14
                                    implicitHeight: 26

                                    RowLayout {
                                        id: paperRow
                                        anchors.centerIn: parent
                                        spacing: 5
                                        SpoolIcon { name: "paper"; size: 12; color: theme.foreground; opacity: 0.72 }
                                        Label {
                                            text: win.selected.loadedPaper || ""
                                            textFormat: Text.PlainText
                                            font.pixelSize: 11
                                            font.bold: true
                                            opacity: 0.85
                                        }
                                    }
                                }

                                // Default Pill
                                Rectangle {
                                    visible: win.selected.isDefault === true
                                    radius: Math.min(4, theme.radius)
                                    color: theme.accent
                                    implicitWidth: defBadge.implicitWidth + 14
                                    implicitHeight: 26

                                    Label {
                                        id: defBadge
                                        anchors.centerIn: parent
                                        text: qsTr("Default")
                                        font.pixelSize: 11
                                        font.bold: true
                                        color: theme.accentForeground
                                    }
                                }

                                // Semantic Status Pill
                                Rectangle {
                                    radius: Math.min(4, theme.radius)
                                    color: Qt.rgba(win.stateColor(win.selected.state || "idle").r,
                                                   win.stateColor(win.selected.state || "idle").g,
                                                   win.stateColor(win.selected.state || "idle").b, 0.18)
                                    implicitWidth: stateBadgeRow.implicitWidth + 16
                                    implicitHeight: 26

                                    RowLayout {
                                        id: stateBadgeRow
                                        anchors.centerIn: parent
                                        spacing: 5
                                        SpoolIcon {
                                            name: win.stateIcon(win.selected.state || "idle")
                                            size: 12
                                            color: win.stateColor(win.selected.state || "idle")
                                        }
                                        Label {
                                            text: win.stateLabel(win.selected.state || "idle")
                                            font.pixelSize: 11
                                            font.bold: true
                                            color: win.stateColor(win.selected.state || "idle")
                                        }
                                    }
                                }
                            }

                            // Dedicated Problem Alert Banner
                            Rectangle {
                                objectName: "alertBanner"
                                Layout.fillWidth: true
                                visible: win.selected.hasAlert === true && (win.selected.stateReason || win.selected.stateMessage || "") !== ""
                                implicitHeight: alertRow.implicitHeight + 18
                                radius: Math.min(4, theme.radius)
                                color: Qt.rgba(theme.colors.red.r, theme.colors.red.g, theme.colors.red.b, 0.14)
                                border.color: Qt.rgba(theme.colors.red.r, theme.colors.red.g, theme.colors.red.b, 0.45)

                                RowLayout {
                                    id: alertRow
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    spacing: 10

                                    SpoolIcon {
                                        name: "warning"
                                        size: 16
                                        color: theme.colors.red
                                    }

                                    Label {
                                        Layout.fillWidth: true
                                        text: (win.selected.stateReason || "") !== "" ? win.selected.stateReason : (win.selected.stateMessage || "")
                                        textFormat: Text.PlainText
                                        color: theme.colors.red
                                        font.pixelSize: 13
                                        font.bold: true
                                        wrapMode: Text.Wrap
                                    }
                                }
                            }

                            // === PRINTER TAB CONTENT ===
                            ColumnLayout {
                                visible: win.detailTab === "printer"
                                Layout.fillWidth: true
                                spacing: 14

                                // Toner & Supplies Card (always visible: live CMYK bars when available, or USB SNMP setup)
                                Rectangle {
                                    objectName: "tonerCard"
                                    Layout.fillWidth: true
                                    implicitHeight: tonerCol.implicitHeight + 24
                                    radius: Math.min(4, theme.radius)
                                    color: win.surfaceTint
                                    border.color: win.dividerColor

                                    ColumnLayout {
                                        id: tonerCol
                                        anchors.fill: parent
                                        anchors.margins: 14
                                        spacing: 10

                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label {
                                                Layout.fillWidth: true
                                                text: qsTr("TONER")
                                                font.pixelSize: 11
                                                font.bold: true
                                                font.letterSpacing: 0.8
                                                opacity: 0.6
                                            }
                                            Label {
                                                visible: backend.selectedPrimarySupplies.length > 0 && win.selected.suppliesFresh === true
                                                text: qsTr("just now")
                                                font.pixelSize: 11
                                                opacity: 0.55
                                            }
                                            Label {
                                                visible: backend.selectedPrimarySupplies.length === 0
                                                text: (win.selected.snmpHost || "") !== ""
                                                      ? qsTr("No SNMP reply from %1").arg(win.selected.snmpHost || "")
                                                      : qsTr("Unavailable over USB")
                                                textFormat: Text.PlainText
                                                font.pixelSize: 11
                                                opacity: 0.6
                                            }
                                        }

                                        Repeater {
                                            model: backend.selectedPrimarySupplies
                                            delegate: RowLayout {
                                                required property var modelData
                                                Layout.fillWidth: true
                                                spacing: 12

                                                Label {
                                                    Layout.preferredWidth: 82
                                                    text: modelData.name
                                                    textFormat: Text.PlainText
                                                    font.pixelSize: 13
                                                    color: modelData.isLow ? theme.colors.red : theme.foreground
                                                    elide: Text.ElideRight
                                                }

                                                Rectangle {
                                                    Layout.fillWidth: true
                                                    Layout.preferredHeight: 8
                                                    radius: 4
                                                    color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.12)

                                                    Rectangle {
                                                        anchors.left: parent.left
                                                        anchors.top: parent.top
                                                        anchors.bottom: parent.bottom
                                                        width: Math.max(4, parent.width * Math.min(100, Math.max(0, modelData.level)) / 100)
                                                        radius: 4
                                                        color: win.tonerBarColor(modelData)
                                                        Behavior on width { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
                                                    }
                                                }

                                                Label {
                                                    Layout.preferredWidth: 44
                                                    horizontalAlignment: Text.AlignRight
                                                    text: win.formatPercent(modelData.level, translator.language)
                                                    textFormat: Text.PlainText
                                                    font.pixelSize: 13
                                                    font.bold: modelData.isLow
                                                    color: modelData.isLow ? theme.colors.red : theme.foreground
                                                }
                                            }
                                        }

                                        // When USB/HBPL driver does not report marker-levels, show honest CMYK state + Wi-Fi SNMP setup
                                        ColumnLayout {
                                            objectName: "usbTonerFallback"
                                            visible: backend.selectedPrimarySupplies.length === 0
                                            Layout.fillWidth: true
                                            spacing: 8

                                            Repeater {
                                                model: backend.selectedOptions.supportsColor !== false
                                                       ? [
                                                             { label: qsTr("Black"), swatch: theme.light ? "#3F3F46" : "#D4D4D8" },
                                                             { label: qsTr("Cyan"), swatch: "#00BCD4" },
                                                             { label: qsTr("Magenta"), swatch: "#E91E63" },
                                                             { label: qsTr("Yellow"), swatch: "#FFD600" }
                                                         ]
                                                       : [{ label: qsTr("Black"), swatch: theme.light ? "#3F3F46" : "#D4D4D8" }]
                                                delegate: RowLayout {
                                                    required property var modelData
                                                    Layout.fillWidth: true
                                                    spacing: 12
                                                    opacity: 0.55

                                                    RowLayout {
                                                        Layout.fillWidth: false
                                                        Layout.preferredWidth: 88
                                                        spacing: 6
                                                        Rectangle {
                                                            Layout.preferredWidth: 8
                                                            Layout.preferredHeight: 8
                                                            radius: 4
                                                            color: modelData.swatch
                                                        }
                                                        Label {
                                                            Layout.fillWidth: true
                                                            text: modelData.label
                                                            textFormat: Text.PlainText
                                                            font.pixelSize: 12
                                                            elide: Text.ElideRight
                                                        }
                                                    }

                                                    Rectangle {
                                                        Layout.fillWidth: true
                                                        Layout.preferredWidth: 1
                                                        Layout.preferredHeight: 6
                                                        radius: 3
                                                        color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.14)
                                                    }

                                                    Label {
                                                        Layout.preferredWidth: 32
                                                        horizontalAlignment: Text.AlignRight
                                                        text: "—"
                                                        font.pixelSize: 12
                                                    }
                                                }
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                Layout.topMargin: 2
                                                text: qsTr("USB drivers like foo2hbpl do not report toner levels. Enter the printer's Wi-Fi IP to read live CMYK levels via SNMP.")
                                                font.pixelSize: 11
                                                opacity: 0.7
                                                wrapMode: Text.Wrap
                                            }

                                            RowLayout {
                                                Layout.fillWidth: true
                                                spacing: 8

                                                TextField {
                                                    id: snmpHostField
                                                    objectName: "snmpHostField"
                                                    Layout.fillWidth: true
                                                    text: win.selected.snmpHost || ""
                                                    placeholderText: qsTr("Printer Wi-Fi IP (e.g. 192.168.2.50)")
                                                    onAccepted: backend.setSelectedSnmpHost(text)
                                                }

                                                Button {
                                                    objectName: "checkSnmpButton"
                                                    text: qsTr("Check SNMP")
                                                    enabled: !backend.busy && snmpHostField.text.trim() !== ""
                                                    Material.roundedScale: theme.radius
                                                    focusPolicy: Qt.NoFocus
                                                    onClicked: backend.setSelectedSnmpHost(snmpHostField.text)
                                                }

                                                ToolButton {
                                                    visible: (win.selected.snmpHost || "") !== ""
                                                    text: qsTr("Clear")
                                                    Material.roundedScale: theme.radius
                                                    focusPolicy: Qt.NoFocus
                                                    onClicked: {
                                                        snmpHostField.text = ""
                                                        backend.setSelectedSnmpHost("")
                                                    }
                                                }
                                            }
                                        }

                                        // Extra consumables (drum, fuser, waste)
                                        ColumnLayout {
                                            visible: backend.selectedExtraSupplies.length > 0
                                            Layout.fillWidth: true
                                            spacing: 8

                                            Rectangle {
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: 1
                                                color: win.dividerColor
                                            }

                                            RowLayout {
                                                Layout.fillWidth: true
                                                Label {
                                                    Layout.fillWidth: true
                                                    text: qsTr("MAINTENANCE SUPPLIES")
                                                    font.pixelSize: 10
                                                    font.bold: true
                                                    font.letterSpacing: 0.8
                                                    opacity: 0.55
                                                }
                                                Label {
                                                    text: win.extraSuppliesOpen ? qsTr("Hide") : qsTr("Show")
                                                    font.pixelSize: 11
                                                    color: theme.accent
                                                    MouseArea {
                                                        anchors.fill: parent
                                                        cursorShape: Qt.PointingHandCursor
                                                        onClicked: win.extraSuppliesOpen = !win.extraSuppliesOpen
                                                    }
                                                }
                                            }

                                            Repeater {
                                                model: win.extraSuppliesOpen ? backend.selectedExtraSupplies : []
                                                delegate: RowLayout {
                                                    required property var modelData
                                                    Layout.fillWidth: true
                                                    spacing: 12

                                                    Label {
                                                        Layout.preferredWidth: 110
                                                        text: modelData.name
                                                        textFormat: Text.PlainText
                                                        font.pixelSize: 12
                                                        opacity: 0.8
                                                        elide: Text.ElideRight
                                                    }

                                                    Rectangle {
                                                        Layout.fillWidth: true
                                                        Layout.preferredHeight: 6
                                                        radius: 3
                                                        color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.12)

                                                        Rectangle {
                                                            anchors.left: parent.left
                                                            anchors.top: parent.top
                                                            anchors.bottom: parent.bottom
                                                            width: Math.max(4, parent.width * Math.min(100, Math.max(0, modelData.level)) / 100)
                                                            radius: 3
                                                            color: modelData.isLow ? theme.colors.red : modelData.colorHex
                                                        }
                                                    }

                                                    Label {
                                                        Layout.preferredWidth: 44
                                                        horizontalAlignment: Text.AlignRight
                                                        text: win.formatPercent(modelData.level, translator.language)
                                                        textFormat: Text.PlainText
                                                        font.pixelSize: 12
                                                        opacity: 0.8
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }

                                // Structured Action Button Grid
                                ColumnLayout {
                                    Layout.fillWidth: true
                                    spacing: 8

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8

                                        ActionCardButton {
                                            objectName: "printFileButton"
                                            Layout.fillWidth: true
                                            Layout.preferredWidth: 1
                                            iconName: "upload"
                                            label: qsTr("Print file…")
                                            keyHint: "O"
                                            accentActive: true
                                            buttonEnabled: !backend.busy && win.selected.enabled === true
                                            onClicked: backend.choosePrintFile(win)
                                        }

                                        ActionCardButton {
                                            objectName: "testPageButton"
                                            Layout.fillWidth: true
                                            Layout.preferredWidth: 1
                                            iconName: "testpage"
                                            label: backend.confirmingTestPage ? qsTr("Click again to print") : qsTr("Test page")
                                            keyHint: "T"
                                            accentActive: backend.confirmingTestPage
                                            buttonEnabled: !backend.busy && win.selected.enabled === true
                                            onClicked: backend.requestTestPageForSelected()
                                        }
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 8

                                        ActionCardButton {
                                            objectName: "pauseButton"
                                            Layout.fillWidth: true
                                            Layout.preferredWidth: 1
                                            iconName: win.selected.enabled === true ? "pause" : "play"
                                            label: win.selected.enabled === true ? qsTr("Pause") : qsTr("Resume")
                                            keyHint: "P"
                                            buttonEnabled: !backend.busy
                                            onClicked: backend.toggleSelectedEnabled()
                                        }

                                        ActionCardButton {
                                            objectName: "webPageButton"
                                            Layout.fillWidth: true
                                            Layout.preferredWidth: 1
                                            iconName: "globe"
                                            label: qsTr("Web page")
                                            keyHint: "W"
                                            buttonEnabled: (win.selected.webUrl || "") !== ""
                                            onClicked: backend.openSelectedWebPage()
                                        }

                                        ActionCardButton {
                                            objectName: "settingsButton"
                                            Layout.fillWidth: true
                                            Layout.preferredWidth: 1
                                            iconName: "sliders"
                                            label: qsTr("Settings")
                                            keyHint: "E"
                                            accentActive: win.settingsOpen
                                            onClicked: win.settingsOpen = !win.settingsOpen
                                        }
                                    }
                                }

                                // Inline Settings, Defaults & Printer Info Drawer
                                Rectangle {
                                    objectName: "settingsDrawer"
                                    Layout.fillWidth: true
                                    visible: win.settingsOpen
                                    implicitHeight: settingsCol.implicitHeight + 24
                                    radius: Math.min(4, theme.radius)
                                    color: win.surfaceTint
                                    border.color: win.dividerColor

                                    ColumnLayout {
                                        id: settingsCol
                                        anchors.fill: parent
                                        anchors.margins: 14
                                        spacing: 12

                                        Label {
                                            text: qsTr("PRINTER DEFAULTS")
                                            font.pixelSize: 11
                                            font.bold: true
                                            font.letterSpacing: 0.8
                                            opacity: 0.6
                                        }

                                        // Color Mode
                                        RowLayout {
                                            Layout.fillWidth: true
                                            visible: backend.selectedOptions.supportsColor !== false
                                            Label { Layout.fillWidth: true; text: qsTr("Color mode"); font.pixelSize: 13 }
                                            PillOption { label: qsTr("Colour"); active: win.optColorMode === "color"; onClicked: win.optColorMode = "color" }
                                            PillOption { label: qsTr("Monochrome"); active: win.optColorMode === "mono"; onClicked: win.optColorMode = "mono" }
                                        }

                                        // Duplex
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label { Layout.fillWidth: true; text: qsTr("Two-sided"); font.pixelSize: 13 }
                                            PillOption { label: qsTr("Off"); active: win.optDuplex === "none"; onClicked: win.optDuplex = "none" }
                                            PillOption { label: qsTr("Long edge"); active: win.optDuplex === "long-edge"; onClicked: win.optDuplex = "long-edge" }
                                            PillOption { label: qsTr("Short edge"); active: win.optDuplex === "short-edge"; onClicked: win.optDuplex = "short-edge" }
                                        }

                                        // Paper Size
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label { Layout.fillWidth: true; text: qsTr("Paper size"); font.pixelSize: 13 }
                                            Repeater {
                                                model: (backend.selectedOptions.supportedPaperSizes && backend.selectedOptions.supportedPaperSizes.length > 0)
                                                       ? backend.selectedOptions.supportedPaperSizes.slice(0, 4)
                                                       : ["A4", "Letter", "Legal"]
                                                delegate: PillOption {
                                                    required property var modelData
                                                    label: modelData
                                                    active: win.optPaperSize === modelData
                                                    onClicked: win.optPaperSize = modelData
                                                }
                                            }
                                        }

                                        // Quality
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label { Layout.fillWidth: true; text: qsTr("Quality"); font.pixelSize: 13 }
                                            PillOption { label: qsTr("Draft"); active: win.optQuality === "draft"; onClicked: win.optQuality = "draft" }
                                            PillOption { label: qsTr("Normal"); active: win.optQuality === "normal"; onClicked: win.optQuality = "normal" }
                                            PillOption { label: qsTr("High"); active: win.optQuality === "high"; onClicked: win.optQuality = "high" }
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8
                                            Item { Layout.fillWidth: true }
                                            Button {
                                                id: saveDefaultsBtn
                                                objectName: "saveDefaultsButton"
                                                text: qsTr("Save defaults")
                                                highlighted: true
                                                enabled: !backend.busy
                                                Material.roundedScale: theme.radius
                                                focusPolicy: Qt.NoFocus
                                                onClicked: backend.saveSelectedOptions(win.optColorMode, win.optDuplex, win.optPaperSize, win.optQuality)
                                                contentItem: Label {
                                                    text: saveDefaultsBtn.text
                                                    font.pixelSize: 12
                                                    font.bold: true
                                                    color: theme.accentForeground
                                                    horizontalAlignment: Text.AlignHCenter
                                                    verticalAlignment: Text.AlignVCenter
                                                }
                                            }
                                        }

                                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.dividerColor }

                                        // Notifications & Privacy
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label { Layout.fillWidth: true; text: qsTr("Desktop notifications"); font.pixelSize: 13 }
                                            Switch {
                                                checked: backend.notificationsEnabled
                                                focusPolicy: Qt.NoFocus
                                                onToggled: backend.notificationsEnabled = checked
                                            }
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            visible: backend.notificationsEnabled
                                            Label { Layout.fillWidth: true; text: qsTr("Include document titles in notifications"); font.pixelSize: 12; opacity: 0.78 }
                                            Switch {
                                                checked: backend.notifyJobNames
                                                focusPolicy: Qt.NoFocus
                                                onToggled: backend.notifyJobNames = checked
                                            }
                                        }

                                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.dividerColor }

                                        // Device details + Set default / Remove
                                        GridLayout {
                                            Layout.fillWidth: true
                                            columns: 2
                                            columnSpacing: 14
                                            rowSpacing: 6

                                            Label { text: qsTr("Driver"); font.pixelSize: 12; opacity: 0.65 }
                                            Label {
                                                Layout.fillWidth: true
                                                text: (win.selected.model || "") !== "" ? win.selected.model : qsTr("System PPD")
                                                textFormat: Text.PlainText
                                                font.pixelSize: 12
                                                elide: Text.ElideRight
                                            }

                                            Label { text: qsTr("Device URI"); font.pixelSize: 12; opacity: 0.65 }
                                            Label {
                                                Layout.fillWidth: true
                                                text: win.selected.uri || ""
                                                textFormat: Text.PlainText
                                                font.pixelSize: 12
                                                elide: Text.ElideMiddle
                                            }
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8

                                            ActionCardButton {
                                                objectName: "colorTestButton"
                                                visible: backend.selectedOptions.supportsColor !== false
                                                Layout.fillWidth: true
                                                Layout.preferredWidth: 1
                                                iconName: "palette"
                                                label: qsTr("CMYK test")
                                                keyHint: "C"
                                                buttonEnabled: !backend.busy && win.selected.enabled === true
                                                onClicked: backend.printColorTestPageForSelected()
                                            }

                                            ActionCardButton {
                                                objectName: "defaultButton"
                                                Layout.fillWidth: true
                                                Layout.preferredWidth: 1
                                                iconName: "star"
                                                label: qsTr("Set as default")
                                                keyHint: "D"
                                                buttonEnabled: !backend.busy && win.selected.isDefault !== true
                                                onClicked: backend.setSelectedAsDefault()
                                            }

                                            ActionCardButton {
                                                objectName: "removeButton"
                                                Layout.fillWidth: true
                                                Layout.preferredWidth: 1
                                                iconName: "trash"
                                                label: qsTr("Remove")
                                                keyHint: "Del"
                                                dangerActive: true
                                                buttonEnabled: !backend.busy
                                                onClicked: confirmRemoveDialog.open()
                                            }
                                        }
                                    }
                                }

                                // Print Queue Card (Active | Recent)
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: queueCol.implicitHeight + 24
                                    radius: Math.min(4, theme.radius)
                                    color: win.surfaceTint
                                    border.color: win.dividerColor

                                    ColumnLayout {
                                        id: queueCol
                                        anchors.fill: parent
                                        anchors.margins: 14
                                        spacing: 10

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8

                                            Label {
                                                objectName: "queueHeader"
                                                Layout.fillWidth: true
                                                text: win.queueTab === "active"
                                                      ? qsTr("%Ln print jobs", "", backend.selectedJobCount)
                                                      : qsTr("Recent jobs")
                                                font.pixelSize: 13
                                                font.bold: true
                                            }

                                            PillOption {
                                                label: qsTr("Active")
                                                active: win.queueTab === "active"
                                                onClicked: win.queueTab = "active"
                                            }

                                            PillOption {
                                                objectName: "recentQueueTab"
                                                label: qsTr("Recent")
                                                active: win.queueTab === "recent"
                                                onClicked: win.queueTab = "recent"
                                            }
                                        }

                                        // Active Jobs List
                                        ColumnLayout {
                                            visible: win.queueTab === "active"
                                            Layout.fillWidth: true
                                            spacing: 6

                                            Repeater {
                                                model: backend.selectedJobs
                                                delegate: Rectangle {
                                                    id: jobRow
                                                    required property int index
                                                    required property var modelData
                                                    readonly property bool isPrinting: modelData.state === "printing"
                                                    readonly property bool isHeld: modelData.state === "held"
                                                    Layout.fillWidth: true
                                                    implicitHeight: jobRowInner.implicitHeight + 14
                                                    radius: Math.min(4, theme.radius)
                                                    color: index === backend.selectedJobIndex
                                                           ? Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.06)
                                                           : "transparent"

                                                    ColumnLayout {
                                                        id: jobRowInner
                                                        anchors.fill: parent
                                                        anchors.leftMargin: 8
                                                        anchors.rightMargin: 8
                                                        anchors.topMargin: 7
                                                        anchors.bottomMargin: 7
                                                        spacing: 6

                                                        RowLayout {
                                                            Layout.fillWidth: true
                                                            spacing: 10

                                                            SpoolIcon {
                                                                name: jobRow.modelData.fileType || "doc"
                                                                size: 16
                                                                color: jobRow.isPrinting ? theme.accent : theme.foreground
                                                                opacity: jobRow.isPrinting ? 1.0 : 0.72
                                                            }

                                                            ColumnLayout {
                                                                Layout.fillWidth: true
                                                                spacing: 2

                                                                Label {
                                                                    Layout.fillWidth: true
                                                                    text: jobRow.modelData.title || jobRow.modelData.id
                                                                    textFormat: Text.PlainText
                                                                    font.pixelSize: 13
                                                                    font.bold: jobRow.isPrinting
                                                                    elide: Text.ElideRight
                                                                }
                                                                Label {
                                                                    Layout.fillWidth: true
                                                                    text: win.jobSubtitle(jobRow.modelData, translator.language)
                                                                    textFormat: Text.PlainText
                                                                    font.pixelSize: 11
                                                                    color: jobRow.isHeld ? theme.colors.orange : theme.foreground
                                                                    opacity: jobRow.isHeld ? 0.95 : 0.68
                                                                    elide: Text.ElideRight
                                                                }
                                                            }

                                                            // Hold / Resume Job
                                                            ToolButton {
                                                                implicitWidth: 30
                                                                implicitHeight: 30
                                                                enabled: !backend.busy
                                                                focusPolicy: Qt.NoFocus
                                                                ToolTip.visible: hovered
                                                                ToolTip.text: jobRow.isHeld ? qsTr("Resume job") : qsTr("Hold job")
                                                                Material.roundedScale: theme.radius
                                                                onClicked: jobRow.isHeld ? backend.releaseJob(jobRow.modelData.id) : backend.holdJob(jobRow.modelData.id)
                                                                contentItem: Item {
                                                                    SpoolIcon {
                                                                        anchors.centerIn: parent
                                                                        name: jobRow.isHeld ? "play" : "pause"
                                                                        size: 13
                                                                        color: theme.foreground
                                                                    }
                                                                }
                                                            }

                                                            // Cancel Job
                                                            ToolButton {
                                                                implicitWidth: 30
                                                                implicitHeight: 30
                                                                enabled: !backend.busy
                                                                focusPolicy: Qt.NoFocus
                                                                ToolTip.visible: hovered
                                                                ToolTip.text: qsTr("Cancel")
                                                                Material.roundedScale: theme.radius
                                                                onClicked: backend.cancelJob(jobRow.modelData.id)
                                                                contentItem: Item {
                                                                    SpoolIcon {
                                                                        anchors.centerIn: parent
                                                                        name: "close"
                                                                        size: 13
                                                                        color: theme.colors.red
                                                                    }
                                                                }
                                                            }
                                                        }

                                                        // Thin live progress bar for actively printing jobs.
                                                        Rectangle {
                                                            visible: jobRow.isPrinting && (jobRow.modelData.totalPages || 0) > 0
                                                            Layout.fillWidth: true
                                                            Layout.leftMargin: 26
                                                            Layout.preferredHeight: 3
                                                            radius: 2
                                                            color: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.14)

                                                            Rectangle {
                                                                anchors.left: parent.left
                                                                anchors.top: parent.top
                                                                anchors.bottom: parent.bottom
                                                                width: parent.width * Math.min(1, Math.max(0.08, (jobRow.modelData.pagesCompleted || 0) / Math.max(1, jobRow.modelData.totalPages || 1)))
                                                                radius: 2
                                                                color: theme.accent
                                                            }
                                                        }
                                                    }

                                                    MouseArea {
                                                        anchors.fill: parent
                                                        z: -1
                                                        onClicked: backend.selectJobIndex(jobRow.index)
                                                    }
                                                }
                                            }

                                            // Cancel All Jobs button when >= 2 jobs queued
                                            ActionCardButton {
                                                objectName: "cancelAllJobsButton"
                                                visible: backend.selectedJobCount >= 2
                                                Layout.fillWidth: true
                                                Layout.topMargin: 4
                                                iconName: "close"
                                                label: qsTr("Cancel all jobs")
                                                dangerActive: true
                                                buttonEnabled: !backend.busy
                                                onClicked: backend.cancelAllJobsForSelected()
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                Layout.topMargin: 12
                                                Layout.bottomMargin: 12
                                                horizontalAlignment: Text.AlignHCenter
                                                visible: backend.selectedJobCount === 0
                                                text: qsTr("No active print jobs — drop a file anywhere to print")
                                                font.pixelSize: 12
                                                opacity: 0.62
                                                wrapMode: Text.Wrap
                                            }
                                        }

                                        // Recent / Completed Jobs List
                                        ColumnLayout {
                                            visible: win.queueTab === "recent"
                                            Layout.fillWidth: true
                                            spacing: 6

                                            Repeater {
                                                model: backend.selectedCompletedJobs
                                                delegate: RowLayout {
                                                    required property var modelData
                                                    Layout.fillWidth: true
                                                    spacing: 10

                                                    SpoolIcon {
                                                        name: modelData.fileType || "doc"
                                                        size: 15
                                                        color: theme.foreground
                                                        opacity: 0.65
                                                    }

                                                    ColumnLayout {
                                                        Layout.fillWidth: true
                                                        spacing: 2
                                                        Label {
                                                            Layout.fillWidth: true
                                                            text: modelData.title || modelData.id
                                                            textFormat: Text.PlainText
                                                            font.pixelSize: 13
                                                            elide: Text.ElideRight
                                                        }
                                                        Label {
                                                            Layout.fillWidth: true
                                                            text: win.jobSubtitle(modelData, translator.language)
                                                            textFormat: Text.PlainText
                                                            font.pixelSize: 11
                                                            opacity: 0.65
                                                            elide: Text.ElideRight
                                                        }
                                                    }

                                                    Button {
                                                        text: qsTr("Reprint")
                                                        enabled: !backend.busy && win.selected.enabled === true
                                                        Material.roundedScale: theme.radius
                                                        focusPolicy: Qt.NoFocus
                                                        onClicked: backend.reprintJob(modelData.id)
                                                    }
                                                }
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                Layout.topMargin: 12
                                                Layout.bottomMargin: 12
                                                horizontalAlignment: Text.AlignHCenter
                                                visible: backend.selectedCompletedJobCount === 0
                                                text: qsTr("No recent completed jobs")
                                                font.pixelSize: 12
                                                opacity: 0.62
                                            }
                                        }
                                    }
                                }
                            }

                            // === SCAN TAB CONTENT (AirScan / eSCL) ===
                            ColumnLayout {
                                objectName: "scanTabContent"
                                visible: win.detailTab === "scan" && win.selectedHasScanner
                                Layout.fillWidth: true
                                spacing: 14

                                Label {
                                    Layout.fillWidth: true
                                    text: qsTr("Auto uses the feeder when paper is in it.")
                                    font.pixelSize: 12
                                    opacity: 0.72
                                    wrapMode: Text.Wrap
                                }

                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: scanFormCol.implicitHeight + 28
                                    radius: Math.min(4, theme.radius)
                                    color: win.surfaceTint
                                    border.color: win.dividerColor

                                    ColumnLayout {
                                        id: scanFormCol
                                        anchors.fill: parent
                                        anchors.margins: 14
                                        spacing: 12

                                        // Source
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label { Layout.fillWidth: true; text: qsTr("Source"); font.pixelSize: 13 }
                                            Repeater {
                                                model: backend.selectedScanner.sources || ["Auto", "Glass", "Feeder"]
                                                delegate: PillOption {
                                                    required property var modelData
                                                    label: win.scanSourceLabel(modelData)
                                                    active: win.scanSource === modelData
                                                    onClicked: win.scanSource = modelData
                                                }
                                            }
                                        }

                                        // Colour
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label { Layout.fillWidth: true; text: qsTr("Colour"); font.pixelSize: 13 }
                                            Repeater {
                                                model: backend.selectedScanner.colorModes || ["Colour", "Grey", "B&W"]
                                                delegate: PillOption {
                                                    required property var modelData
                                                    label: win.scanColorLabel(modelData)
                                                    active: win.scanColor === modelData
                                                    onClicked: win.scanColor = modelData
                                                }
                                            }
                                        }

                                        // Quality (dpi)
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label { Layout.fillWidth: true; text: qsTr("Quality (dpi)"); font.pixelSize: 13 }
                                            Repeater {
                                                model: backend.selectedScanner.resolutions || [100, 200, 300, 600]
                                                delegate: PillOption {
                                                    required property var modelData
                                                    label: String(modelData)
                                                    active: win.scanDpi === Number(modelData)
                                                    onClicked: win.scanDpi = Number(modelData)
                                                }
                                            }
                                        }

                                        // Page size
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label { Layout.fillWidth: true; text: qsTr("Page size"); font.pixelSize: 13 }
                                            Repeater {
                                                model: backend.selectedScanner.pageSizes || ["A4", "Letter", "Legal", "Max"]
                                                delegate: PillOption {
                                                    required property var modelData
                                                    label: win.scanPageSizeLabel(modelData)
                                                    active: win.scanPageSize === modelData
                                                    onClicked: win.scanPageSize = modelData
                                                }
                                            }
                                        }

                                        // Format
                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label { Layout.fillWidth: true; text: qsTr("Format"); font.pixelSize: 13 }
                                            Repeater {
                                                model: backend.selectedScanner.formats || ["PDF", "JPEG"]
                                                delegate: PillOption {
                                                    required property var modelData
                                                    label: modelData
                                                    active: win.scanFormat === modelData
                                                    onClicked: win.scanFormat = modelData
                                                }
                                            }
                                        }

                                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: win.dividerColor }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            Label { Layout.fillWidth: true; text: qsTr("Open the file after scanning"); font.pixelSize: 13 }
                                            Switch {
                                                checked: win.scanOpenAfter
                                                focusPolicy: Qt.NoFocus
                                                onToggled: win.scanOpenAfter = checked
                                            }
                                        }
                                    }
                                }

                                // Start / Cancel Scan Button
                                ActionCardButton {
                                    objectName: "startScanButton"
                                    Layout.fillWidth: true
                                    implicitHeight: 44
                                    iconName: backend.scanRunning ? "close" : "scanner"
                                    label: backend.scanRunning
                                           ? (backend.scanProgressText !== "" ? backend.scanProgressText : qsTr("Cancel scan"))
                                           : qsTr("Scan")
                                    accentActive: !backend.scanRunning
                                    dangerActive: backend.scanRunning
                                    onClicked: {
                                        if (backend.scanRunning)
                                            backend.cancelActiveScan()
                                        else
                                            backend.startScanForSelected(win.scanSource, win.scanColor, win.scanDpi,
                                                                         win.scanPageSize, win.scanFormat, win.scanOpenAfter)
                                    }
                                }

                                // Last Scan Card
                                Rectangle {
                                    objectName: "lastScanCard"
                                    Layout.fillWidth: true
                                    visible: backend.lastScanPath !== ""
                                    implicitHeight: lastScanCol.implicitHeight + 24
                                    radius: Math.min(4, theme.radius)
                                    color: win.surfaceTint
                                    border.color: win.dividerColor

                                    ColumnLayout {
                                        id: lastScanCol
                                        anchors.fill: parent
                                        anchors.margins: 14
                                        spacing: 10

                                        Label {
                                            text: qsTr("LAST SCAN")
                                            font.pixelSize: 11
                                            font.bold: true
                                            font.letterSpacing: 0.8
                                            opacity: 0.6
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 10

                                            Image {
                                                visible: backend.lastScanIsImage
                                                source: backend.lastScanIsImage ? ("file://" + backend.lastScanPath) : ""
                                                Layout.preferredWidth: 44
                                                Layout.preferredHeight: 44
                                                fillMode: Image.PreserveAspectCrop
                                                clip: true
                                            }

                                            SpoolIcon {
                                                visible: !backend.lastScanIsImage
                                                name: "pdf"
                                                size: 20
                                                color: theme.accent
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                text: win.fileNameOf(backend.lastScanPath)
                                                textFormat: Text.PlainText
                                                font.pixelSize: 13
                                                elide: Text.ElideMiddle
                                            }
                                        }

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 8

                                            ActionCardButton {
                                                Layout.fillWidth: true
                                                iconName: "open"
                                                label: qsTr("Open")
                                                onClicked: backend.openLocalPath(backend.lastScanPath)
                                            }

                                            ActionCardButton {
                                                Layout.fillWidth: true
                                                iconName: "folder"
                                                label: qsTr("Folder")
                                                onClicked: backend.openLocalPath(backend.lastScanFolder)
                                            }
                                        }
                                    }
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
                                implicitWidth: detectedBadgeRow.implicitWidth + 16
                                implicitHeight: 28

                                RowLayout {
                                    id: detectedBadgeRow
                                    anchors.centerIn: parent
                                    spacing: 6
                                    SpoolIcon {
                                        name: (win.selected.transport || "usb") === "usb" ? "usb" : "wifi"
                                        size: 13
                                        color: theme.colors.blue
                                    }
                                    Label {
                                        text: (win.selected.transport || "usb") === "usb"
                                              ? qsTr("Detected USB printer")
                                              : qsTr("Detected network printer")
                                        font.pixelSize: 12
                                        font.bold: true
                                        color: theme.colors.blue
                                    }
                                }
                            }

                            Label {
                                objectName: "detectedTitle"
                                Layout.fillWidth: true
                                text: win.selected.title || ""
                                textFormat: Text.PlainText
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
                                        textFormat: Text.PlainText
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
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                    }

                                    Label {
                                        text: qsTr("Device URI")
                                        opacity: 0.68
                                    }
                                    Label {
                                        Layout.fillWidth: true
                                        text: win.selected.uri || ""
                                        textFormat: Text.PlainText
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
                            textFormat: Text.PlainText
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

        // Window-wide Drag-and-Drop Print Target
        DropArea {
            id: windowDropArea
            anchors.fill: parent
            enabled: win.selectedIsPrinter && !win.typing
            onDropped: function(drop) {
                if (drop.hasUrls) {
                    drop.acceptProposedAction()
                    backend.acceptDroppedUrls(drop.urls)
                }
            }
        }

        Rectangle {
            anchors.fill: parent
            anchors.margins: 14
            visible: windowDropArea.containsDrag
            radius: Math.max(4, theme.radius)
            color: Qt.rgba(theme.background.r, theme.background.g, theme.background.b, 0.88)
            border.color: theme.accent
            border.width: 2

            ColumnLayout {
                anchors.centerIn: parent
                spacing: 12

                SpoolIcon {
                    Layout.alignment: Qt.AlignHCenter
                    name: "upload"
                    size: 36
                    color: theme.accent
                }

                Label {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("Drop file to print on %1").arg(win.selected.title || "")
                    textFormat: Text.PlainText
                    font.pixelSize: 18
                    font.bold: true
                }
            }
        }
    }

    // Quick Print Dialog (from drag-and-drop or Print file...)
    Dialog {
        id: quickPrintDialog
        objectName: "quickPrintDialog"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        title: qsTr("Print file")
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            implicitWidth: Math.min(win.width - 96, 460)
            spacing: 12
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: filePreviewRow.implicitHeight + 16
                radius: Math.min(4, theme.radius)
                color: win.surfaceTint
                border.color: win.dividerColor

                RowLayout {
                    id: filePreviewRow
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 10

                    Image {
                        visible: backend.pendingPrintIsImage
                        source: backend.pendingPrintIsImage ? ("file://" + backend.pendingPrintFile) : ""
                        Layout.preferredWidth: 44
                        Layout.preferredHeight: 44
                        fillMode: Image.PreserveAspectCrop
                        clip: true
                    }

                    SpoolIcon {
                        visible: !backend.pendingPrintIsImage
                        name: "pdf"
                        size: 22
                        color: theme.accent
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Label {
                            Layout.fillWidth: true
                            text: win.fileNameOf(backend.pendingPrintFile)
                            textFormat: Text.PlainText
                            font.bold: true
                            elide: Text.ElideMiddle
                        }
                        Label {
                            Layout.fillWidth: true
                            text: win.selected.title || ""
                            textFormat: Text.PlainText
                            font.pixelSize: 11
                            opacity: 0.68
                        }
                    }
                }
            }

            // Copies stepper
            RowLayout {
                Layout.fillWidth: true
                Label { Layout.fillWidth: true; text: qsTr("Copies") }
                Button {
                    text: "−"
                    implicitWidth: 36
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: win.printCopies = Math.max(1, win.printCopies - 1)
                }
                Label {
                    Layout.preferredWidth: 32
                    horizontalAlignment: Text.AlignHCenter
                    text: String(win.printCopies)
                    font.bold: true
                }
                Button {
                    text: "+"
                    implicitWidth: 36
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: win.printCopies = Math.min(99, win.printCopies + 1)
                }
            }

            // Color mode
            RowLayout {
                Layout.fillWidth: true
                visible: backend.selectedOptions.supportsColor !== false
                Label { Layout.fillWidth: true; text: qsTr("Color mode") }
                PillOption { label: qsTr("Colour"); active: win.printColorMode === "color"; onClicked: win.printColorMode = "color" }
                PillOption { label: qsTr("Monochrome"); active: win.printColorMode === "mono"; onClicked: win.printColorMode = "mono" }
            }

            // Two-sided
            RowLayout {
                Layout.fillWidth: true
                Label { Layout.fillWidth: true; text: qsTr("Two-sided") }
                PillOption { label: qsTr("Off"); active: win.printDuplex === "none"; onClicked: win.printDuplex = "none" }
                PillOption { label: qsTr("Long edge"); active: win.printDuplex === "long-edge"; onClicked: win.printDuplex = "long-edge" }
                PillOption { label: qsTr("Short edge"); active: win.printDuplex === "short-edge"; onClicked: win.printDuplex = "short-edge" }
            }

            // Paper size
            RowLayout {
                Layout.fillWidth: true
                Label { Layout.fillWidth: true; text: qsTr("Paper size") }
                Repeater {
                    model: (backend.selectedOptions.supportedPaperSizes && backend.selectedOptions.supportedPaperSizes.length > 0)
                           ? backend.selectedOptions.supportedPaperSizes.slice(0, 4)
                           : ["A4", "Letter", "Legal"]
                    delegate: PillOption {
                        required property var modelData
                        label: modelData
                        active: win.printPaperSize === modelData
                        onClicked: win.printPaperSize = modelData
                    }
                }
            }

            TextField {
                id: pageRangeField
                objectName: "pageRangeField"
                Layout.fillWidth: true
                placeholderText: qsTr("Page range (optional, e.g. 1-3, 5)")
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10
                Item { Layout.fillWidth: true }

                Button {
                    text: qsTr("Cancel")
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: {
                        backend.clearPendingPrintFile()
                        quickPrintDialog.close()
                    }
                }

                Button {
                    id: confirmPrintFileBtn
                    objectName: "confirmPrintFileButton"
                    text: qsTr("Print")
                    highlighted: true
                    enabled: !backend.busy && backend.pendingPrintFile !== ""
                    Material.roundedScale: theme.radius
                    focusPolicy: Qt.NoFocus
                    onClicked: {
                        backend.printPendingFile(win.printCopies, win.printColorMode, win.printDuplex,
                                                 win.printPaperSize, pageRangeField.text)
                        quickPrintDialog.close()
                    }
                    contentItem: Label {
                        text: confirmPrintFileBtn.text
                        font: confirmPrintFileBtn.font
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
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
                        textFormat: Text.PlainText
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
                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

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
                                textFormat: Text.PlainText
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
                            onClicked: addDialog.selectDriverAt(driverRow.index)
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
                textFormat: Text.PlainText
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
            spacing: 7
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Repeater {
                model: [
                    { keys: "Space", action: qsTr("Set up printer or print test page") },
                    { keys: "O", action: qsTr("Print a file") },
                    { keys: "N", action: qsTr("Add a printer") },
                    { keys: "T", action: qsTr("Print test page (press twice)") },
                    { keys: "C", action: qsTr("Print CMYK color test page") },
                    { keys: "P", action: qsTr("Pause or resume printer") },
                    { keys: "W", action: qsTr("Open printer web page") },
                    { keys: "E", action: qsTr("Toggle printer settings") },
                    { keys: "S / Tab", action: qsTr("Switch Printer and Scan tabs") },
                    { keys: "X", action: qsTr("Cancel selected print job") },
                    { keys: "D", action: qsTr("Set as default printer") },
                    { keys: "Del", action: qsTr("Remove selected printer") },
                    { keys: "R", action: qsTr("Refresh printers") },
                    { keys: "J / K / ↑↓", action: qsTr("Select printer") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 94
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
