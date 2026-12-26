"""Exercise the installed protocol without a camera, microphone, or SSH server."""
import json
import os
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
