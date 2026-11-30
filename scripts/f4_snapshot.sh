#!/bin/bash
# F4 单串口快照：进程 / fd / 线程 / 日志 / metrics / dmesg
B=${RK_CAM_DIR:-$(cd "$(dirname "$0")/.." && pwd)}
M=${RK_METRICS_FILE:-$B/data/metrics.csv}

NOW=$(date '+%T.%3N' 2>/dev/null || date '+%T')
echo "===== $NOW ====="

PID=$(pidof rk_cam_rtsp 2>/dev/null | awk '{print $1}')
if [ -n "$PID" ]; then
    ps -o pid,stat,pcpu,rss,etime,cmd -p "$PID"
    fd=$(ls /proc/$PID/fd 2>/dev/null | wc -l)
    thr=$(awk '/Threads/{print $2}' /proc/$PID/status 2>/dev/null)
    echo "fd=$fd threads=$thr"
else
    echo "rk_cam_rtsp: NOT RUNNING"
fi

echo "--- last demo.log ---"
tail -n 8 /tmp/demo.log 2>/dev/null

echo "--- last metrics ---"
tail -n 2 "$M" 2>/dev/null

echo "--- dmesg (ov8858/rkisp/csi/mipi) ---"
dmesg 2>/dev/null | grep -i -E "ov8858|rkisp|csi2-dphy|mipi" | tail -n 12
echo
