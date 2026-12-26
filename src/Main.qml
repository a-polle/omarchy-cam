import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import Cam 1.0

ApplicationWindow {
    id: win
    width: 990
    height: 640
    minimumWidth: 780
    minimumHeight: 550
    visible: true
    title: "Omarchy Cam"
    color: theme.background
    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    property bool home: false
    property string initialHost: ""
    property string initialMode: ""
    property string selected: initialHost || (backend.devices[0]?.name ?? "")
    readonly property bool armed: !!backend.status.armed
    readonly property bool full: visibility === Window.FullScreen
    readonly property color tint: Qt.alpha(theme.foreground, 0.055)
    readonly property color dim: Qt.alpha(theme.foreground, 0.66)
    readonly property color edge: Qt.alpha(theme.foreground, 0.13)
    readonly property bool rtl: Qt.locale(translator.language).textDirection === Qt.RightToLeft

    function view(mode: string) {
        if (home || !selected) return
        const host = selected
        selected = host
        backend.save("last", host)
        player.play(selected, mode)
    }
    function leave() {
        player.stop()
        if (full) showNormal()
    }
    function enableCamera(lock: bool) {
        if (camera.currentValue) backend.save("camera", camera.currentValue)
        if (audio.checked && mic.currentValue) backend.save("microphone", mic.currentValue)
        backend.arm(audio.checked, lock)
    }
    function preview() {
        if (player.running) leave()
        else if (camera.currentValue) player.play("", "video", camera.currentValue)
    }
    onClosing: event => { if (backend.busy) event.accepted = false }
    Component.onCompleted: {
        if (initialHost && initialMode) view(initialMode)
    }
    Shortcut { sequence: "?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Q"; onActivated: win.close() }
    Shortcut { sequence: "R"; onActivated: backend.refresh() }
    Shortcut { sequence: "F"; enabled: player.running; onActivated: win.full ? win.showNormal() : win.showFullScreen() }
    Shortcut { sequence: "M"; enabled: player.running && player.mode !== "video"; onActivated: player.muted = !player.muted }
    Shortcut {
        sequence: "Space"
        enabled: !help.visible && !win.home
        onActivated: player.running ? win.leave() : win.view(win.initialMode || "video")
    }
    Shortcut {
        sequence: "Escape"
        enabled: !help.visible
        onActivated: {
            if (win.full) win.showNormal()
            else if (player.running) win.leave()
            else win.home = false
        }
    }

    component ActionButton: Button {
        id: ctl
        property bool primary: false
        focusPolicy: Qt.NoFocus
        font.pixelSize: 14
        font.capitalization: Font.MixedCase
        horizontalPadding: 15
        implicitWidth: Math.max(52, contentItem.implicitWidth + horizontalPadding * 2)
        implicitHeight: 40
        opacity: enabled ? 1 : 0.45
        background: Rectangle {
            radius: theme.radius
            color: ctl.primary ? theme.accent : (ctl.hovered ? win.edge : win.tint)
            opacity: ctl.down ? 0.6 : 1
        }
        contentItem: Label {
            text: ctl.text
            color: ctl.primary ? theme.accentForeground : theme.foreground
            font: ctl.font
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
    }
    component Caption: Label {
        color: win.dim
        font.pixelSize: 13
    }
    component Picker: ComboBox {
        Layout.fillWidth: true
        textRole: "name"
        valueRole: "id"
        Material.roundedScale: theme.radius
        property string key
        currentIndex: backend.prefs[key] ? model.findIndex(o => o.id === backend.prefs[key]) : (count ? 0 : -1)
        ToolTip.visible: hovered && currentText.length > 30
        ToolTip.text: currentText
        ToolTip.delay: 400
        onActivated: backend.save(key, currentValue)
        enabled: !win.armed && !backend.busy && !player.running && count > 0
    }
    RowLayout {
        anchors.fill: parent
        spacing: 0
        LayoutMirroring.enabled: win.rtl
        LayoutMirroring.childrenInherit: true
        Rectangle {
            visible: !win.full
            Layout.preferredWidth: 210
            Layout.fillHeight: true
            color: win.tint
            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 16
                spacing: 10
                RowLayout {
                    spacing: 10
                    Image { source: "qrc:/omarchy-cam.svg"; sourceSize: Qt.size(34,34) }
                    Label { text: "Omarchy Cam"; font.bold: true; font.pixelSize: 17 }
                }
                RowLayout {
                    Layout.topMargin: 18
                    Layout.fillWidth: true
                    Caption { text: qsTr("Devices"); Layout.fillWidth: true }
                    ToolButton {
                        text: "↻"
                        font.pixelSize: 20
                        Accessible.name: qsTr("Refresh")
                        onClicked: backend.refresh()
                    }
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 4
                    model: backend.devices
                    delegate: ItemDelegate {
                        id: device
                        required property var modelData
                        width: ListView.view.width
                        height: 52
                        readonly property bool chosen: !win.home && win.selected === modelData.name
                        background: Rectangle {
                            radius: theme.radius
                            color: device.chosen ? Qt.alpha(theme.accent, 0.15) : device.hovered ? win.tint : "transparent"
                        }
                        contentItem: RowLayout {
                            Label {
                                Layout.fillWidth: true
                                text: device.modelData.name
                                elide: Text.ElideRight
                                font.pixelSize: 15
                                color: device.chosen ? theme.accent : theme.foreground
                            }
                            Caption { text: device.modelData.source === "tailnet" ? "Tailscale" : "SSH"; font.pixelSize: 11 }
                        }
                        onClicked: {
                            win.leave()
                            win.home = false
                            win.selected = modelData.name
                            if (win.initialMode) win.view(win.initialMode)
                        }
                    }
                    Caption {
                        anchors.fill: parent
                        visible: !backend.devices.length
                        wrapMode: Text.Wrap
                        text: qsTr("Add a host to your SSH config or connect to Tailscale.")
                    }
                }
                Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: win.edge }
                Caption {
                    text: backend.status.streaming ? qsTr("●  Streaming") : win.armed ? qsTr("●  Armed") : qsTr("○  Disarmed")
                    color: win.armed ? theme.accent : win.dim
                }
                ActionButton {
                    objectName: "homeButton"
                    Layout.fillWidth: true
                    text: qsTr("This device")
                    primary: win.home
                    onClicked: { win.leave(); win.home = true }
                }
            }
        }
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.margins: win.full ? 0 : 24
            spacing: win.full ? 0 : 14
            RowLayout {
                visible: !win.full
                Label {
                    Layout.fillWidth: true
                    text: win.home ? qsTr("Home camera") : win.selected || qsTr("Choose a device")
                    elide: Text.ElideRight
                    font.pixelSize: 23
                    font.bold: true
                }
                Caption {
                    visible: player.running
                    color: theme.accent
                    text: player.live ? (win.home ? qsTr("●  Preview") : qsTr("●  Live")) : qsTr("Connecting…")
                }
                ActionButton { text: "?"; onClicked: help.open() }
            }
            Rectangle {
                Layout.fillHeight: true
                Layout.fillWidth: true
                visible: !win.home || player.running
                color: player.running ? "#000000" : win.tint
                border.color: win.edge
                radius: theme.radius
                CamPlayer {
                    id: player
                    anchors.fill: parent
                    onChanged: if (!running && win.full) win.showNormal()
                }
                ColumnLayout {
                    anchors.centerIn: parent
                    width: parent.width - 48
                    visible: !player.live || player.mode === "audio"
                    spacing: 14
                    Label {
                        Layout.alignment: Qt.AlignHCenter
                        text: player.running ? (player.live ? "♫" : "···") : "◎"
                        font.pixelSize: 60
                        color: player.running ? "#dddddd" : theme.accent
                    }
                    Label {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        font.pixelSize: 16
                        color: player.running ? "#eeeeee" : win.dim
                        wrapMode: Text.Wrap
                        text: player.running ? (player.live ? qsTr("Listening") : qsTr("Connecting…"))
                            : win.selected ? qsTr("Choose video, audio or both to connect.") : qsTr("Select a camera laptop to get started.")
                    }
                }
                TapHandler { onDoubleTapped: if (player.running) win.full ? win.showNormal() : win.showFullScreen() }
            }
            ColumnLayout {
                visible: win.home && !player.running
                Layout.fillHeight: true
                Layout.fillWidth: true
                spacing: 6
                Caption { text: qsTr("Camera") }
                Picker {
                    id: camera
                    key: "camera"
                    model: backend.inputs.cameras || []
                    displayText: currentIndex >= 0 ? currentText : qsTr("Choose a camera")
                }
                RowLayout {
                    Caption { text: qsTr("Microphone"); Layout.fillWidth: true }
                    Switch {
                        id: audio
                        text: qsTr("Allow listening")
                        enabled: !win.armed && !backend.busy && mic.currentIndex >= 0
                        checked: win.armed && !!backend.status.audioAllowed
                    }
                }
                Picker {
                    id: mic
                    key: "microphone"
                    model: backend.inputs.microphones || []
                    displayText: currentIndex >= 0 ? currentText : qsTr("Choose a microphone")
                }
                Caption { text: qsTr("Video quality") }
                Picker {
                    id: quality
                    key: "quality"
                    model: [{id:"auto",name:qsTr("Automatic · 720p at 15 fps")},
                            {id:"low",name:qsTr("Low bandwidth · 640 px at 12 fps")},
                            {id:"high",name:qsTr("High · 720p at 30 fps")}]
                }
                Item { Layout.fillHeight: true }
                Caption {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: win.armed ? (backend.status.keepAwake ? qsTr("Keeping this laptop awake on AC power.") : qsTr("Sleep is possible. Check power and permissions."))
                        : qsTr("While armed, devices with SSH access to your account can connect. Keep the lid open and power connected.")
                }
            }
            Label {
                visible: text !== "" && !win.full
                text: player.error || backend.error
                textFormat: Text.PlainText
                Layout.fillWidth: true
                wrapMode: Text.WrapAnywhere
                maximumLineCount: 3
                elide: Text.ElideRight
                color: theme.colors.red || theme.accent
            }
            RowLayout {
                visible: win.home && !win.full
                spacing: 10
                ActionButton {
                    text: player.running ? qsTr("Stop preview") : qsTr("Preview")
                    enabled: !win.armed && camera.currentIndex >= 0 && !backend.busy
                    onClicked: win.preview()
                }
                Item { Layout.fillWidth: true }
                ActionButton {
                    visible: !win.armed && !player.running
                    text: qsTr("Arm")
                    enabled: !backend.busy && (camera.currentIndex >= 0 || audio.checked)
                    onClicked: win.enableCamera(false)
                }
                ActionButton {
                    visible: !player.running
                    primary: true
                    text: win.armed ? qsTr("Disarm") : qsTr("Lock & Leave")
                    enabled: !backend.busy && (win.armed || camera.currentIndex >= 0 || audio.checked)
                    onClicked: win.armed ? backend.disarm() : win.enableCamera(true)
                }
            }
            RowLayout {
                visible: !win.home && !win.full
                spacing: 10
                ActionButton { visible: !player.running; primary: true; text: qsTr("Watch"); enabled: !!win.selected; onClicked: win.view("video") }
                ActionButton { visible: !player.running; text: qsTr("Listen"); enabled: !!win.selected; onClicked: win.view("audio") }
                ActionButton { visible: !player.running; text: qsTr("Watch + listen"); enabled: !!win.selected; onClicked: win.view("both") }
                Caption { Layout.fillWidth: true; text: player.stats; elide: Text.ElideRight }
                ActionButton { visible: player.running && player.mode !== "video"; text: player.muted ? qsTr("Unmute") : qsTr("Mute"); onClicked: player.muted = !player.muted }
                ActionButton { visible: player.running && player.mode !== "audio"; text: qsTr("Fullscreen"); onClicked: win.showFullScreen() }
                ActionButton { visible: player.running; primary: true; text: qsTr("Stop"); onClicked: win.leave() }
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
        background: Rectangle { color: theme.background; border.color: win.edge; radius: theme.radius }
        ColumnLayout {
            spacing: 12
            LayoutMirroring.enabled: win.rtl
            LayoutMirroring.childrenInherit: true
            Repeater {
                model: [["Space",qsTr("Start or stop viewing")],["F",qsTr("Fullscreen")],["M",qsTr("Mute")],
                        ["R",qsTr("Refresh")],["Esc",qsTr("Back")],["?",qsTr("Shortcuts")],["Q",qsTr("Quit")]]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24
                    Label { Layout.preferredWidth: 64; text: modelData[0]; color: theme.accent; font.bold: true }
                    Label { text: modelData[1] }
                }
            }
        }
    }
}
