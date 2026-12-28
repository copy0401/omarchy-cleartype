import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1220
    height: 820
    minimumWidth: 980
    minimumHeight: 680
    visible: true
    title: "Omarchy ClearType"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    // Single-key shortcuts are off while a text field has the keyboard.
    readonly property bool typing: gtkScalingField.activeFocus
    property string status: ""

    function applyChanges() {
        win.status = backend.apply() ? qsTr("Settings applied") : qsTr("Could not write the settings")
    }

    // Four decimals, trailing zeros trimmed: 1.3125 stays exact, 1 stays "1".
    function formatScaling(value) {
        return value.toFixed(4).replace(/0+$/, "").replace(/\.$/, "")
    }

    // Pick up changes made outside the app (a terminal command, another
    // window) whenever the window comes back to the front, unless there are
    // unapplied edits in it.
    onActiveChanged: if (active && !backend.dirty) backend.load()

    function syncControls() {
        if (backend.fonts.indexOf(backend.systemFont) >= 0)
            systemFontBox.currentIndex = backend.fonts.indexOf(backend.systemFont)
        if (backend.fonts.indexOf(backend.terminalFont) >= 0)
            terminalFontBox.currentIndex = backend.fonts.indexOf(backend.terminalFont)
        textSizeBox.value = backend.textSize
        terminalFontSizeBox.value = backend.terminalFontSize
        gtkScalingField.text = formatScaling(backend.gtkScaling)
        gtkFontPtBox.value = backend.gtkFontPt
        antialiasBox.currentIndex = Math.max(0, antialiasBox.model.indexOf(backend.antialiasing))
        rgbaBox.currentIndex = Math.max(0, rgbaBox.model.indexOf(backend.rgbaOrder))
        lcdBox.currentIndex = Math.max(0, lcdBox.model.indexOf(backend.lcdFilter))
    }

    Component.onCompleted: {
        backend.setPreviewColors(theme.background, theme.foreground)
        syncControls()
    }

    Connections {
        target: theme
        function onChanged() {
            backend.setPreviewColors(theme.background, theme.foreground)
        }
    }

    Connections {
        target: backend
        function onSettingsChanged() {
            win.syncControls()
        }
    }

    Shortcut { sequence: "?"; enabled: !win.typing; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; enabled: !win.typing; onActivated: Qt.quit() }
    Shortcut { sequence: "Space"; enabled: !win.typing; onActivated: win.applyChanges() }
    Shortcut {
        sequence: "Escape"
        enabled: !win.typing
        onActivated: {
            if (help.opened) {
                help.close()
            } else {
                backend.revert()
                win.status = ""
            }
        }
    }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            anchors.margins: 24
            spacing: 24

            // Left: the four hinting previews, one above the other, click to pick.
            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 560
                spacing: 10

                Label {
                    text: qsTr("Hinting preview")
                    font.pixelSize: 22
                    font.bold: true
                }
                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: qsTr("Click a sample to choose its hinting strength. Rendered with your font and size.")
                    color: theme.colors.muted || theme.foreground
                }
                Label {
                    visible: backend.previewFailed
                    text: qsTr("Preview rendering failed. Is pango-view installed?")
                    color: theme.colors.red
                }

                Flickable {
                    id: previewFlick
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: width
                    contentHeight: previewColumn.implicitHeight
                    clip: true
                    ScrollBar.vertical: ScrollBar {}

                    ColumnLayout {
                        id: previewColumn
                        width: previewFlick.width
                        spacing: 10

                        Repeater {
                            model: backend.hintingPreviews
                            delegate: Rectangle {
                                id: previewCard
                                required property var modelData
                                Layout.fillWidth: true
                                implicitHeight: previewRow.implicitHeight + 18
                                radius: Math.min(4, theme.radius)
                                color: theme.background
                                border.width: backend.hinting === modelData.style ? 2 : 1
                                border.color: backend.hinting === modelData.style
                                              ? theme.accent
                                              : (theme.colors.selection || theme.foreground)

                                RowLayout {
                                    id: previewRow
                                    anchors.fill: parent
                                    anchors.margins: 9
                                    spacing: 12

                                    Label {
                                        Layout.preferredWidth: 78
                                        text: modelData.style
                                        font.bold: backend.hinting === modelData.style
                                        color: backend.hinting === modelData.style
                                               ? theme.accent
                                               : theme.foreground
                                    }
                                    Image {
                                        Layout.fillWidth: true
                                        fillMode: Image.Pad
                                        horizontalAlignment: Image.AlignLeft
                                        verticalAlignment: Image.AlignVCenter
                                        cache: false
                                        source: modelData.path ? "file://" + modelData.path : ""
                                    }
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    onClicked: backend.hinting = modelData.style
                                }
                            }
                        }
                    }
                }
            }

            // Right: the settings scroll above a footer that keeps Apply and
            // Revert reachable on a shorter window.
            ColumnLayout {
                Layout.preferredWidth: 400
                Layout.fillHeight: true
                spacing: 12

                Flickable {
                    id: settingsFlick
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    contentWidth: width
                    contentHeight: settingsColumn.implicitHeight
                    clip: true
                    ScrollBar.vertical: ScrollBar {}

                    ColumnLayout {
                    id: settingsColumn
                    width: settingsFlick.width
                    spacing: 6

                Label {
                    text: qsTr("Fonts")
                    font.pixelSize: 18
                    font.bold: true
                }
                Label {
                    text: qsTr("System font")
                    color: theme.colors.muted || theme.foreground
                }
                ComboBox {
                    id: systemFontBox
                    Layout.fillWidth: true
                    model: backend.fonts
                    currentIndex: backend.fonts.indexOf(backend.systemFont)
                    onActivated: backend.systemFont = currentText
                    Material.roundedScale: theme.radius
                }
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("System text size (px)")
                    }
                    SpinBox {
                        id: textSizeBox
                        from: 9
                        to: 20
                        value: backend.textSize
                        onValueModified: backend.textSize = value
                        Material.roundedScale: theme.radius
                    }
                }
                Label {
                    text: qsTr("Terminal font")
                    color: theme.colors.muted || theme.foreground
                }
                ComboBox {
                    id: terminalFontBox
                    Layout.fillWidth: true
                    model: backend.fonts
                    currentIndex: backend.fonts.indexOf(backend.terminalFont)
                    onActivated: backend.terminalFont = currentText
                    Material.roundedScale: theme.radius
                }
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Terminal font size (pt)")
                    }
                    SpinBox {
                        id: terminalFontSizeBox
                        from: 6
                        to: 48
                        value: backend.terminalFontSize
                        onValueModified: backend.terminalFontSize = value
                        Material.roundedScale: theme.radius
                    }
                }

                Label {
                    text: qsTr("Desktop scaling")
                    font.pixelSize: 18
                    font.bold: true
                    Layout.topMargin: 4
                }
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("GTK scaling")
                    }
                    TextField {
                        id: gtkScalingField
                        objectName: "gtkScalingField"
                        Layout.preferredWidth: 96
                        horizontalAlignment: TextInput.AlignHCenter
                        text: win.formatScaling(backend.gtkScaling)
                        validator: DoubleValidator { bottom: 0.5; top: 3.0; decimals: 4 }
                        onEditingFinished: {
                            const value = parseFloat(text)
                            if (!isNaN(value) && value >= 0.5 && value <= 3.0)
                                backend.gtkScaling = value
                            text = win.formatScaling(backend.gtkScaling)
                        }
                        Material.roundedScale: theme.radius
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("GTK font size (pt)")
                    }
                    SpinBox {
                        id: gtkFontPtBox
                        from: 6
                        to: 32
                        value: backend.gtkFontPt
                        onValueModified: backend.gtkFontPt = value
                        Material.roundedScale: theme.radius
                    }
                }

                Label {
                    text: qsTr("Rendering")
                    font.pixelSize: 18
                    font.bold: true
                    Layout.topMargin: 4
                }
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Antialiasing")
                    }
                    ComboBox {
                        id: antialiasBox
                        Layout.preferredWidth: 150
                        model: ["none", "grayscale", "rgba"]
                        currentIndex: Math.max(0, model.indexOf(backend.antialiasing))
                        onActivated: backend.antialiasing = currentText
                        Material.roundedScale: theme.radius
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Subpixel order")
                    }
                    ComboBox {
                        id: rgbaBox
                        Layout.preferredWidth: 150
                        model: ["rgb", "bgr", "vrgb", "vbgr"]
                        currentIndex: Math.max(0, model.indexOf(backend.rgbaOrder))
                        onActivated: backend.rgbaOrder = currentText
                        Material.roundedScale: theme.radius
                    }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("LCD filter")
                    }
                    ComboBox {
                        id: lcdBox
                        Layout.preferredWidth: 150
                        model: ["default", "light", "legacy", "none"]
                        currentIndex: Math.max(0, model.indexOf(backend.lcdFilter))
                        onActivated: backend.lcdFilter = currentText
                        Material.roundedScale: theme.radius
                    }
                }
                    }
                }

                Label {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    color: backend.dirty
                           ? (theme.colors.yellow || theme.foreground)
                           : (theme.colors.muted || theme.foreground)
                    text: win.status !== ""
                          ? win.status
                          : (backend.dirty ? qsTr("Unapplied changes") : qsTr("Everything is saved"))
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 12

                    Button {
                        id: applyButton
                        objectName: "applyButton"
                        Layout.fillWidth: true
                        text: qsTr("Apply")
                        highlighted: true
                        enabled: backend.dirty
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: win.applyChanges()
                        contentItem: Label {
                            text: applyButton.text
                            font: applyButton.font
                            color: theme.accentForeground
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                    Button {
                        id: revertButton
                        objectName: "revertButton"
                        Layout.fillWidth: true
                        text: qsTr("Revert")
                        enabled: backend.dirty
                        Material.roundedScale: theme.radius
                        focusPolicy: Qt.NoFocus
                        onClicked: {
                            backend.revert()
                            win.status = ""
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

            Repeater {
                model: [
                    { keys: "Space", action: qsTr("Apply the settings") },
                    { keys: "Escape", action: qsTr("Revert the changes") },
                    { keys: "?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 64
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
