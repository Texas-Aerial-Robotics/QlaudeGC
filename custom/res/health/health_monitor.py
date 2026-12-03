# QlaudeGC vehicle health monitor. Runs on the vehicle's companion computer for as long as QGC's ssh session
# lasts (started by res/health/health_monitor.sh, which sources ROS and sets the QGC_* variables below), and
# prints one JSON line every QGC_PERIOD seconds on stdout. Read-only: it never publishes, calls services or
# restarts anything.
#
#   QGC_TOPICS        expected topics, one per line: "<name> <mode>", mode = hz (subscribe and count) or
#                     presence (publisher count only)
#   QGC_SERVICES      systemd units to report, space-separated
#   QGC_DISK          folder whose file system's free space is reported (the bag folder)
#   QGC_DISCOVER_HZ   1 = also measure the rate of every lightweight topic on the domain
#   QGC_PERIOD        seconds between reports (default 2)
#   QGC_HEARTBEAT     exit when nothing arrives on stdin for this many seconds (0 = never). QGC writes a newline
#                     every couple of seconds; stdin EOF (ssh session closed) always ends the monitor.
#   QGC_ROS_DISTRO, QGC_SETUP_MISSING   from the wrapper, reported back
#
# Rates are measured without an executor: each subscription keeps a small KEEP_LAST queue that is drained with
# take_message() every DRAIN_S seconds (raw bytes, no deserialization). That costs a few microseconds per
# message instead of a full executor wake-up, which matters on a CPU-starved Jetson.

import json
import math
import os
import platform
import re
import shutil
import signal
import subprocess
import sys
import threading
import time

VERSION = 1
DRAIN_S = 0.1
GRAPH_S = 5.0
WIFI_S = 10.0
DISCOVERED_EVERY_S = 10.0
MAX_DISCOVERED_SUBS = 40
ARMED_TOPIC = '/fmu/out/vehicle_control_mode'

# Never subscribed to, whatever QGC asks for: camera-pub starts capturing as soon as anyone subscribes, and
# the maps / registered clouds are large.
BLOCKED_TOPICS = re.compile(r'^(/camera/image_raw.*|/camera/camera_info|/Laser_map|/cloud_registered.*)$')
# Not measured among discovered topics (big messages or growing ones).
HEAVY_TYPES = {
    'sensor_msgs/msg/PointCloud2', 'sensor_msgs/msg/PointCloud', 'sensor_msgs/msg/Image',
    'sensor_msgs/msg/CompressedImage', 'sensor_msgs/msg/CameraInfo', 'nav_msgs/msg/OccupancyGrid',
    'nav_msgs/msg/Path', 'visualization_msgs/msg/MarkerArray', 'livox_ros_driver2/msg/CustomMsg',
    'livox_ros_driver/msg/CustomMsg', 'livox_interfaces/msg/CustomMsg', 'octomap_msgs/msg/Octomap',
    'theora_image_transport/msg/Packet', 'ffmpeg_image_transport_msgs/msg/FFMPEGPacket',
}
SKIPPED_DISCOVERED = re.compile(r'^(/rosout|/parameter_events|/camera/.*)$')

TOOL_PATH = os.environ.get('PATH', '') + ':/usr/sbin:/sbin:/usr/bin:/bin'


# ---------------------------------------------------------------------------------------------------------
# Pure helpers (unit-tested by custom/test/health_monitor_test.py)
# ---------------------------------------------------------------------------------------------------------

def parse_topics_env(text):
    """'<name> <mode>' lines -> [(name, mode)]; mode defaults to 'hz'. Duplicates keep the first entry."""
    out, seen = [], set()
    for line in (text or '').splitlines():
        parts = line.split()
        if not parts or not parts[0].startswith('/'):
            continue
        name = parts[0]
        mode = parts[1] if len(parts) > 1 and parts[1] in ('hz', 'presence') else 'hz'
        if name not in seen:
            seen.add(name)
            out.append((name, mode))
    return out


def is_blocked(name):
    return bool(BLOCKED_TOPICS.match(name))


def is_heavy(name, type_name):
    return is_blocked(name) or type_name in HEAVY_TYPES or bool(SKIPPED_DISCOVERED.match(name))


def queue_depth(expected_hz):
    """KEEP_LAST depth that holds everything arriving between two drains (with margin)."""
    if not expected_hz or expected_hz <= 0:
        return 50
    return int(min(400, max(5, math.ceil(expected_hz * DRAIN_S * 4))))


def parse_iw_link(text):
    """`iw dev <if> link` -> {'ssid', 'dbm', 'rate'} (missing keys when not connected)."""
    out = {}
    for line in (text or '').splitlines():
        line = line.strip()
        if line.startswith('SSID:'):
            out['ssid'] = line[5:].strip()
        elif line.startswith('signal:'):
            m = re.search(r'(-?\d+(?:\.\d+)?)\s*dBm', line)
            if m:
                out['dbm'] = float(m.group(1))
        elif line.startswith('tx bitrate:'):
            out['rate'] = line[len('tx bitrate:'):].strip().split(' MCS')[0].strip()
    return out


def parse_proc_net_wireless(text):
    """/proc/net/wireless -> {ifname: level_dbm}."""
    out = {}
    for line in (text or '').splitlines()[2:]:
        if ':' not in line:
            continue
        name, rest = line.split(':', 1)
        fields = rest.split()
        if len(fields) >= 3:
            try:
                level = float(fields[2].rstrip('.'))
            except ValueError:
                continue
            if level > 0:          # some drivers report unsigned values
                level -= 256
            out[name.strip()] = level
    return out


def parse_nmcli_dev_status(text):
    """`nmcli -t -f DEVICE,TYPE,STATE,CONNECTION dev status` -> {ifname: connection} for connected wifi."""
    out = {}
    for line in (text or '').splitlines():
        parts = re.split(r'(?<!\\):', line)
        if len(parts) >= 4 and parts[1] == 'wifi' and parts[2].startswith('connected'):
            out[parts[0]] = parts[3].replace('\\:', ':')
    return out


def parse_systemctl_show(text):
    """`systemctl show -p Id,LoadState,ActiveState,SubState,NRestarts,ActiveEnterTimestampMonotonic u1 u2 ...`
    -> list of dicts in output order (blocks separated by blank lines)."""
    units, cur = [], {}
    for line in (text or '').splitlines() + ['']:
        line = line.strip()
        if not line:
            if cur:
                units.append(cur)
                cur = {}
            continue
        if '=' in line:
            k, v = line.split('=', 1)
            cur[k] = v
    return units


def service_entry(unit, uptime_s):
    name = unit.get('Id', '')
    if name.endswith('.service'):
        name = name[:-len('.service')]
    entry = {'n': name, 'load': unit.get('LoadState', ''), 'a': unit.get('ActiveState', ''),
             's': unit.get('SubState', '')}
    try:
        entry['r'] = int(unit.get('NRestarts', '') or 0)
    except ValueError:
        entry['r'] = 0
    try:
        enter_us = int(unit.get('ActiveEnterTimestampMonotonic', '') or 0)
    except ValueError:
        enter_us = 0
    if enter_us > 0 and uptime_s is not None and entry['a'] == 'active':
        entry['since'] = round(max(0.0, uptime_s - enter_us / 1e6), 1)
    return entry


class RateWindow:
    """Message rate over the last `windows` report periods."""

    def __init__(self, windows=2):
        self.windows = windows
        self.samples = []       # (count, seconds)
        self.total = 0

    def add(self, count, seconds):
        self.total += count
        if seconds <= 0:
            return
        self.samples.append((count, seconds))
        if len(self.samples) > self.windows:
            self.samples.pop(0)

    def hz(self):
        secs = sum(s for _, s in self.samples)
        if secs <= 0:
            return None
        return sum(c for c, _ in self.samples) / secs


def cpu_times(text):
    """First line of /proc/stat -> (busy, total) jiffies."""
    fields = [int(x) for x in text.split()[1:]]
    idle = fields[3] + (fields[4] if len(fields) > 4 else 0)
    total = sum(fields[:8]) if len(fields) >= 8 else sum(fields)
    return total - idle, total


# ---------------------------------------------------------------------------------------------------------
# System state (no ROS)
# ---------------------------------------------------------------------------------------------------------

def run(args, timeout=3.0):
    exe = shutil.which(args[0], path=TOOL_PATH)
    if not exe:
        return None
    try:
        r = subprocess.run([exe] + args[1:], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL, timeout=timeout, text=True)
        return r.stdout
    except (OSError, subprocess.SubprocessError):
        return None


def read_file(path):
    try:
        with open(path) as f:
            return f.read()
    except (OSError, TypeError, ValueError):
        # Jetson cvN-thermal zones return EAGAIN while the DLA is off, which Python 3.10 text IO raises as TypeError
        return None


class System:
    def __init__(self, services, disk):
        self.services = services
        self.disk = os.path.expanduser(disk) if disk else os.path.expanduser('~')
        self.last_cpu = None
        self.last_self = None
        self.wifi = []
        self.wifi_at = 0.0

    def uptime(self):
        t = read_file('/proc/uptime')
        try:
            return float(t.split()[0]) if t else None
        except (ValueError, IndexError):
            return None

    def cpu(self, now):
        out = {'n': os.cpu_count()}
        try:
            out['load'] = [round(x, 2) for x in os.getloadavg()]
        except (OSError, AttributeError):
            pass
        stat = read_file('/proc/stat')
        if stat:
            busy, total = cpu_times(stat.splitlines()[0])
            if self.last_cpu and total > self.last_cpu[1]:
                out['pct'] = round(100.0 * (busy - self.last_cpu[0]) / (total - self.last_cpu[1]), 1)
            self.last_cpu = (busy, total)
        t = os.times()
        me = t.user + t.system
        if self.last_self:
            dt = now - self.last_self[1]
            if dt > 0:
                out['self'] = round(100.0 * (me - self.last_self[0]) / dt, 1)
        self.last_self = (me, now)
        return out

    def mem(self):
        info = {}
        for line in (read_file('/proc/meminfo') or '').splitlines():
            k, _, v = line.partition(':')
            if k in ('MemTotal', 'MemAvailable'):
                info[k] = int(v.split()[0]) * 1024
        return {'avail': info.get('MemAvailable'), 'total': info.get('MemTotal')}

    def temp(self):
        best = None
        base = '/sys/class/thermal'
        try:
            zones = sorted(z for z in os.listdir(base) if z.startswith('thermal_zone'))
        except OSError:
            zones = []
        for z in zones:
            raw = read_file(f'{base}/{z}/temp')
            if not raw:
                continue
            try:
                c = int(raw.strip()) / 1000.0
            except ValueError:
                continue
            if c <= -40 or c > 200:     # disabled / bogus sensors
                continue
            if best is None or c > best[0]:
                best = (c, (read_file(f'{base}/{z}/type') or z).strip())
        return {'max': round(best[0], 1), 'zone': best[1]} if best else None

    def diskfree(self):
        path = self.disk
        while path and not os.path.isdir(path):
            path = os.path.dirname(path)
        try:
            st = os.statvfs(path or '/')
            return {'path': self.disk, 'free': st.f_bavail * st.f_frsize, 'total': st.f_blocks * st.f_frsize}
        except (OSError, AttributeError):
            du = shutil.disk_usage(path or os.path.expanduser('~'))
            return {'path': self.disk, 'free': du.free, 'total': du.total}

    def service_states(self, uptime_s):
        if not self.services:
            return []
        units = [s if '.' in s else s + '.service' for s in self.services]
        text = run(['systemctl', 'show', '--no-pager',
                    '-p', 'Id,LoadState,ActiveState,SubState,NRestarts,ActiveEnterTimestampMonotonic'] + units)
        if text is None:
            return [{'n': s, 'err': 'systemctl failed'} for s in self.services]
        out = [service_entry(u, uptime_s) for u in parse_systemctl_show(text)]
        # systemctl prints units it cannot find with Id = the requested name; keep the order QGC asked for.
        return out

    def wifi_state(self, now):
        if self.wifi_at and now - self.wifi_at < WIFI_S:
            return self.wifi
        self.wifi_at = now
        try:
            ifaces = sorted(i for i in os.listdir('/sys/class/net') if os.path.isdir(f'/sys/class/net/{i}/wireless'))
        except OSError:
            ifaces = []
        levels = parse_proc_net_wireless(read_file('/proc/net/wireless'))
        nm = None
        result = []
        for i in ifaces:
            entry = {'if': i}
            link = run(['iw', 'dev', i, 'link'])
            if link is not None:
                entry.update(parse_iw_link(link))
            else:
                if nm is None:
                    nm = parse_nmcli_dev_status(run(['nmcli', '-t', '-f', 'DEVICE,TYPE,STATE,CONNECTION', 'dev', 'status']) or '')
                if i in nm:
                    entry['ssid'] = nm[i]
                if i in levels:
                    entry['dbm'] = levels[i]
            addr = run(['ip', '-4', '-o', 'addr', 'show', 'dev', i])
            m = re.search(r'inet (\d+\.\d+\.\d+\.\d+)', addr or '')
            if m:
                entry['ip'] = m.group(1)
            result.append(entry)
        self.wifi = result
        return result


# ---------------------------------------------------------------------------------------------------------
# ROS
# ---------------------------------------------------------------------------------------------------------

class Ros:
    def __init__(self, wanted, discover_hz):
        import rclpy
        from rclpy.node import Node
        from rclpy.qos import QoSProfile, ReliabilityPolicy, DurabilityPolicy, HistoryPolicy
        self.rclpy = rclpy
        self.QoSProfile, self.Rel, self.Dur, self.Hist = QoSProfile, ReliabilityPolicy, DurabilityPolicy, HistoryPolicy
        rclpy.init(args=None)
        kwargs = {'start_parameter_services': False}
        try:
            self.node = Node('qgc_health_monitor', enable_rosout=False, **kwargs)
        except TypeError:
            self.node = Node('qgc_health_monitor', **kwargs)
        self.wanted = wanted                  # [(name, mode)]
        self.wanted_names = {n for n, _ in wanted}
        self.discover_hz = discover_hz
        self.subs = {}                        # name -> dict(sub, type, count, last, window, created, depth, sat)
        self.errors = {}                      # name -> import error
        self.types = {}                       # name -> [types]
        self.graph_at = 0.0
        self.armed = None
        self.use_take = True

    def import_type(self, type_name):
        parts = type_name.split('/')
        if len(parts) != 3:
            raise ImportError(f'unexpected type name {type_name}')
        import importlib
        module = importlib.import_module(f'{parts[0]}.{parts[1]}')
        return getattr(module, parts[2])

    def subscribe(self, name, type_name, expected_hz, now):
        try:
            cls = self.import_type(type_name)
        except Exception as e:          # noqa: BLE001 - report anything
            self.errors[name] = f'cannot import {type_name} ({type(e).__name__}); setup script missing?'
            return
        self.errors.pop(name, None)
        depth = queue_depth(expected_hz)
        qos = self.QoSProfile(history=self.Hist.KEEP_LAST, depth=depth,
                              reliability=self.Rel.BEST_EFFORT, durability=self.Dur.VOLATILE)
        raw = name != ARMED_TOPIC
        entry = {'type': type_name, 'count': 0, 'last': None, 'window': RateWindow(),
                 'created': now, 'depth': depth, 'sat': False, 'raw': raw}

        def cb(_msg, e=entry):          # only used if take_message() is unavailable (executor fallback)
            e['count'] += 1
            e['last'] = time.monotonic()
        try:
            entry['sub'] = self.node.create_subscription(cls, name, cb, qos, raw=raw)
        except Exception as e:          # noqa: BLE001
            self.errors[name] = f'subscribe failed: {e}'
            return
        old = self.subs.pop(name, None)
        if old:
            self.node.destroy_subscription(old['sub'])
        self.subs[name] = entry

    def refresh_graph(self, now, expected):
        self.graph_at = now
        self.types = {n: t for n, t in self.node.get_topic_names_and_types()}
        for name, mode in self.wanted:
            if mode != 'hz' or is_blocked(name):
                continue
            types = self.types.get(name)
            if not types:
                continue
            if name in self.subs and self.subs[name]['type'] == types[0]:
                continue
            self.subscribe(name, types[0], expected.get(name, 0), now)
        if self.discover_hz:
            extra = [n for n in self.subs if n not in self.wanted_names]
            for name in sorted(self.types):
                if name in self.wanted_names or name in self.subs or len(extra) >= MAX_DISCOVERED_SUBS:
                    continue
                t = self.types[name][0]
                if is_heavy(name, t) or self.node.count_publishers(name) == 0:
                    continue
                self.subscribe(name, t, 0, now)
                extra.append(name)

    def drain(self):
        if not self.use_take:
            return
        for e in self.subs.values():
            n = 0
            try:
                with e['sub'].handle:
                    while True:
                        r = e['sub'].handle.take_message(e['sub'].msg_type, e['raw'])
                        if r is None:
                            break
                        n += 1
                        if not e['raw']:
                            msg = r[0] if isinstance(r, tuple) else r
                            armed = getattr(msg, 'flag_armed', None)
                            if armed is not None:
                                self.armed = bool(armed)
            except AttributeError:
                # Older/newer rclpy without Subscription.handle.take_message: count from callbacks instead.
                self.use_take = False
                return
            if n:
                e['count'] += n
                e['last'] = time.monotonic()
                if n >= e['depth']:
                    e['sat'] = True

    def spin_fallback(self, seconds):
        """Executor-based counting, only used when take_message() is not available."""
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self.rclpy.spin_once(self.node, timeout_sec=max(0.0, end - time.monotonic()))

    def close_window(self, now, seconds):
        for e in self.subs.values():
            c = e['count']
            e['window'].add(c - e.get('reported', 0), seconds)
            e['reported'] = c

    def topic_entry(self, name, mode, now, period):
        types = self.types.get(name) or []
        entry = {'n': name, 't': types[0] if types else None, 'p': self.node.count_publishers(name)}
        if name in self.errors:
            entry['e'] = self.errors[name]
        if mode == 'presence' or is_blocked(name):
            entry['m'] = 'presence'
            return entry
        e = self.subs.get(name)
        if e:
            # The first ~2 periods after subscribing include discovery time: not a fair rate yet.
            if now - e['created'] >= 2 * period + 1.0:
                hz = e['window'].hz()
                if hz is not None:
                    entry['hz'] = round(hz, 2)
            if e['last'] is not None:
                entry['age'] = round(now - e['last'], 1)
            if e['sat']:
                entry['sat'] = True
                e['sat'] = False
        return entry

    def discovered(self, now, period):
        out = []
        for name in sorted(self.types):
            d = {'n': name, 't': self.types[name][0] if self.types[name] else None, 'p': self.node.count_publishers(name)}
            e = self.subs.get(name)
            if e and name not in self.wanted_names and now - e['created'] >= 2 * period + 1.0:
                hz = e['window'].hz()
                if hz is not None:
                    d['hz'] = round(hz, 2)
            out.append(d)
        return out

    def close(self):
        try:
            self.node.destroy_node()
            self.rclpy.shutdown()
        except Exception:               # noqa: BLE001
            pass


# ---------------------------------------------------------------------------------------------------------
# Main loop
# ---------------------------------------------------------------------------------------------------------

def emit(obj):
    sys.stdout.write(json.dumps(obj, separators=(',', ':')) + '\n')
    sys.stdout.flush()


def main():
    period = float(os.environ.get('QGC_PERIOD') or 2.0)
    heartbeat = float(os.environ.get('QGC_HEARTBEAT') or 0)
    wanted = parse_topics_env(os.environ.get('QGC_TOPICS', ''))
    expected = {}
    for line in os.environ.get('QGC_TOPICS_HZ', '').splitlines():
        parts = line.split()
        if len(parts) == 2:
            try:
                expected[parts[0]] = float(parts[1])
            except ValueError:
                pass
    services = os.environ.get('QGC_SERVICES', '').split()
    discover_hz = os.environ.get('QGC_DISCOVER_HZ') == '1'
    system = System(services, os.environ.get('QGC_DISK', ''))

    stop = threading.Event()
    last_rx = [time.monotonic()]

    def stdin_watch():
        try:
            while True:
                line = sys.stdin.buffer.readline()
                if not line:
                    break
                last_rx[0] = time.monotonic()
        except (OSError, ValueError):
            pass
        stop.set()

    def watchdog():
        while not stop.wait(1.0):
            if heartbeat > 0 and time.monotonic() - last_rx[0] > heartbeat:
                stop.set()
        time.sleep(3.0)
        os._exit(0)          # the main loop did not finish in time (e.g. blocked writing to a dead ssh)

    threading.Thread(target=stdin_watch, daemon=True).start()
    threading.Thread(target=watchdog, daemon=True).start()
    for name in ('SIGTERM', 'SIGHUP', 'SIGINT'):
        if hasattr(signal, name):
            signal.signal(getattr(signal, name), lambda *_: stop.set())

    ros, ros_err = None, None
    try:
        ros = Ros(wanted, discover_hz)
    except Exception as e:      # noqa: BLE001 - e.g. rclpy missing because /opt/ros was not found
        ros_err = f'{type(e).__name__}: {e}'

    base = {'v': VERSION, 'distro': os.environ.get('QGC_ROS_DISTRO') or None,
            'domain': os.environ.get('ROS_DOMAIN_ID') or None,
            'missing': os.environ.get('QGC_SETUP_MISSING', '').split() or None, 'host': platform.node()}
    last_report = time.monotonic()
    last_discovered = 0.0
    try:
        while not stop.is_set():
            now = time.monotonic()
            if ros and now - ros.graph_at >= GRAPH_S:
                try:
                    ros.refresh_graph(now, expected)
                except Exception as e:      # noqa: BLE001
                    ros_err = f'graph: {e}'
            if ros:
                if ros.use_take:
                    ros.drain()
                    time.sleep(DRAIN_S)
                else:
                    ros.spin_fallback(DRAIN_S)
            else:
                stop.wait(DRAIN_S)
            now = time.monotonic()
            if now - last_report < period:
                continue
            seconds = now - last_report
            last_report = now
            uptime = system.uptime()
            report = dict(base)
            report['t'] = round(time.time(), 1)
            report['up'] = uptime
            report['ros'] = {'ok': ros is not None and ros_err is None, 'err': ros_err}
            if ros:
                ros.close_window(now, seconds)
                report['topics'] = [ros.topic_entry(n, m, now, period) for n, m in wanted]
                report['armed'] = ros.armed
                report['take'] = ros.use_take
                if discover_hz or now - last_discovered >= DISCOVERED_EVERY_S:
                    last_discovered = now
                    report['disc'] = ros.discovered(now, period)
            report['svc'] = system.service_states(uptime)
            report['wifi'] = system.wifi_state(now)
            report['disk'] = system.diskfree()
            report['cpu'] = system.cpu(now)
            report['mem'] = system.mem()
            report['temp'] = system.temp()
            emit(report)
    except (BrokenPipeError, OSError):
        pass
    finally:
        stop.set()
        if ros:
            ros.close()
    os._exit(0)


if __name__ == '__main__':
    main()
