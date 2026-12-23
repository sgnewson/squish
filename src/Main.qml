import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1120
    height: 740
    minimumWidth: 720
    minimumHeight: 500
    visible: true
    title: backend.loaded ? backend.bookTitle + " — Squish" : "Squish"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property bool typing: focusField.activeFocus
    property bool showOutline: true
    property bool restoringAnchor: false
    property bool anchorFlash: false

    Timer {
        id: flashTimer
        interval: 650
        onTriggered: win.anchorFlash = false
    }

    function restoreViewportTo(row, fraction) {
        if (readerList.count === 0)
            return
        win.restoringAnchor = true
        const clampedRow = Math.max(0, Math.min(row, readerList.count - 1))
        readerList.positionViewAtIndex(clampedRow, ListView.Beginning)
        const delegateItem = readerList.itemAtIndex(clampedRow)
        if (delegateItem) {
            const targetY = delegateItem.y + fraction * delegateItem.height - 48
            const maxY = Math.max(0, readerList.contentHeight - readerList.height)
            readerList.contentY = Math.max(0, Math.min(targetY, maxY))
        }
        win.anchorFlash = true
        flashTimer.restart()
        Qt.callLater(function() { win.restoringAnchor = false })
    }

    function stepAnchorRow(delta) {
        if (readerList.count === 0)
            return
        const next = Math.max(0, Math.min(backend.anchorRow + delta, readerList.count - 1))
        backend.updateAnchorFromRow(next, 0.0)
        restoreViewportTo(next, 0.0)
    }

    function tierLabel(tier) {
        if (tier === "title")
            return qsTr("TITLE")
        if (tier === "gist")
            return qsTr("GIST")
        if (tier === "summary")
            return qsTr("SUMMARY")
        return qsTr("FULL")
    }

    Connections {
        target: backend
        function onAnchorRestored(row, fraction) {
            win.restoreViewportTo(row, fraction)
        }
    }

    // Keyboard shortcuts (single-key shortcuts disable while typing in the focus filter).
    Shortcut { sequence: "?"; enabled: !win.typing; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; enabled: !win.typing; onActivated: Qt.quit() }
    Shortcut { sequence: "T"; enabled: !win.typing; onActivated: win.showOutline = !win.showOutline }
    Shortcut { sequence: "O"; enabled: !win.typing; onActivated: backend.openFileDialog() }
    Shortcut { sequence: "R"; enabled: !win.typing; onActivated: backend.resetOverrides() }
    Shortcut { sequence: "/"; enabled: !win.typing; onActivated: focusField.forceActiveFocus() }
    Shortcut {
        sequence: "Escape"
        onActivated: {
            if (help.opened)
                help.close()
            else if (focusField.activeFocus)
                focusField.focus = false
        }
    }

    // Expand / compress global book length while preserving reading location.
    Shortcut { sequence: "="; enabled: !win.typing && backend.loaded; onActivated: backend.stepLength(1.45) }
    Shortcut { sequence: "+"; enabled: !win.typing && backend.loaded; onActivated: backend.stepLength(1.45) }
    Shortcut { sequence: "]"; enabled: !win.typing && backend.loaded; onActivated: backend.stepLength(1.45) }
    Shortcut { sequence: "-"; enabled: !win.typing && backend.loaded; onActivated: backend.stepLength(0.69) }
    Shortcut { sequence: "["; enabled: !win.typing && backend.loaded; onActivated: backend.stepLength(0.69) }

    // Length presets (1..5).
    Shortcut { sequence: "1"; enabled: !win.typing && backend.loaded; onActivated: backend.setPreset(1) }
    Shortcut { sequence: "2"; enabled: !win.typing && backend.loaded; onActivated: backend.setPreset(2) }
    Shortcut { sequence: "3"; enabled: !win.typing && backend.loaded; onActivated: backend.setPreset(3) }
    Shortcut { sequence: "4"; enabled: !win.typing && backend.loaded; onActivated: backend.setPreset(4) }
    Shortcut { sequence: "5"; enabled: !win.typing && backend.loaded; onActivated: backend.setPreset(5) }

    // Passage navigation & local expand/collapse.
    Shortcut { sequence: "J"; enabled: !win.typing && backend.loaded; onActivated: win.stepAnchorRow(1) }
    Shortcut { sequence: "Down"; enabled: !win.typing && backend.loaded; onActivated: win.stepAnchorRow(1) }
    Shortcut { sequence: "K"; enabled: !win.typing && backend.loaded; onActivated: win.stepAnchorRow(-1) }
    Shortcut { sequence: "Up"; enabled: !win.typing && backend.loaded; onActivated: win.stepAnchorRow(-1) }
    Shortcut { sequence: "Space"; enabled: !win.typing && backend.loaded; onActivated: backend.toggleExpandRow(backend.anchorRow) }
    Shortcut { sequence: "Backspace"; enabled: !win.typing && backend.loaded; onActivated: backend.collapseRow(backend.anchorRow) }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Top bar: book info, location indicator, focus filter, and length squish controls.
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: headerCol.implicitHeight + 20
                color: theme.colors.lighter_background || theme.background

                ColumnLayout {
                    id: headerCol
                    anchors.fill: parent
                    anchors.leftMargin: 16
                    anchors.rightMargin: 16
                    anchors.topMargin: 10
                    anchors.bottomMargin: 10
                    spacing: 8

                    // Row 1: Title, live location breadcrumb, focus filter, actions.
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10

                        ToolButton {
                            objectName: "outlineToggle"
                            text: win.showOutline ? "☰" : "≡"
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            onClicked: win.showOutline = !win.showOutline
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 1

                            Label {
                                objectName: "bookTitle"
                                Layout.fillWidth: true
                                text: backend.loaded ? backend.bookTitle : qsTr("No book loaded")
                                font.pixelSize: 15
                                font.bold: true
                                elide: Text.ElideRight
                            }

                            Label {
                                objectName: "locationLabel"
                                Layout.fillWidth: true
                                visible: backend.loaded
                                text: {
                                    void(translator.language)
                                    const pct = backend.progressPercent.toLocaleString(Qt.locale(), "f", 1) + "%"
                                    const chap = backend.currentChapterTitle
                                    const page = backend.currentPage !== "" ? " · p. " + backend.currentPage : ""
                                    return chap + " · " + pct + page
                                }
                                font.pixelSize: 12
                                color: theme.foreground
                                opacity: 0.68
                                elide: Text.ElideRight
                            }
                        }

                        TextField {
                            id: focusField
                            objectName: "focusField"
                            Layout.preferredWidth: 190
                            visible: backend.loaded
                            placeholderText: qsTr("Focus topic…")
                            text: backend.focusQuery
                            Material.roundedScale: theme.radius
                            onTextEdited: backend.setFocusQuery(text)
                            onAccepted: focus = false
                        }

                        Button {
                            objectName: "openButton"
                            text: qsTr("Open")
                            flat: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            onClicked: backend.openFileDialog()
                        }

                        ToolButton {
                            objectName: "helpButton"
                            text: "?"
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            onClicked: help.opened ? help.close() : help.open()
                        }
                    }

                    // Row 2: Arbitrary-length squish bar (compress / slider / expand / presets / metrics).
                    RowLayout {
                        Layout.fillWidth: true
                        visible: backend.loaded
                        spacing: 8

                        Label {
                            text: qsTr("Length")
                            font.pixelSize: 12
                            font.bold: true
                            color: theme.foreground
                            opacity: 0.72
                        }

                        ToolButton {
                            objectName: "compressButton"
                            text: "−"
                            font.pixelSize: 16
                            font.bold: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            onClicked: backend.stepLength(0.69)
                        }

                        Slider {
                            id: lengthSliderControl
                            objectName: "lengthSlider"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 160
                            from: 0.0
                            to: 1.0
                            value: backend.lengthSlider
                            focusPolicy: Qt.NoFocus
                            onMoved: backend.setLengthSlider(value)
                        }

                        ToolButton {
                            objectName: "expandButton"
                            text: "+"
                            font.pixelSize: 16
                            font.bold: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            onClicked: backend.stepLength(1.45)
                        }

                        Label {
                            objectName: "wordBudgetLabel"
                            text: {
                                void(translator.language)
                                const rendered = backend.renderedWords.toLocaleString(Qt.locale(), "f", 0)
                                const total = backend.totalWords.toLocaleString(Qt.locale(), "f", 0)
                                return qsTr("%1 / %2 words · ~%3 min")
                                    .arg(rendered)
                                    .arg(total)
                                    .arg(backend.readingMinutes.toLocaleString(Qt.locale(), "f", 0))
                            }
                            font.pixelSize: 12
                            font.bold: true
                            color: theme.accent
                        }

                        Repeater {
                            model: [
                                { idx: 1, label: "500" },
                                { idx: 2, label: "2.5k" },
                                { idx: 3, label: "10k" },
                                { idx: 4, label: "35k" },
                                { idx: 5, label: qsTr("Full") }
                            ]
                            delegate: Button {
                                required property var modelData
                                text: modelData.label
                                flat: true
                                implicitWidth: 52
                                focusPolicy: Qt.NoFocus
                                Material.roundedScale: theme.radius
                                onClicked: backend.setPreset(modelData.idx)
                            }
                        }

                        Button {
                            objectName: "resetButton"
                            visible: backend.hasLocalOverrides
                            text: qsTr("Reset")
                            flat: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            onClicked: backend.resetOverrides()
                        }
                    }
                }
            }

            // Thin canonical reading-progress line.
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 2
                color: theme.colors.selection || theme.background

                Rectangle {
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    anchors.left: parent.left
                    width: backend.loaded ? parent.width * (backend.progressPercent / 100.0) : 0
                    color: theme.accent
                }
            }

            // Main workspace: optional Chapters sidebar + centered reading column.
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 0

                // Outline / Table of Contents sidebar.
                Rectangle {
                    objectName: "outlinePane"
                    Layout.preferredWidth: 276
                    Layout.fillHeight: true
                    visible: win.showOutline && backend.loaded
                    color: theme.colors.lighter_background || theme.background

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 10
                        spacing: 6

                        Label {
                            text: qsTr("Chapters")
                            font.pixelSize: 12
                            font.bold: true
                            color: theme.foreground
                            opacity: 0.65
                            leftPadding: 8
                        }

                        ListView {
                            id: tocList
                            objectName: "tocList"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: backend.toc
                            spacing: 2

                            delegate: Rectangle {
                                required property var modelData
                                readonly property bool isCurrent: modelData.chapterIdx === backend.currentChapterIdx
                                width: ListView.view.width
                                height: modelData.isPart ? 30 : 34
                                radius: Math.min(4, theme.radius)
                                color: isCurrent ? (theme.colors.selection || theme.accent) : "transparent"

                                Label {
                                    anchors.fill: parent
                                    anchors.leftMargin: modelData.isPart ? 8 : 16
                                    anchors.rightMargin: 8
                                    verticalAlignment: Text.AlignVCenter
                                    text: modelData.title
                                    font.pixelSize: modelData.isPart ? 11 : 13
                                    font.bold: modelData.isPart || isCurrent
                                    color: theme.foreground
                                    opacity: modelData.isPart ? 0.62 : 1.0
                                    elide: Text.ElideRight
                                }

                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: backend.jumpToWord(modelData.wordStart)
                                }
                            }
                        }
                    }

                    // Subtle vertical divider on the right edge.
                    Rectangle {
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.right: parent.right
                        width: 1
                        color: theme.colors.selection || theme.foreground
                        opacity: 0.35
                    }
                }

                // Reading canvas.
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    ListView {
                        id: readerList
                        objectName: "readerList"
                        anchors.fill: parent
                        visible: backend.loaded
                        clip: true
                        model: backend.passages
                        topMargin: 28
                        bottomMargin: 80
                        spacing: 12
                        boundsBehavior: Flickable.StopAtBounds

                        ScrollBar.vertical: ScrollBar {
                            policy: ScrollBar.AsNeeded
                        }

                        // Continuously update the canonical anchor word as the user scrolls.
                        onContentYChanged: {
                            if (win.restoringAnchor || count === 0)
                                return
                            const probeY = contentY + Math.min(96, height * 0.18)
                            const idx = indexAt(width / 2, probeY)
                            if (idx >= 0) {
                                const it = itemAtIndex(idx)
                                const frac = it && it.height > 0
                                    ? Math.max(0.0, Math.min(0.95, (probeY - it.y) / it.height))
                                    : 0.0
                                backend.updateAnchorFromRow(idx, frac)
                            }
                        }

                        // Delegates are full-width Items centering a comfortable reading column.
                        delegate: Item {
                            id: passageWrapper
                            required property int index
                            required property string nodeId
                            required property string nodeType
                            required property int depth
                            required property string title
                            required property string tierName
                            required property string text
                            required property int words
                            required property string pageLabel
                            required property bool showChapterHeader
                            required property string chapterHeaderTitle
                            required property bool canExpand
                            required property bool canCollapse
                            required property bool locallyPinned
                            required property bool isAnchor

                            readonly property bool isCompressed: tierName !== "full"
                            readonly property bool isHeading: nodeType === "book" || nodeType === "part" || nodeType === "chapter"

                            width: ListView.view.width
                            implicitHeight: passageCol.implicitHeight
                            height: implicitHeight

                            ColumnLayout {
                                id: passageCol
                                width: Math.min(parent.width - 64, 720)
                                anchors.horizontalCenter: parent.horizontalCenter
                                spacing: 8

                                // Chapter break heading whenever crossing into a new chapter.
                                Label {
                                    visible: passageWrapper.showChapterHeader
                                    Layout.fillWidth: true
                                    Layout.topMargin: 20
                                    text: passageWrapper.chapterHeaderTitle
                                    font.pixelSize: 22
                                    font.bold: true
                                    wrapMode: Text.Wrap
                                    color: theme.foreground
                                }

                                // Passage card/block.
                                Rectangle {
                                    Layout.fillWidth: true
                                    implicitHeight: innerCol.implicitHeight + (passageWrapper.isCompressed ? 20 : 8)
                                    radius: Math.min(6, theme.radius)
                                    color: {
                                        if (passageWrapper.isAnchor && win.anchorFlash)
                                            return theme.colors.selection || theme.background
                                        if (passageWrapper.isCompressed && !passageWrapper.isHeading)
                                            return theme.colors.lighter_background || "transparent"
                                        return "transparent"
                                    }

                                    // Left accent bar marks compressed nodes, blockquotes, or the active anchor.
                                    Rectangle {
                                        anchors.top: parent.top
                                        anchors.bottom: parent.bottom
                                        anchors.left: parent.left
                                        width: passageWrapper.isAnchor ? 3 : 2
                                        visible: passageWrapper.isCompressed || passageWrapper.isAnchor
                                            || passageWrapper.nodeType === "blockquote"
                                        color: passageWrapper.isAnchor
                                            ? theme.accent
                                            : (theme.colors.selection || theme.accent)
                                    }

                                    ColumnLayout {
                                        id: innerCol
                                        anchors.left: parent.left
                                        anchors.right: parent.right
                                        anchors.top: parent.top
                                        anchors.leftMargin: passageWrapper.nodeType === "blockquote" || passageWrapper.nodeType === "poem" ? 24 : 16
                                        anchors.rightMargin: 14
                                        anchors.topMargin: passageWrapper.isCompressed ? 10 : 4
                                        spacing: 6

                                        // Metadata bar for compressed or pinned passages (with one-click expand/collapse).
                                        RowLayout {
                                            Layout.fillWidth: true
                                            visible: passageWrapper.isCompressed || passageWrapper.locallyPinned
                                            spacing: 8

                                            Rectangle {
                                                implicitWidth: tierBadge.implicitWidth + 12
                                                implicitHeight: tierBadge.implicitHeight + 4
                                                radius: Math.min(4, theme.radius)
                                                color: passageWrapper.isAnchor ? theme.accent : (theme.colors.selection || theme.accent)

                                                Label {
                                                    id: tierBadge
                                                    anchors.centerIn: parent
                                                    text: win.tierLabel(passageWrapper.tierName)
                                                    font.pixelSize: 10
                                                    font.bold: true
                                                    color: passageWrapper.isAnchor ? theme.accentForeground : theme.foreground
                                                }
                                            }

                                            Label {
                                                visible: passageWrapper.pageLabel !== ""
                                                text: passageWrapper.pageLabel
                                                font.pixelSize: 11
                                                color: theme.foreground
                                                opacity: 0.62
                                            }

                                            Item { Layout.fillWidth: true }

                                            Label {
                                                visible: passageWrapper.canExpand
                                                text: qsTr("Click or Space to expand")
                                                font.pixelSize: 11
                                                color: theme.accent
                                                opacity: 0.85
                                            }

                                            Label {
                                                visible: !passageWrapper.canExpand && passageWrapper.locallyPinned
                                                text: qsTr("Expanded · Backspace to collapse")
                                                font.pixelSize: 11
                                                color: theme.colors.muted || theme.foreground
                                            }
                                        }

                                        // Passage prose / heading / verse.
                                        Label {
                                            Layout.fillWidth: true
                                            text: passageWrapper.text
                                            wrapMode: Text.Wrap
                                            font.pixelSize: {
                                                if (passageWrapper.nodeType === "book") return 26
                                                if (passageWrapper.nodeType === "part") return 22
                                                if (passageWrapper.nodeType === "chapter" && passageWrapper.tierName === "title") return 20
                                                if (passageWrapper.nodeType === "illustration_ref") return 13
                                                return 16
                                            }
                                            font.bold: passageWrapper.isHeading && passageWrapper.tierName === "title"
                                            font.italic: passageWrapper.nodeType === "poem" || passageWrapper.nodeType === "illustration_ref"
                                            lineHeight: 1.5
                                            color: passageWrapper.nodeType === "illustration_ref"
                                                ? (theme.colors.muted || theme.foreground)
                                                : theme.foreground
                                        }
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        cursorShape: passageWrapper.canExpand ? Qt.PointingHandCursor : Qt.ArrowCursor
                                        onClicked: {
                                            backend.updateAnchorFromRow(passageWrapper.index, 0.0)
                                            if (passageWrapper.canExpand)
                                                backend.toggleExpandRow(passageWrapper.index)
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Empty state when no semantic tree file is open.
                    ColumnLayout {
                        anchors.centerIn: parent
                        visible: !backend.loaded
                        spacing: 16

                        Label {
                            Layout.alignment: Qt.AlignHCenter
                            text: backend.errorMessage !== "" ? backend.errorMessage : qsTr("Open a semantic tree JSON file to start reading")
                            font.pixelSize: 16
                            color: theme.colors.muted || theme.foreground
                        }

                        Button {
                            id: emptyOpenButton
                            objectName: "emptyOpenButton"
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("Open file")
                            highlighted: true
                            focusPolicy: Qt.NoFocus
                            Material.roundedScale: theme.radius
                            onClicked: backend.openFileDialog()
                            contentItem: Label {
                                text: emptyOpenButton.text
                                font: emptyOpenButton.font
                                color: theme.accentForeground
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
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
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                text: qsTr("Keyboard shortcuts")
                font.pixelSize: 16
                font.bold: true
                bottomPadding: 4
            }

            Repeater {
                model: [
                    { keys: "+ / ]", action: qsTr("Expand book length (keep place)") },
                    { keys: "- / [", action: qsTr("Compress book length (keep place)") },
                    { keys: "1 – 5", action: qsTr("Jump to length preset (500 to Full)") },
                    { keys: "J / K", action: qsTr("Move reading anchor down or up") },
                    { keys: "Space", action: qsTr("Expand current passage in place") },
                    { keys: "Bksp", action: qsTr("Collapse current passage") },
                    { keys: "R", action: qsTr("Reset local passage overrides") },
                    { keys: "T", action: qsTr("Toggle chapters sidebar") },
                    { keys: "/", action: qsTr("Focus topic filter") },
                    { keys: "O", action: qsTr("Open semantic tree file") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 72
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
