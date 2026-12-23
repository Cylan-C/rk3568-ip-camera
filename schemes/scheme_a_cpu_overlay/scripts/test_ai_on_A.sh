#!/bin/bash
#
# 7_project_add_ai 方案 A（RGA copy + CPU 画框）AI on 测试脚本
#
# 用法：
#   ./scripts/test_ai_on_A.sh [duration_seconds]
#
# 默认 2400 秒（40 分钟）。
# 与 10 项目方案 B 对比时，请使用相同的 VLC --network-caching 参数。
#

set -u

DURATION="${1:-2400}"
APP=$(cd "$(dirname "$0")/.." && pwd)
CONFIG="$APP/config/rk_cam_rtsp.conf"
LABEL="ai_on_A"
RUN="${RUN_DIR:-$APP/data/ai_on_A_$(date +%Y%m%d_%H%M%S)}"
RES="/tmp/res_${LABEL}"
PIDFILE="$RUN/rk_cam.pid"
LOGFILE="$RUN/rk_cam.log"
APP_PID=""

stop_app()
{
    if [ -z "$APP_PID" ]; then
        return
    fi
    if kill -0 "$APP_PID" 2>/dev/null; then
        echo "stop app pid=$APP_PID"
        kill "$APP_PID" 2>/dev/null || true
        for _ in $(seq 1 20); do
            kill -0 "$APP_PID" 2>/dev/null || break
            sleep 0.2
        done
        if kill -0 "$APP_PID" 2>/dev/null; then
            kill -9 "$APP_PID" 2>/dev/null || true
        fi
    fi
    APP_PID=""
}

cleanup()
{
    stop_app
}
trap cleanup EXIT INT TERM

if [ ! -f "$CONFIG" ]; then
    echo "config not found: $CONFIG"
    exit 1
fi
if [ ! -x "$APP/rk_cam_rtsp" ]; then
    echo "app not found: $APP/rk_cam_rtsp"
    exit 1
fi
if pgrep -x rk_cam_rtsp >/dev/null 2>&1; then
    echo "rk_cam_rtsp is already running, stop it first:"
    pgrep -af rk_cam_rtsp
    exit 1
fi

mkdir -p "$RUN"
cd "$APP" || exit 1

export LD_LIBRARY_PATH="$APP/mpp_lib:$APP:${LD_LIBRARY_PATH:-}"
export RK_METRICS_FILE="$RUN/metrics.csv"
export RK_CAM_CONFIG="$CONFIG"

echo "run dir : $RUN"
echo "config  : $CONFIG"
echo "label   : $LABEL"
echo "duration: ${DURATION}s"
echo "scheme  : A (RGA copy + CPU draw + MPP)"
echo

nohup ./rk_cam_rtsp > "$LOGFILE" 2>&1 &
APP_PID=$!
echo "$APP_PID" > "$PIDFILE"

sleep 2
if ! kill -0 "$APP_PID" 2>/dev/null; then
    echo "app exited early, log:"
    tail -n 40 "$LOGFILE"
    exit 1
fi

echo "app pid : $APP_PID"
echo
echo "请现在用 VLC/ffplay 连接 RTSP，确保有客户端消费视频。"
echo "与 10 项目对比时，VLC 参数保持一致，例如："
echo "  vlc --rtsp-tcp --network-caching=300 rtsp://192.168.137.2:8554/live"
echo

chmod +x "$APP/scripts/resource_monitor.sh" 2>/dev/null || true

rm -f "${RES}_"* 2>/dev/null || true

"$APP/scripts/resource_monitor.sh" \
    -p "$APP_PID" \
    -i 2 \
    -d "$DURATION" \
    -l "$LABEL" \
    -o "$RES"

echo
echo "resource monitor done, copy outputs..."
for f in "${RES}_"*; do
    if [ -e "$f" ]; then
        cp -f "$f" "$RUN/"
        echo "  copied $(basename "$f")"
    fi
done

stop_app
trap - EXIT INT TERM

echo
echo "done."
echo "RUN=$RUN"
ls -lh "$RUN"
echo
echo "last app log:"
tail -n 20 "$LOGFILE"
