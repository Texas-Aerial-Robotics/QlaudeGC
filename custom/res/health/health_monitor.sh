# QlaudeGC vehicle health monitor launcher. Sent over ssh to the companion computer as `bash -s`, with these
# variables prepended by QGC (all single-quoted):
#   QGC_DOMAIN        ROS_DOMAIN_ID ("" = leave unset)
#   QGC_SETUP         extra setup scripts to source after /opt/ros, space-separated (shared with the bag recorder)
#   QGC_TOPICS        expected topics, "<name> <hz|presence>" per line
#   QGC_TOPICS_HZ     "<name> <expected Hz>" per line (sizes the receive queues)
#   QGC_SERVICES      systemd units, space-separated
#   QGC_DISK          bag folder (free space)
#   QGC_DISCOVER_HZ   1 = measure every lightweight topic on the domain
#   QGC_PERIOD        seconds between reports
#   QGC_HEARTBEAT     seconds without input from QGC before the monitor exits
# The Python monitor (health_monitor.py) is appended by QGC between the QGC_PY_EOF markers and runs with this
# ssh session's stdin, so it exits when the session closes. Everything the setup scripts print goes to stderr
# so stdout carries only JSON lines.

case "$QGC_DISK" in
    "~") QGC_DISK="$HOME" ;;
    "~/"*) QGC_DISK="$HOME/${QGC_DISK#\~/}" ;;
esac

QGC_ROS_DISTRO=""
for d in jazzy humble iron rolling; do
    if [ -f "/opt/ros/$d/setup.bash" ]; then
        # shellcheck disable=SC1090
        . "/opt/ros/$d/setup.bash" </dev/null >&2
        QGC_ROS_DISTRO="$d"
        break
    fi
done
QGC_SETUP_MISSING=""
for s in $QGC_SETUP; do
    case "$s" in "~/"*) s="$HOME/${s#\~/}" ;; esac
    if [ -f "$s" ]; then
        # shellcheck disable=SC1090
        . "$s" </dev/null >&2
    else
        QGC_SETUP_MISSING="$QGC_SETUP_MISSING $s"
    fi
done
[ -n "$QGC_DOMAIN" ] && export ROS_DOMAIN_ID="$QGC_DOMAIN"
export QGC_TOPICS QGC_TOPICS_HZ QGC_SERVICES QGC_DISK QGC_DISCOVER_HZ QGC_PERIOD QGC_HEARTBEAT QGC_ROS_DISTRO QGC_SETUP_MISSING

if ! command -v python3 >/dev/null 2>&1; then
    echo '{"v":1,"fatal":"python3 not found on the vehicle"}'
    exit 1
fi

# read -d '' instead of $(cat <<...): no command-substitution parsing of the Python source.
QGC_PY=""
IFS= read -r -d '' QGC_PY <<'QGC_PY_EOF' || true
@QGC_HEALTH_MONITOR_PY@
QGC_PY_EOF
# The trailing argument marks the process in `ps` (the script itself is passed with -c).
exec python3 -u -c "$QGC_PY" qgc-health-monitor
