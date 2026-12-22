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
  readonly property string socketPath: Quickshell.env("XDG_RUNTIME_DIR") + "/omarchy-cam.sock"
  property bool armed: false
  property bool streaming: false
  property int retries: 0
  Commons.Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  // The service's socket exists only while the camera is armed. Watching its
  // path needs no helper process, and unlike retrying the connection on a
  // timer it logs nothing while the camera is off.
  FileView {
    id: socketFile
    path: root.socketPath
    watchChanges: true
    printErrors: false
    onFileChanged: {
      root.retries = 0
      reload()
    }
    onLoadFailed: function(error) {
      if (error !== FileViewError.FileNotFound)
        status.connected = true
    }
  }
  Socket {
    id: status
    path: root.socketPath
    onConnectionStateChanged: {
      if (connected) {
        root.retries = 0
        write("follow\n")
        flush()
      } else {
        root.armed = false
        root.streaming = false
      }
    }
    // The socket file can appear a moment before the service accepts.
    onError: function(error) {
      if (!connected && root.retries < 3) {
        root.retries++
        retry.start()
      }
    }
    parser: SplitParser {
      onRead: data => {
        if (!data.startsWith("{"))
          return
        const state = JSON.parse(data)
        root.armed = state.armed
        root.streaming = state.streaming
      }
    }
  }
  Timer {
    id: retry
    interval: 1000
    onTriggered: socketFile.reload()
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
