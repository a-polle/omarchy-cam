"""Exercise the installed protocol without a camera, microphone, or SSH server."""
import json
import os
import socket
from pathlib import Path
import subprocess as sp
import sys
import tempfile
import time

app = str(Path(sys.argv[1]).resolve())
with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    env = dict(os.environ, HOME=tmp, XDG_RUNTIME_DIR=tmp, XDG_CONFIG_HOME=tmp,
               PATH=tmp + ":" + os.environ["PATH"], QT_QPA_PLATFORM="offscreen",
               QT_FORCE_STDERR_LOGGING="1", QT_QUICK_BACKEND="software", DBUS_SYSTEM_BUS_ADDRESS="unix:path="+tmp+"/fakebus")

    def helper(name, body):
        path = root / name
        path.write_text("#!/bin/bash\nset -eu\n" + body)
        path.chmod(0o700)

    def run(*args, check=True):
        return sp.run([app, *args], env=env, capture_output=True, timeout=8, check=check)

    def rejected(mode):
        with sp.Popen([app,"_stream",mode],env=env,stdin=sp.PIPE,stdout=sp.PIPE,stderr=sp.PIPE) as proc:
            proc.wait(3)
            return proc.stderr.read()

    def status():
        return json.loads(run("status","--json").stdout)

    def wait(key, value):
        for _ in range(50):
            if status()[key] == value:
                return
            time.sleep(.05)
        raise AssertionError(status())

    # Minimal Arch installs have coreutils but may lack inetutils.
    helper("hostname", "exit 127")
    # Never contact the real user service. A successful stop command alone
    # cannot confirm disarm if the host still reports that it is armed.
    helper("systemctl", "exit 0")
    helper("omarchy-runs-tailscale", "exit 1")
    helper("pactl", "echo '[]'")
    helper("ffmpeg", """
echo "$@" >> "$HOME/requests"
if [[ $* == *h264_vaapi* ]]; then exit 1; fi
# Replace only the inputs. Exercise the production codec, filter and mux flags.
args=()
while (( $# )); do
  case "$1:${2:-}" in
    -f:v4l2|-f:pulse)
      kind=$2
      shift 2
      while [[ $1 != -i ]]; do shift; done
      [[ $2 == fake ]]
      shift 2
      if [[ $kind == v4l2 ]]; then
        args+=(-re -f lavfi -i testsrc2=size=640x360:rate=15)
      else
        args+=(-re -f lavfi -i sine=frequency=440)
      fi
      ;;
    *) args+=("$1"); shift ;;
  esac
done
exec /usr/bin/ffmpeg "${args[@]}"
""")
    helper("ssh", """
if [[ $1 == -G ]]; then echo "hostname ${!#}"; exit; fi
[[ ${!#} == *"_stream video" ]] || exit 1
exec "$APP" _stream video
""")
    env["APP"] = app
    (root / ".ssh").mkdir()
    (root / ".ssh/config").write_text("Host kitchen\nHost studio\n")
    assert not status()["armed"]
    assert run("_stream","video",check=False).returncode
    assert run("watch","-oProxyCommand=bad",check=False).returncode
    devices = json.loads(run("devices", "--json").stdout)
    assert [d["name"] for d in devices] == ["kitchen", "studio"], devices
    # A matching SSH alias wins, offline and non-Linux peers stay hidden.
    helper("omarchy-runs-tailscale", "exit 0")
    helper("tailscale", """cat <<'JSON'
{
  "CurrentTailnet": {"MagicDNSEnabled": true},
  "MagicDNSSuffix": "example.test",
  "Self": {"DNSName": "viewer.example.test."},
  "Peer": {
    "1": {"DNSName": "kitchen.example.test.", "Online": true, "OS": "linux"},
    "2": {"DNSName": "office.example.test.", "Online": true, "OS": "linux"},
    "3": {"DNSName": "away.example.test.", "Online": false, "OS": "linux"},
    "4": {"DNSName": "phone.example.test.", "Online": true, "OS": "android"}
  }
}
JSON""")
    (root / ".ssh/config").write_text("Host viewer kitchen studio away\n")
    assert json.loads(run("devices", "--json").stdout) == [
        {"name": "kitchen", "source": "tailnet"},
        {"name": "office", "source": "tailnet"},
        {"name": "studio", "source": "ssh"},
    ]
    helper("omarchy-runs-tailscale", "exit 1")
    (root / ".ssh/config").write_text("Host kitchen studio\n")
    # A service that accepts but never answers may still hold the camera. Report
    # it as armed, and never wait longer than the deadline.
    stuck = socket.socket(socket.AF_UNIX)
    stuck.bind(tmp + "/omarchy-cam.sock")
    stuck.listen()
    began = time.monotonic()
    assert status() == {"armed": True, "streaming": False, "stalled": True}
    assert time.monotonic() - began < 3
    # Partial replies must not extend the deadline either.
    drip = sp.Popen([app, "status", "--json"], env=env, stdout=sp.PIPE)
    began = time.monotonic()
    peers = [stuck.accept()[0] for _ in range(2)]
    while drip.poll() is None and time.monotonic() - began < 6:
        try:
            peers[-1].send(b" ")
        except OSError:
            break
        time.sleep(.2)
    assert json.loads(drip.communicate(timeout=3)[0])["stalled"]
    assert time.monotonic() - began < 3
    for peer in peers:
        peer.close()
    stuck.close()
    (root / "omarchy-cam.sock").unlink()

    # Arm through a stand-in systemd whose lock check hangs. The camera must be
    # disarmed again within the deadlines.
    helper("pactl", """echo '[{"name":"fake","description":"Fake"}]'""")
    helper("systemd-run", """
while [[ $1 != -- ]]; do shift; done
shift
setsid "$@" >/dev/null 2>&1 &
echo $! >"$HOME/host.pid"
""")
    helper("systemctl", """
case "$*" in
  *graphical-session.target*) echo active ;;
  *stop*)
    # Like systemd, return once the service is gone, with all its threads: the last one closes the socket.
    pid=$(<"$HOME/host.pid")
    kill "$pid"
    while grep -qs '^State:[[:space:]]*[^ZX[:space:]]' "/proc/$pid/task/"*/status; do sleep .05; done
    ;;
esac
""")
    helper("omarchy-system-lock", "exit 0")
    helper("omarchy-hyprland-session-locked", "exec sleep 30")
    began = time.monotonic()
    armed = sp.run([app, "arm", "--audio", "--lock"], env=env, capture_output=True, timeout=25)
    assert armed.returncode and b"Camera disarmed" in armed.stderr, armed
    assert time.monotonic() - began < 12
    assert not status()["armed"]

    # The launcher starts the service but never returns. Arm must stop what it started.
    start = (root / "systemd-run").read_text().split("set -eu\n", 1)[1]
    helper("systemd-run", start + "exec sleep 30\n")
    began = time.monotonic()
    armed = sp.run([app, "arm", "--audio"], env=env, capture_output=True, timeout=25)
    assert armed.returncode and b"Unable to start" in armed.stderr, armed
    assert time.monotonic() - began < 14
    # A finished process keeps an entry without a command line where nothing reaps it, as in a container.
    pid = (root / "host.pid").read_text().strip()
    left = sp.run(["cat", f"/proc/{pid}/cmdline"], capture_output=True).stdout
    assert not status()["armed"] and not left, "The service outlived a failed launch"

    # A launcher that fails before it starts anything leaves nothing to stop.
    helper("systemd-run", "exit 1")
    helper("systemctl", """
case "$*" in
  *graphical-session.target*) echo active ;;
  *is-active*) echo inactive; exit 3 ;;
  *) exit 5 ;;
esac
""")
    armed = sp.run([app, "arm", "--audio"], env=env, capture_output=True, timeout=25)
    assert armed.returncode and b"Unable to start" in armed.stderr, armed
    helper("pactl", "echo '[]'")
    helper("systemctl", "exit 0")

    # A service nobody confirms, as when it starts after arm gave up, does not stream and ends.
    late = json.dumps(dict(camera="fake", microphone="", quality="auto", confirm=True))
    host = sp.Popen([app, "_serve", late], env=dict(env, OMARCHY_CAM_CONFIRM_MS="3000"))
    try:
        wait("armed", True)
        assert b"still being armed" in rejected("video")
        host.wait(6)
        assert not status()["armed"]
    finally:
        host.kill()
        host.wait()
    # Once confirmed it stays.
    host = sp.Popen([app, "_serve", late], env=dict(env, OMARCHY_CAM_CONFIRM_MS="2000"))
    try:
        wait("armed", True)
        with socket.socket(socket.AF_UNIX) as client:
            client.connect(tmp + "/omarchy-cam.sock")
            client.sendall(b"confirm\n")
            assert json.loads(client.recv(4096))["armed"]
        time.sleep(2.5)
        assert host.poll() is None and status()["armed"]
    finally:
        host.terminate()
        host.wait(3)

    # Clients that never send a request are dropped, and cannot fill the service.
    host = sp.Popen([app, "_serve", json.dumps(dict(camera="fake",microphone="",quality="auto"))], env=env)
    try:
        wait("armed", True)
        idle = []
        for _ in range(40):
            client = socket.socket(socket.AF_UNIX)
            client.settimeout(5)
            client.connect(tmp + "/omarchy-cam.sock")
            idle.append(client)
        time.sleep(.3)
        fds = os.listdir(f"/proc/{host.pid}/fd")
        assert len(fds) < 40, len(fds)
        began = time.monotonic()
        for client in idle:
            try:
                assert client.recv(1) == b""
            except ConnectionResetError:
                pass
            client.close()
        assert time.monotonic() - began < 4
        assert "stalled" not in status()
        # A follower stays connected past the request deadline.
        follower = socket.socket(socket.AF_UNIX)
        follower.connect(tmp + "/omarchy-cam.sock")
        follower.sendall(b"follow\n")
        assert json.loads(follower.recv(4096))["armed"]
        follower.settimeout(2.5)
        try:
            assert follower.recv(1), "Follower was dropped"
        except TimeoutError:
            pass
        follower.close()
    finally:
        host.terminate()
        host.wait(3)
    for mic in ("","fake"):
        host = sp.Popen([app, "_serve",json.dumps(dict(camera="fake",microphone=mic,quality="auto"))],env=env)
        try:
            wait("armed",True)
            if not mic:
                assert b"Cannot disarm" in run("disarm", check=False).stderr
                assert not (root/"requests").exists()
                assert b"disabled" in rejected("both")
                assert b"disabled" in rejected("audio")
                assert not (root/"requests").exists()
            mode = "audio" if mic else "video"
            stream = sp.Popen([app,"_stream",mode],env=env,stdin=sp.PIPE,stdout=sp.PIPE)
            try:
                assert stream.stdout.read(188)[0] == 0x47
                wait("streaming",True)
                assert b"already in use" in rejected("video")
                stream.stdin.close()
                stream.wait(3)
                wait("streaming",False)
            finally:
                stream.kill()
                stream.wait()
            if mic:
                combined = sp.Popen([app,"_stream","both"],env=env,stdin=sp.PIPE,stdout=sp.PIPE)
                try:
                    probe = sp.run(["ffprobe","-v","error","-analyzeduration","400000",
                                    "-probesize","180000","-show_entries","stream=codec_name",
                                    "-of","json","pipe:0"],stdin=combined.stdout,stdout=sp.PIPE,
                                    check=True,timeout=6)
                    assert {x["codec_name"] for x in json.loads(probe.stdout)["streams"]} == {"aac","h264"}
                finally:
                    combined.stdin.close()
                    combined.wait(3)
                wait("streaming",False)
            if not mic:
                assert "libx264" in (root/"requests").read_text()
                env["OMARCHY_LOOK_SCREENSHOT"] = str(root/"live.png")
                env["OMARCHY_LOOK_DELAY_MS"] = "3200"
                viewer = sp.Popen([app,"watch","kitchen"],env=env)
                try:
                    wait("streaming",True)
                    assert viewer.wait(10)==0
                    wait("streaming",False)
                    if len(sys.argv)>2:
                        Path(sys.argv[2]).write_bytes((root/"live.png").read_bytes())
                    assert (root/"live.png").stat().st_size > 35000, "No rendered frames"
                finally:
                    viewer.kill()
                    viewer.wait()
        finally:
            host.terminate()
            host.wait(3)
