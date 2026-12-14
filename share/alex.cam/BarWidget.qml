import QtQuick
import Quickshell
import Quickshell.Io
import qs.Commons as Commons
import qs.Ui

BarWidget {
  id: root
  moduleName: "alex.cam"
  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight
  readonly property string app: Quickshell.env("HOME") + "/.local/bin/omarchy-cam"
  property bool armed: false
  property bool streaming: false
  Commons.Translations { id: strings; directory: Qt.resolvedUrl("i18n") }
  Process {
    id: monitor
    command: [root.app, "_follow"]
    running: true
    stdout: SplitParser {
      onRead: data => {
        const status = JSON.parse(data)
        root.armed = status.armed
        root.streaming = status.streaming
      }
    }
    onExited: { root.streaming = false; root.armed = false }
  }
  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    active: root.streaming
    text: root.streaming ? "●  󰄀" : root.armed ? "󰄀" : "󰄅"
    tooltipText: strings.t(root.streaming ? "live" : root.armed ? "armed" : "off")
    onPressed: function(mouseButton) {
      root.bar.run(root.app + (mouseButton === Qt.RightButton && root.armed ? " disarm" : " home"))
    }
  }
}
