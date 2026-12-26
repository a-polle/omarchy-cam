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
        try {
          const state = JSON.parse(data)
          if (typeof state.armed === "boolean" && typeof state.streaming === "boolean") {
            root.armed = state.armed
            root.streaming = state.streaming
          }
        } catch (error) {
          console.warn("Omarchy Cam received invalid status data")
        }
      }
    }
  }
  Timer {
    id: retry
    interval: 1000
    onTriggered: socketFile.reload()
  }
  function activate(mouseButton) {
    if (checkApp.running || disarm.running)
      return
    checkApp.action = mouseButton === Qt.RightButton && root.armed ? "disarm"
                    : mouseButton === Qt.LeftButton ? "open" : "home"
    checkApp.running = true
  }
  Process {
    id: checkApp
    property string action
    command: ["test", "-x", root.app]
    onExited: function(code) {
      if (code !== 0) {
        Quickshell.execDetached(["omarchy-notification-send", "Omarchy Cam", strings.t("missing"),
                                 "--action", strings.t("instructions"), "omarchy-launch-browser",
                                 "https://github.com/a-polle/omarchy-cam#installation"])
      } else if (action === "disarm") {
        disarm.running = true
      } else {
        Quickshell.execDetached([root.app, action])
      }
    }
  }
  Process {
    id: disarm
    command: [root.app, "disarm"]
    onExited: function(code) {
      if (code !== 0)
        Quickshell.execDetached(["omarchy-notification-send", "Omarchy Cam", strings.t("failed")])
    }
  }
  WidgetButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    active: root.streaming
    text: root.streaming ? "●  󰄀" : root.armed ? "󰄀" : "󰗟"
    tooltipText: strings.t(root.streaming ? "live" : root.armed ? "armed" : "off")
    onPressed: mouseButton => root.activate(mouseButton)
  }
}
