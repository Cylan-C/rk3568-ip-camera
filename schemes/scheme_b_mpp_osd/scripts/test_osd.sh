#!/bin/bash
#
# 10_project_mpp_osd 测试脚本
#
# 用法：
#   ./scripts/test_osd.sh ai_on  [duration_seconds]
#   ./scripts/test_osd.sh ai_off [duration_seconds]
#
# 默认 duration = 2400 秒（40 分钟）。
#
# 说明：
#   - ai_on 使用 config/rk_cam_rtsp.conf
#   - ai_off 使用 config/ai_off.conf
#   - 启动后请另开 VLC/ffplay 连接 RTSP，脚本只负责应用和采集
#   - 结束后自动把 /tmp 里的 resource_monitor 输出复制到 RUN 目录
#

set -u

MODE="${1:-ai_on}"
DURATION="${2:-2400}"

case "$MODE" in
    ai_on)
        CONFIG_NAME="rk_cam_rtsp.conf"
        LABEL="ai_on_osd"
        ;;
    ai_off)
        CONFIG_NAME="ai_off.conf"
        LABEL="ai_off_osd"
        ;;
    *)
        echo "用法: $0 {ai_on|ai_off} [duration_seconds]"
        exit 1
        ;;
esac

APP=$(cd "$(dirname "$0")/.." && pwd)
CONFIG="$APP/config/$CONFIG_NAME"
RUN="${RUN_DIR:-$APP/data/${MODE}_osd_$(date +%Y%m%d_%H%M%S)}"
RES="/tmp/res_${MODE}_osd"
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
echo "metrics : $RK_METRICS_FILE"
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
if [ "$MODE" = "ai_on" ]; then
    if grep -q "OSD enabled" "$LOGFILE"; then
        echo "MPP OSD : enabled"
    else
        echo "MPP OSD : not found in startup log (check overlay config/errors)"
    fi
else
    echo "MPP OSD : off (ai_off)"
fi
echo
echo "请现在用 VLC/ffplay 连接 RTSP，确保有客户端消费视频。"
echo

chmod +x "$APP/scripts/resource_monitor.sh" 2>/dev/null || true

# 清掉同名旧资源文件，避免把上一次 /tmp 数据混进来
rm -f "${RES}_"* 2>/dev/null || true

# 前台运行资源监测；结束后继续执行后面的停止和复制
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
