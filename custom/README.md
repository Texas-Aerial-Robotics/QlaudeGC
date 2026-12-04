# QlaudeGC

QGroundControl v5.1.5 (stable) custom build with a **built-in MAVLink router**.

## What it adds

- **Router engine** compiled into QGC, running on its own thread so UI stalls never delay traffic.
  It reads mavlink-router's `main.conf` format (`[UdpEndpoint]` Server/Normal, `[TcpEndpoint]`,
  `[UartEndpoint]`, `[General] TcpServerPort`, `AllowMsgIdOut`/`BlockMsgIdOut`) and routes the same way:
  targeted messages go only to endpoints that have seen the target system, broadcasts go everywhere
  except back to the source, and frames are forwarded byte-for-byte (signed frames pass through).
- **QGC keeps its normal links** (drone on UDP 14550, radios, ...). Every QGC link is bridged into the
  router: what QGC receives is routed to the endpoints, and what the endpoints send to a vehicle goes out
  through that QGC link. Default config adds **MAVSDK on UDP 14540** (`udp://:14540`).
- **Graphical config editor**: router indicator -> Configure... edits main.conf (endpoint type, address,
  port, serial device/baud/flow control, message-id filters, TCP server port), validates and applies.
  **Import...** loads any main.conf (including existing mavlink-router configs), validates it and makes it
  active (kept verbatim, comments included); **Export active config...** saves the running config to a file.
- **Toolbar indicator** (network icon): green = vehicle traffic flowing, number = active endpoints,
  red = config error, "Off" = disabled. Click for per-endpoint status (rx/tx rates, systems seen,
  CRC errors), enable switch, Configure..., and (expanded) Edit File / Open Folder / Reload and the log.
- **Multiple vehicles**: give every vehicle a unique `MAV_SYS_ID`. Per-endpoint vehicle filters
  (`AllowSrcSysOut` / `BlockSrcSysOut`, mavlink-router names) restrict an endpoint to chosen system ids;
  replies addressed to a GCS id (e.g. MAVSDK's 245) only reach endpoints allowed to see that vehicle, so
  several MAVSDK instances can share sys id 245. Editor button **MAVSDK per vehicle** adds one endpoint
  per connected vehicle at UDP `14540 + sys id` (vehicle 1 -> `udp://:14541`, ...). The indicator shows
  "Heard from" / "Forwarding from" system ids per endpoint. Commands leaving through a shared QGC UDP
  link go to every vehicle on it (QGC's UDP link behaviour); vehicles ignore ones not addressed to them.
- **TCP server** on 5760 by default so MAVSDK, mavproxy, a second QGC, etc. can share the link.
- `tar_router_cli.exe`: the same router as a console program (`tar_router_cli main.conf --stats`);
  `tar_router_cli --check file.conf` validates a config with the same rules as Import.

Config file: `%LOCALAPPDATA%\TAR\QlaudeGC\router\main.conf` (exact path shown in the indicator;
created from `res/router/main.conf` on first run).

## Layout

```
custom/
  CMakeLists.txt, cmake/CustomOverrides.cmake   build wiring, app name
  custom.qrc, res/qml, res/router/main.conf     indicator, config editor dialog, default config
  src/TarPlugin.*                               QGCCorePlugin subclass (CUSTOMCLASS)
  src/Router/MavlinkFrameParser.*               v1/v2 framer, CRC check, target extraction
  src/Router/RouterConfig.*                     main.conf parser
  src/Router/RouterEndpoint.*                   UDP server/client, TCP client/accepted, serial
  src/Router/RouterCore.*                       routing table + stats (router thread)
  src/Router/TarRouter.*                        QML facade, QGC link bridge, config editor API
  src/Router/tar_router_cli.cc                  standalone router
  test/router_test.py                           end-to-end routing test against the CLI
  test/multi_vehicle_test.py                    per-vehicle filters / shared GCS id (CLI)
  test/qgc_bridge_test.py, qgc_multi_vehicle_test.py   same, through the running app
```

## Build (Windows)

Needs VS 2022 Build Tools (C++), Qt 6.11.1 msvc2022_64 at `C:\Qt` (installed with aqtinstall), and
pip `cmake` + `ninja`. From the repo root:

```
tar-build.bat            configure + build  (RelWithDebInfo, no LTO)
tar-build.bat build      incremental build
```

Output: `build\RelWithDebInfo\QlaudeGC.exe` (see the build log for the exact path) and
`build\tar_router_cli.exe`. Test the router: `python custom\test\router_test.py build\tar_router_cli.exe`.

## Updating QGC

The custom code only touches public QGC APIs (`QGCCorePlugin`, `LinkManager`, `UDPConfiguration`), so
moving to a newer QGC tag is: fetch the tag, rebase the `tar-custom` branch, rebuild.

## TAR vehicles and network

Two vehicles are hard-coded, each with a Tailscale and a field-router address:

| Vehicle | Tailscale (`-tail`) | Field router `TAR-RAVC` (`-router`) | ROS domain |
|---|---|---|---|
| UAV (drone Jetson) | `100.66.89.102` | `192.168.0.100` | 1 |
| UGV (rover Jetson) | `100.81.151.45` | `192.168.0.200` | 2 |

- **Comm links.** Four UDP comm links, `uav-tail`, `uav-router`, `ugv-tail` and `ugv-router`, to each vehicle's
  mavlink-router on port 14550 (local ports 14561/14562/14571/14572). They are created at startup if missing, and
  put back if their address or port was edited.
- **Network detection.** Every 10 s QGC reads the PC's Wi-Fi name (`netsh wlan` on Windows, `nmcli` on Linux):
  `TAR-RAVC` means the field router; `utexas`, `utexas-iot` and anything else mean Tailscale. macOS does not give
  the Wi-Fi name to an app without Location permission, so there the Mac having an address on the router's LAN
  (192.168.0.x) means the field router (any other 192.168.0.x network is mistaken for it). When it changes, the
  matching pair of links is connected and the other pair disconnected; manual connects/disconnects are left alone
  until the network changes again. The bag recorders use the same address.
- **Code.** `src/Field/TarFieldNetwork.{h,cc}`.

## ROS bag recording

The **Bag** toolbar indicator starts and stops `ros2 bag record` on the UAV and the UGV, independently: either
vehicle can start or stop while the other records, and **Start Both / Stop Both** do both at once.

- **How it works.**
  - QGC runs `ssh` (Windows OpenSSH, key auth, `BatchMode`, so it never prompts for a password) and pipes `res/rosbag/rosbag_ctl.sh` to `bash -s` with the settings prepended as shell variables. Nothing needs to be installed on the drone.
  - The recorder runs detached (`setsid nohup`), so it keeps going if the link or QGC drops. Its state is kept on the drone in `~/.qgc_rosbag.pid` and `~/.qgc_rosbag.dir`, so a restarted QGC sees a recording that is already running.
  - **Stop** sends SIGINT to the recorder and waits up to 30 s, so rosbag2 closes the bag and writes `metadata.yaml`.
  - If the recorder dies on its own, the next status check reports it with the tail of `<bag>.log`.
- **Indicator.** Per vehicle: a red blinking dot and elapsed time while recording, an outlined dot when idle,
  grey when its companion can't be reached (e.g. `UAV ● 03:12  UGV ○`).
- **Drop-down page.** The network in use, then per vehicle: Start/Stop, Refresh, the bag path, its size and the
  free space on the companion; and Start Both / Stop Both.
- **Bag name.** Per vehicle, an optional name for the next recording (`~/QGC_bags/<name>`); empty uses
  `<prefix>_<date>_<time>`. Unsafe characters become `_`, an existing name gets the time appended, and the field
  clears once the recording starts. Claude's `rosbag_start` takes the same optional `name`.
- **Download Last Bag.** Per vehicle, copies the last finished bag folder and its `.log` to this PC with `scp`
  (same key and address), into the vehicle's *Download folder* (default `Documents\TAR bags`). Shows progress,
  can be cancelled (the partial copy is removed), skips a bag that is already there, and **Open Folder** shows it.
  Disabled while that vehicle is recording.
- **Polling.** Per vehicle, every 5 s while recording and every 30 s while idle; no polling while unreachable.
  Opening the page refreshes both.
- **Settings** (expanded page, saved per vehicle under `TarRosbag/<uav|ugv>`; the address is not a setting):

  | Setting | UAV default | UGV default |
  |---|---|---|
  | ssh key | blank (default keys) | blank (default keys) |
  | `ROS_DOMAIN_ID` | 1 | 2 |
  | Bag folder | `~/QGC_bags` | `~/QGC_bags` |
  | Bag name prefix | `uav` | `ugv` |
  | Exclude regex | `^(/camera/image_raw\|/yolo/image_annotated\|/path)$` | `^(/Laser_map\|/cloud_registered\|/cloud_registered_body\|/cloud_effected\|/path)$` |
  | Setup scripts (space-separated) | `~/raytheon-2027-drone/install/setup.bash` | `~/LIDARSLAM/autostart/ros_env.sh ~/tar_ws/install/setup.bash` |
  | Extra `ros2 bag record` arguments | blank | blank |

  - UAV: the uncompressed images (`/camera/image_raw` and the YOLO detector's `/yolo/image_annotated`, ~39 MB/s) overrun the Orin Nano eMMC and Point-LIO's `/path` grows. `/camera/image_raw/compressed` and Point-LIO's odometry (`/aft_mapped_to_init`) are recorded.
  - UGV: FAST-LIO's registered clouds and map are large and `/path` grows. Its setup scripts provide the Livox
    message type (`livox_ros_driver2/CustomMsg`), the rover's Fast DDS profile and `tar_ws` messages.
  - `/opt/ros/<distro>` is found automatically. The exclude flag is picked per distro: `--exclude` on Humble,
    `--exclude-regex` on Jazzy.
- **Claude.** The sidebar sees both recorders and the network in its context. `rosbag_status`, `rosbag_start` and
  `rosbag_stop` take `vehicle` = `uav`, `ugv` or `both`; start and stop show one approval card for the vehicles
  that need it and leave the others alone.
- **Code.**
  - `src/Rosbag/TarRosbag.{h,cc}`: the two-vehicle manager (`tarRosbag` in QML).
  - `src/Rosbag/TarRosbagRecorder.{h,cc}`: one vehicle's recorder (ssh jobs, state, settings).
  - `res/rosbag/rosbag_ctl.sh`: runs on the companion.
  - `res/qml/RosbagIndicator.qml` and `RosbagIndicatorPage.qml`: the toolbar indicator and its page.

## Vehicle health sidebar

The **stethoscope** toolbar indicator shows one dot per vehicle: green = all OK, orange = warning, red (blinking) =
problem, grey = unreachable / no data yet. Click it to open the health sidebar (right edge; it sits left of the
Claude sidebar when both are open; drag its left edge to resize).

- **What it shows, per vehicle.**
  - Summary line (first problem, or "N problems" with the full list under it) and an **ARMED** badge from
    `/fmu/out/vehicle_control_mode.flag_armed`.
  - **Network**: ping RTT and loss over the last 15 pings to the address QGC uses (Tailscale or field router),
    the monitor session state, the ROS distro/domain, and the vehicle's Wi-Fi (SSID, signal in dBm/%, IP).
    The ground station's mode and SSID are in the header.
  - **Ping history** (drop-down under Ping): every ping over the last 30 min as one bar per pixel column (worst RTT
    in it), orange above 250 ms, red where a ping was lost, with the 250 ms line dashed. The collapsed line shows
    the max RTT and when, the rolling average over the last minute and the lost count; hovering the graph shows that ping's time and RTT.
    Cleared when the address changes.
  - **Topics**: the expected list with measured rate vs expected. Red = no publisher, or a publisher but 0 Hz;
    orange = below expected minus tolerance, or the message type is not importable on the vehicle (setup script);
    grey = measuring / no data; blue = informational (`/dice_coords`).
  - **Services**: `systemctl` state, restarts, time since it became active (orange if it restarted in the last
    minute: a crash loop under `Restart=always`).
  - **System**: free space in the bag folder's file system, CPU % and load, hottest thermal zone, memory, uptime,
    and the monitor's own CPU use.
  - **All topics on the domain** (collapsed on the UAV): every topic with its publisher count, and the rate of the
    lightweight ones when "Measure the rate of every lightweight topic" is on (default on the UGV).
- **How it works.**
  - Ping every 2 s from this PC (`ping -n 1 -w 1000`; a TCP connect to port 22 if `ping` cannot run). Pings run
    even when ssh fails, so "unreachable" and "reachable but ssh/ROS broken" (red) look different.
  - While the vehicle answers pings, **one persistent ssh session** per vehicle (same Windows OpenSSH options and
    key as the bag recorder) pipes `res/health/health_monitor.sh` + `health_monitor.py` to `bash -s`. It sources
    `/opt/ros/<distro>` and the setup scripts, sets `ROS_DOMAIN_ID`, and runs one Python/rclpy process that prints
    a JSON line every 2 s. Nothing is installed on the vehicle.
  - Topic rates are measured on the vehicle with best-effort subscriptions and raw (undeserialized) messages,
    drained with `take_message()` every 0.1 s instead of an executor. Types come from the ROS graph.
  - The monitor session is read-only: no publishing, service calls or restarts. `/camera/image_raw*`, `/camera/camera_info`,
    `/Laser_map` and `/cloud_registered*` are never subscribed to (camera-pub starts capturing for any
    subscriber); among discovered topics, point clouds, images, maps and paths are not measured.
  - The session is restarted with backoff (2 s doubling to 60 s) when it fails or no report arrives for 25 s, and
    right away when the network or a setting changes. QGC writes a newline every 2 s; the remote monitor exits when
    its stdin closes or those stop for 20 s, so it never outlives the session.
- **Restart Point-LIO / Restart FAST-LIO.** One button per vehicle, greyed out while the monitor reports the
  vehicle armed (a restart clears the map and puts the pose back at the origin). It asks for confirmation, and
  warns when the arming state is unknown. Each press is a one-shot ssh command (`res/health/slam_restart.sh`):
  - UAV: calls `/slam/reset` (slam-reset.service), which restarts `point-lio.service` and itself refuses while armed.
  - UGV: `sudo -n systemctl restart fastlio.service px4bridge.service`, refused on the rover when the bridge's
    state file (`/tmp/fastlio_px4_bridge.state`) says armed.
- **Thresholds.** Topic: green at or above `expected x (1 - tolerance)`. Disk: orange < 5 GB, red < 1 GB free.
  Temperature: orange >= 80 °C, red >= 95 °C. Wi-Fi: orange <= -75 dBm, red <= -85 dBm. Ping: orange at >= 20 %
  loss or > 250 ms. CPU >= 95 % and low memory (< 10 %) are shown orange; CPU is not counted as a problem.
- **Settings** (sidebar > Settings, saved under `TarHealth/<uav|ugv>`): monitor on/off, the expected-topic list
  (`<topic> <expected Hz> [tolerance %] [info] [presence]`, `#` comments), the systemd units, and "measure every
  lightweight topic". The ssh key, `ROS_DOMAIN_ID`, setup scripts and bag folder are the **Bag recorder's**
  settings for the same vehicle (editable in either place).

  | | UAV default | UGV default |
  |---|---|---|
  | Topics | `/unilidar/cloud 4 40`, `/unilidar/imu 250 20`, `/l2c/imu 250 20`, `/aft_mapped_to_init 84 30`, `/fmu/in/vehicle_visual_odometry 26 30`, `/fmu/out/vehicle_odometry 80 30`, `/fmu/out/sensor_combined 80 30`, `/fmu/out/vehicle_attitude 80 30`, `/fmu/out/vehicle_control_mode 2 50`, `/yolo/detections 20 50`, `/dice_coords 0 0 info` | `/dice_coords 0 0 info` |
  | Services | `unilidar l2-imu-corrector point-lio pointlio-px4-bridge slam-reset slam-watchdog uxrce_agent camera-relay yolo-stream dice-coords dice-bridge mavlink-router` | none |
  | Measure all lightweight topics | off | on |

- **Code.**
  - `src/Health/TarHealth.{h,cc}`: both vehicles and the sidebar state (`tarHealth` in QML).
  - `src/Health/TarHealthMonitor.{h,cc}`: one vehicle (ping, ssh session, report parsing, settings).
  - `src/Health/TarHealthLogic.{h,cc}`: topic-list format and the green/orange/red rules (no Qt GUI).
  - `src/Field/TarSsh.{h,cc}`: ssh/scp program, options and quoting shared with the bag recorder.
  - `res/health/health_monitor.{sh,py}`: runs on the vehicle.
  - `res/qml/HealthIndicator.qml`, `HealthPanel.qml`: toolbar indicator and sidebar.
  - Tests: `test/TarHealthLogicTest.cc` (`cmake --build build --target tar_health_test`, then run
    `build\tar_health_test.exe`) and `test/health_monitor_test.py` (`python custom\test\health_monitor_test.py`).

## UGV low-battery lockout

While the UGV's battery is at or below **22.0 V**, QGC shows a full-screen red warning and refuses to send the UGV
anything that makes it act.

- **Trigger.** The UGV is the connected rover (or the vehicle on a `ugv-*` comm link). Its battery voltage is
  sampled once a second: two samples in a row at or below 22.0 V lock it; it unlocks after five samples in a row
  above 22.3 V, or when the UGV disconnects. Readings below 1 V (no battery sensor) are ignored.
- **Blocked.** Arming, every other `COMMAND_LONG` / `COMMAND_INT`, mode changes, manual control (joystick),
  setpoints, mission uploads, parameter writes and the MAVLink shell, whoever asks for them (toolbar, Fly view,
  Claude). The message is dropped in `Vehicle::sendMessageOnLinkThreadSafe` through
  `QGCCorePlugin::mavlinkOutgoingMessageAllowedThreadSafe`, and a popup says why.
- **Still allowed.** Disarming (also from the warning itself), flight termination, and read-only requests
  (parameter and mission downloads, message requests), so the UGV stays visible. The UAV is not affected.
- **Warning.** Covers the whole window and takes all input. "Acknowledge" shrinks it to a flashing banner across
  the top so the UAV can still be operated; the UGV stays locked. Clicking the banner brings the warning back,
  and so does every new lock.
- **Code.** `src/Guard/TarBatteryGuard.{h,cc}`, `src/Guard/TarBatteryGuardLogic.{h,cc}` (pure, tested by
  `test/TarBatteryGuardLogicTest.cc`: `cmake --build build --target tar_battery_guard_test`),
  `res/qml/BatteryGuardOverlay.qml`.

## Claude chat sidebar

Click the chat-bubble icon in the toolbar to open a Claude chat panel on the right side of the window. Drag its left edge to resize it.

- **How it works.**
  - Each message runs the locally installed Claude Code CLI (`claude -p`, stream-json) in the background, and the next message resumes the same session.
  - The conversation is saved to `%APPDATA%\QGroundControl\QlaudeGC Daily\assistant\chat.json`.
  - **New** starts a fresh session.
- **Live context.** Each message carries a snapshot of QGC's state at the moment you press Send:
  - every vehicle's mode, armed and flying state, prearm error, GPS, batteries, altitude, position and recent vehicle messages;
  - the router's endpoints and rates, any config errors and the log tail.

  The snapshot is not shown in the chat. Use **Settings > Preview context** to see exactly what is sent, or turn the snapshot off there.
- **Vehicle parameters.** QGC hosts a small MCP server named `qgc` on `127.0.0.1`.
  - It listens on a random port and requires a per-launch token. Its config is written to `assistant\mcp.json`.
  - Tools:
    - `list_vehicles`;
    - `search_parameters` (by name or description);
    - `get_parameters` (value, units, min/max, default, options, bitmask bits, whether a reboot is required);
    - `set_parameters`.
  - **Approval.** `set_parameters` first checks each value against the parameter's type and range. It then shows an approval card in the chat listing old → new values, the reason, and warnings (vehicle armed, reboot needed). Nothing is sent until you click **Approve**. The tool waits for the vehicle to acknowledge the writes and reports back.
  - **Reject, stop or timeout.** Reject, Stop, or no answer within 10 minutes all leave the vehicle unchanged.
  - Arming, flight modes and other vehicle commands are not exposed.
- **QGC app settings.** `search_app_settings`, `get_app_settings` and `set_app_settings` cover every visible QGC setting group (video, units, maps, fly/plan view, auto-connect, MAVLink, RTK, ADS-B, joystick, logs...).
  - Settings are named `<group>.<name>`, e.g. `video.videoSource`, `video.rtspUrl`. Enum settings accept the option label.
  - Changes use the same approval card and are applied and saved as soon as you approve.
- **Comm Links.** `list_comm_links`, `set_comm_link` (create or edit by name, optionally connect; UDP `localPort`/`hostList`, TCP `host`/`port`, serial `portName`/`baud`/..., `autoConnect`, `highLatency`) and `comm_link_action` (connect, disconnect, delete). Every change needs approval.
- **Everything else.** `qgc_inspect`, `qgc_set_property` and `qgc_call` reflect QGC's live object tree, the same Q_PROPERTYs and Q_INVOKABLEs the UI uses.
  - Roots: `vehicle` (active), `vehicle<sysid>`, `multiVehicleManager`, `linkManager`, `settingsManager`, `videoManager`, `joystickManager`, `adsbVehicleManager`, `positionManager`, `corePlugin`, `QGroundControl` (QML singleton), `window`. Paths use dots and `[index]`; Vehicle also exposes `missionManager`, `geoFenceManager`, `rallyPointManager`.
  - Getter-style calls (`get*`, `is*`, `has*`, `find*`...) run directly. Every property write and other call shows an approval card, with warnings when it targets an armed or flying vehicle.
  - Objects returned by calls become handles `$N` that later paths and arguments can use.
- **Input history.** Up/Down in the message box recall messages you sent (when the cursor is on the first/last line), like a terminal.
- **Slash commands.** Claude Code commands that work in print mode can be typed in the sidebar, e.g. `/goal <condition>`, `/cost`, `/config key=value`. Commands that only reply (like `/cost`) show their output as a normal message. `/goal` keeps Claude working until the condition is met; press Stop to end it early.
- **File permissions.** These apply to files only; parameter changes always need approval.
  - **Read only** (the default): Read, Glob, Grep, WebSearch and WebFetch.
  - **Can edit files**: also Edit and Write.
  - Shell tools are always blocked, and Claude cannot command vehicles.
  - The router config folder is added with `--add-dir`, so Claude can read the config, and edit it in edit mode. Press Reload afterwards.
- **Requirements.** Claude Code must be installed and signed in (run `claude` once in a terminal). It is found on PATH or in `~/.local/bin`.
  - If it isn't signed in, the chat shows an error with a **Sign in to Claude Code...** button that opens Claude Code in a terminal. Sign in there, then resend; the conversation is kept.
  - If a saved conversation can't be resumed, the sidebar starts a new one and resends the message automatically.
  - The working folder defaults to `Desktop\TAR` and can be changed in Settings, along with the model.
- **Code.**
  - `src/Assistant/TarAssistant.{h,cc}`: runs the CLI, parses the stream-json output, builds the context snapshot and holds the chat model.
  - `src/Assistant/TarMcpServer.{h,cc}`: the MCP server (HTTP and JSON-RPC) and the parameter tools.
  - Tests: `test/fake_px4_params.py`, a fake PX4 with parameters, and `test/qgc_param_tools_test.py`, which runs 12 checks against the running app.
  - `res/qml/AssistantPanel.qml` and `AssistantIndicator.qml`: the panel and its toolbar button.
  - `TarPlugin::createRootWindow` adds the panel to the main window.
