# QlaudeGC SLAM restart. Sent over ssh to the companion computer as `bash -s`, with these variables prepended
# by QGC (all single-quoted):
#   QGC_DOMAIN        ROS_DOMAIN_ID ("" = leave unset)
#   QGC_SETUP         extra setup scripts to source after /opt/ros, space-separated (shared with the bag recorder)
#   QGC_SLAM_SERVICE  std_srvs/Trigger service that restarts SLAM on the vehicle ("" = restart the units below).
#                     The drone's /slam/reset refuses while PX4 reports armed.
#   QGC_SLAM_UNITS    systemd units to restart when there is no service, space-separated
#   QGC_SLAM_STATE    file whose 4th field is the arming state (1/0/-1) and 1st field its /proc/uptime time
#                     stamp (the rover's FAST-LIO -> PX4 bridge state), "" = none. Armed and fresh: refused.
# QGC already refuses while its health monitor reports the vehicle armed; these are the vehicle's own checks.
# Output is one KEY=VALUE line, OK=<message> or ERROR=<message>.

one_line() {
    tr '\n\r' '  ' | cut -c1-300
}

if [ -n "$QGC_SLAM_SERVICE" ]; then
    for d in jazzy humble iron rolling; do
        if [ -f "/opt/ros/$d/setup.bash" ]; then
            # shellcheck disable=SC1090
            . "/opt/ros/$d/setup.bash" </dev/null >&2
            break
        fi
    done
    for s in $QGC_SETUP; do
        case "$s" in "~/"*) s="$HOME/${s#\~/}" ;; esac
        # shellcheck disable=SC1090
        [ -f "$s" ] && . "$s" </dev/null >&2
    done
    if ! command -v ros2 >/dev/null 2>&1; then
        echo "ERROR=ros2 not found (no /opt/ros/<distro>/setup.bash)"
        exit 0
    fi
    [ -n "$QGC_DOMAIN" ] && export ROS_DOMAIN_ID="$QGC_DOMAIN"
    # `ros2 service call` waits forever for a service that is not there, hence the timeout.
    out=$(timeout 45 ros2 service call "$QGC_SLAM_SERVICE" std_srvs/srv/Trigger 2>&1)
    rc=$?
    message=$(printf '%s\n' "$out" | sed -n "s/.*message=['\"]\(.*\)['\"])[[:space:]]*$/\1/p" | tail -n 1)
    if printf '%s\n' "$out" | grep -q 'success=True'; then
        echo "OK=${message:-restarted}"
    elif printf '%s\n' "$out" | grep -q 'success=False'; then
        echo "ERROR=${message:-$QGC_SLAM_SERVICE refused}"
    elif [ "$rc" = 124 ]; then
        echo "ERROR=No answer from $QGC_SLAM_SERVICE within 45 s (is its service running?)"
    else
        echo "ERROR=$QGC_SLAM_SERVICE failed: $(printf '%s' "$out" | tail -n 3 | one_line)"
    fi
    exit 0
fi

if [ -z "$QGC_SLAM_UNITS" ]; then
    echo "ERROR=Nothing to restart is configured for this vehicle"
    exit 0
fi
if [ -n "$QGC_SLAM_STATE" ] && [ -r "$QGC_SLAM_STATE" ]; then
    read -r s_now _ _ s_armed <"$QGC_SLAM_STATE"
    age=$(awk -v then="$s_now" '{ printf "%d", $1 - then }' /proc/uptime 2>/dev/null)
    if [ "$s_armed" = 1 ] && [ "${age:-999}" -ge -2 ] && [ "${age:-999}" -le 5 ]; then
        echo "ERROR=Refused: vehicle is armed. Disarm before restarting SLAM."
        exit 0
    fi
fi
# shellcheck disable=SC2086
if err=$(sudo -n systemctl restart $QGC_SLAM_UNITS 2>&1); then
    echo "OK=Restarted $QGC_SLAM_UNITS: map cleared, pose reset to origin."
else
    echo "ERROR=systemctl restart $QGC_SLAM_UNITS failed: $(printf '%s' "$err" | one_line)"
fi
