#!/bin/bash
# 采集假死兜底：
#   1) 进程异常退出 -> 自动重启
#   2) 连续失败 N 次 -> 可选 reboot（ALLOW_REBOOT=1）
#
# 用法：
#   ./rk_cam_watchdog.sh
#   ALLOW_REBOOT=1 REBOOT_AFTER=3 ./rk_cam_watchdog.sh

B=${RK_CAM_DIR:-$(cd "$(dirname "$0")/.." && pwd)}
APP="${RK_CAM_APP:-$B/rk_cam_rtsp}"
LOG=/tmp/demo.log
WLOG=/tmp/watchdog.log

REBOOT_AFTER=${REBOOT_AFTER:-3}
ALLOW_REBOOT=${ALLOW_REBOOT:-0}

fails=0
APP_PID=""

log() {
    now=$(date '+%T')
    echo "$now $*" | tee -a "$WLOG"
}

trap 'if [ -n "$APP_PID" ]; then kill -INT "$APP_PID" 2>/dev/null; fi; log "watchdog stopped by signal"; exit 0' INT TERM

while true; do
    log "start $APP"
    start=$(date +%s)

    "$APP" >> "$LOG" 2>&1 &
    APP_PID=$!
    wait "$APP_PID"
    rc=$?
    APP_PID=""

    run=$(( $(date +%s) - start ))
    log "exited rc=$rc after ${run}s"

    # 0=正常退出，130=Ctrl+C
    if [ "$rc" -eq 0 ] || [ "$rc" -eq 130 ]; then
        log "normal exit, watchdog stop"
        break
    fi

    # 跑够 30 秒再挂，不累计失败次数
    if [ "$run" -ge 30 ]; then
        fails=0
    fi

    fails=$((fails + 1))
    log "failure count=$fails/$REBOOT_AFTER"

    if [ "$fails" -ge "$REBOOT_AFTER" ]; then
        if [ "$ALLOW_REBOOT" = "1" ]; then
            log "threshold reached, rebooting"
            sync
            sleep 1
            reboot
        else
            log "threshold reached; set ALLOW_REBOOT=1 to reboot"
            fails=0
        fi
    fi

    sleep 2
done
