"""Exercise the real bar widget in an isolated Quickshell with a fake host."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time

plugin = Path(sys.argv[1] if len(sys.argv) > 1 else ".").resolve()
manifest = json.loads((plugin / "manifest.json").read_text())
widget = plugin / manifest["entryPoints"]["barWidget"]
shell = Path(os.getenv("OMARCHY_PATH", "/usr/share/omarchy")) / "shell"

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    app = root / ".local/bin/omarchy-cam"
    app.parent.mkdir(parents=True)
    def stub(path):
        path.write_text('#!/bin/sh\necho "$*" >> "$HOME/actions"\n')
        path.chmod(0o700)
    stub(root / "omarchy-notification-send")
    config = root / "config"
    config.mkdir()
    for item in shell.iterdir():
        if item.name != "shell.qml":
            (config / item.name).symlink_to(item)
    (config / "shell.qml").write_text("""
import QtQuick
import Quickshell
ShellRoot {
    id: test
    property var widget
    Component.onCompleted: {
        const component = Qt.createComponent(%s)
        if (component.status !== Component.Ready)
            throw Error(component.errorString())
        widget = component.createObject(test)
        widget.activate(Qt.LeftButton)
        console.log("CAM READY")
    }
    property string status: !widget ? "loading" : widget.streaming ? "live" : widget.armed ? "armed" : "off"
    onStatusChanged: {
        console.log("CAM STATUS " + status)
        if (status === "live") widget.activate(Qt.RightButton)
        if (status === "armed") widget.activate(Qt.LeftButton)
    }
}
""" % json.dumps(widget.as_uri()))
    env = dict(os.environ, PATH=tmp + ":" + os.environ["PATH"], HOME=tmp, XDG_CONFIG_HOME=tmp, XDG_RUNTIME_DIR=tmp,
               QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software",
               QT_QPA_PLATFORMTHEME="", QT_STYLE_OVERRIDE="")
    log = root / "shell.log"
    with log.open("w") as output:
        proc = subprocess.Popen(["quickshell", "-p", config, "--no-color"],
                                env=env, stdout=output, stderr=output)

    def wait_for(marker, count=1):
        for _ in range(100):
            if log.read_text().count("CAM " + marker) >= count:
                return
            if proc.poll() is not None:
                break
            time.sleep(.05)
        raise AssertionError(marker)

    def wait_action(text, count=1):
        actions = root / "actions"
        for _ in range(60):
            if actions.exists() and actions.read_text().count(text) >= count:
                return
            time.sleep(.05)
        raise AssertionError(text)

    path = root / "omarchy-cam.sock"
    try:
        wait_for("READY")
        wait_for("STATUS off")
        wait_action("https://github.com/a-polle/omarchy-cam#installation")
        stub(app)
        for cycle in (1, 2):
            with socket.socket(socket.AF_UNIX) as server:
                # A stopped host may leave its socket behind until the next start.
                path.unlink(missing_ok=True)
                server.bind(str(path))
                server.listen()
                server.settimeout(5)
                client, _ = server.accept()
                with client:
                    client.settimeout(3)
                    assert client.recv(128) == b"follow\n"
                    client.sendall(b'{"armed":true,"streaming":false}\n')
                    wait_for("STATUS armed", cycle)
                    wait_action("open\n", cycle)
                    client.sendall(b'{"armed":true,"streaming":true}\n')
                    wait_for("STATUS live", cycle)
                    wait_action("disarm\n", cycle)
            wait_for("STATUS off", cycle + 1)
        print("Widget followed both sessions")
    except Exception:
        print(log.read_text()[-1800:], file=sys.stderr)
        raise
    finally:
        proc.terminate()
        proc.wait(5)
