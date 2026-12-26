# Omarchy Cam

![Omarchy Cam displaying a synthetic test chart over a local test connection](preview.png)

Check in on an open Omarchy laptop from another Omarchy machine. Watch live video, listen, or do both over SSH. The camera laptop can stay locked. No recording or public streaming port.

The bar widget shows the state of **this device**. A crossed-out camera means disarmed, a camera means armed, and a red dot means someone is streaming video or audio. Click to open the device list. Right-click to open local controls when disarmed or to stop sharing immediately when armed. Middle-click always opens local controls.

## Installation

Install on each Omarchy computer you want to use as a viewer or camera. **The plugin needs the companion app.** Adding the plugin downloads its source. Build the app once on each computer before using the controls. The plugin never builds software, changes SSH settings or arms a device on its own.

On Omarchy 4.6, install missing build and runtime dependencies, then add the widget:

```sh
omarchy pkg add base-devel cmake qt6-base qt6-declarative qt6-svg qt6-wayland mpv ffmpeg libpulse openssh jq python upower
omarchy plugin add https://github.com/a-polle/omarchy-cam.git --enable
```

If you already added the marketplace plugin, start here. Review the source before building.

```sh
cd ~/.config/omarchy/plugins/alex.cam
bin/test && cmake --install build --prefix "$HOME/.local"
~/.local/bin/omarchy-cam check
```

The viewer expects the executable at `~/.local/bin/omarchy-cam`. Tailscale is optional. Any route that works with SSH will work. The app uses the Omarchy session, systemd user services, PipeWire's PulseAudio interface and UPower.

**Existing source installs** can run the same build and install commands from their checkout. Run `bin/integrate` only if you want the local widget and **Trigger → Share → Camera** menu entries. It copies the widget for non-Git installs, enables it on the right and backs up an existing menu before adding entries. Skip this step for the standard marketplace installation.

## First check-in

1. Install the app on both computers. Set up key-based SSH from the viewer to the camera laptop. Verify the host key on the first connection. Check that `ssh -o BatchMode=yes kitchen true` works, replacing `kitchen` with your host.
2. On the camera laptop, open **Omarchy Cam → This device**. Choose the camera, preview the framing and stop the preview. Turn on **Allow listening** if you want audio. Keep the lid open and connect power.
3. Choose **Lock & Leave** or **Arm**. The first also locks the desktop. Closing the window leaves the laptop armed.
4. On the viewer, open **Omarchy Cam**, select the laptop and choose **Watch**, **Listen** or **Watch + listen**. The list includes online Linux Tailscale peers and SSH aliases. An entry doesn't guarantee the app is installed or armed.
5. **Stop** ends viewing. **Disarm** on the camera laptop also ends the active stream and prevents further connections through the app. Right-click the camera indicator to disarm quickly. Signing out or rebooting clears armed mode.

Use only devices you control and make sure people in range know about the camera and microphone. Anyone with SSH access to your account can use its shell, including running the arm command. Only grant that access to people and devices you trust. Muting silences local playback. Stop the stream to release the microphone.

## Updates and removal

Disarm and close the app before updating or removing it. For marketplace installs, run `omarchy plugin update alex.cam`, then repeat the build and install commands in the plugin directory. For a separate checkout, update that checkout, rebuild, install and rerun `bin/integrate` if used previously.

To hide the widget, run `omarchy plugin disable alex.cam`. To remove it, save any edits in the plugin directory first, then run:

```sh
~/.local/bin/omarchy-cam disarm
omarchy plugin remove alex.cam
```

To remove the companion app, remove these installed paths under `~/.local/`:

- `bin/omarchy-cam`
- `share/applications/omarchy-cam.desktop`
- `share/icons/hicolor/scalable/apps/omarchy-cam.svg`
- `share/omarchy-cam/`
- `share/licenses/omarchy-cam/LICENSE`

If you ran `bin/integrate`, remove the five `trigger.share.camera` entries from `~/.config/omarchy/extensions/omarchy-menu.jsonc`. Preferences in `~/.config/omarchy/cam.conf` can be kept for a future install.

## CLI

| On the camera laptop | Action |
|---|---|
| `omarchy-cam home` | Select inputs and quality |
| `omarchy-cam arm` | Allow video until disarmed or signed out |
| `omarchy-cam arm --audio --lock` | Allow video and audio, then lock |
| `omarchy-cam arm --quality low` | Limit video to 640 pixels wide at 12 fps |
| `omarchy-cam status` | Check power, permissions and streaming state |
| `omarchy-cam disarm` | Stop the user service and release the devices |

| On the viewer | Action |
|---|---|
| `omarchy-cam` | Open the desktop app |
| `omarchy-cam devices` | List SSH and Tailscale destinations |
| `omarchy-cam watch kitchen` | Watch video |
| `omarchy-cam watch kitchen --audio` | Watch with sound |
| `omarchy-cam listen kitchen` | Listen without opening the camera |
| `ssh kitchen '~/.local/bin/omarchy-cam status'` | Check a remote host |

Omit the hostname for a picker. The viewing commands open the native player. `check`, `status` and `devices` run without a display and accept `--json`. Run `omarchy-cam check` to list local inputs and missing tools. It does not start capture.

| Key | Action |
|---|---|
| Space | Start or stop remote viewing |
| F | Toggle fullscreen |
| M | Mute or unmute playback |
| R | Refresh devices |
| Esc | Exit fullscreen, stop, or go back |
| ? | Show shortcuts |
| Q | Quit the window |

## Operation and troubleshooting

- The host runs a transient systemd user service bound to the graphical session. It inhibits sleep on AC power through logind. Check `keepAwake` in `status`. A missing power service or a denied inhibitor can allow sleep. Keep the laptop ventilated.
- Only one viewer can connect at a time. A private Unix socket connects the SSH relay to the service. The service releases the encoder when the connection ends or heartbeats stop for 12 seconds.
- Video uses V4L2 and H.264. Automatic quality targets 720p at 15 fps, high targets 720p at 30 fps. The encoder tries VAAPI, then software encoding, then the low preset if startup fails. Audio uses the selected PipeWire Pulse source and mono AAC. FFmpeg sends MPEG-TS through SSH to embedded libmpv.
- If a device is busy, close other camera apps. If an input disappears, disarm, refresh and select the replacement. Check `journalctl --user -u omarchy-cam.service` for startup errors.
- Settings live in `~/.config/omarchy/cam.conf`. Media is never written to the settings file. The tests use a generated pattern and tone with temporary settings and sockets.

## Tests and license

Run `bin/test` for the Qt and streaming tests. On Omarchy, run `omarchy plugin validate .` and `python3 tests/widget.py` from the repository root to check the manifest, controls and status changes in an isolated Quickshell. The preview shows a synthetic stream.

Released under the [MIT License](LICENSE).
