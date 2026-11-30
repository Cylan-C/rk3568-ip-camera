#!/bin/bash
# ==========================================================
# resource_monitor.sh —— 采集 CPU/RSS/fd/温度/频率 基线
#
# 输出：
#   <base>_proc.csv     进程级：CPU%、RSS、fd、线程数、温度、频率、切换
#   <base>_threads.csv  线程级：每个 TID 的 CPU%
#   <base>_meta.txt     本次采样的环境信息
#
# 用法：
#   ./resource_monitor.sh -p $(pidof rk_cam_rtsp) -i 5 -d 300 \
#       -l 720p30_1client -o data/res_720p
#
# 参数：
#   -p PID     进程号；不填则自动找 rk_cam_rtsp（兼容旧的 v4l2_demo）
#   -i N       采样间隔秒，默认 5
#   -d N       总时长秒，默认 300；0 表示一直采到 Ctrl+C
#   -l LABEL   场景标签，写进 CSV，默认 default
#   -o BASE    输出文件前缀，默认 resource_monitor
#   -T         不采集线程级数据
#   -h         帮助
# ==========================================================

set -u

PID=""
INTERVAL=5
DURATION=300
LABEL="default"
BASE="resource_monitor"
WANT_THREADS=1
STOP=0

usage() {
    sed -n '2,25p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
    case "$1" in
        -p) PID="$2"; shift 2 ;;
        -i) INTERVAL="$2"; shift 2 ;;
        -d) DURATION="$2"; shift 2 ;;
        -l) LABEL="$2"; shift 2 ;;
        -o) BASE="$2"; shift 2 ;;
        -T) WANT_THREADS=0; shift ;;
        -h|--help) usage; exit 0 ;;
        *) echo "unknown option: $1" >&2; usage; exit 1 ;;
    esac
done

if [ -z "$PID" ]; then
    PID=$(pidof rk_cam_rtsp 2>/dev/null | awk '{print $1}')
fi
if [ -z "$PID" ]; then
    PID=$(pidof v4l2_demo 2>/dev/null | awk '{print $1}')
fi
if [ -z "$PID" ] || [ ! -d "/proc/$PID" ]; then
    echo "error: process not found (try -p PID)" >&2
    exit 1
fi
if ! [ "$INTERVAL" -ge 1 ] 2>/dev/null; then
    echo "error: -i must be >= 1" >&2
    exit 1
fi

HZ=$(getconf CLK_TCK 2>/dev/null || echo 100)
PROC_CSV="${BASE}_proc.csv"
THREAD_CSV="${BASE}_threads.csv"
META_TXT="${BASE}_meta.txt"

now_ms() {
    date +%s%3N 2>/dev/null || echo $(( $(date +%s) * 1000 ))
}

# /proc/<pid>/stat 里 comm 可能带空格，先按最后一个 ')' 截断
ticks_of() {
    awk '{ s=$0; sub(/^[^)]*\) /, "", s); split(s, a, " "); print a[12] + a[13] }' "$1" 2>/dev/null || echo 0
}

field_of() {
    awk -v k="$1" '$1 == k":" { print $2; exit }' "/proc/$PID/status" 2>/dev/null
}

fd_count() {
    ls "/proc/$PID/fd" 2>/dev/null | wc -l
}

pss_of() {
    awk '/^Pss:/ { print $2; exit }' "/proc/$PID/smaps_rollup" 2>/dev/null
}

read_temp() {
    local max=-100000 f v
    for f in /sys/class/thermal/thermal_zone*/temp; do
        [ -r "$f" ] || continue
        v=$(cat "$f" 2>/dev/null) || continue
        case "$v" in ''|*[!0-9-]*) continue ;; esac
        [ "$v" -gt "$max" ] && max="$v"
    done
    if [ "$max" -eq -100000 ]; then
        echo ""
    else
        awk -v m="$max" 'BEGIN { printf "%.1f", m / 1000 }'
    fi
}

read_freq() {
    local max=0 f v
    for f in /sys/devices/system/cpu/cpu*/cpufreq/scaling_cur_freq; do
        [ -r "$f" ] || continue
        v=$(cat "$f" 2>/dev/null) || continue
        case "$v" in ''|*[!0-9]*) continue ;; esac
        [ "$v" -gt "$max" ] && max="$v"
    done
    if [ "$max" -eq 0 ]; then
        echo ""
    else
        awk -v k="$max" 'BEGIN { printf "%.0f", k / 1000 }'
    fi
}

cpu_pct() {
    # $1 = delta ticks, $2 = delta ms
    awk -v d="$1" -v ms="$2" -v hz="$HZ" \
        'BEGIN { if (ms <= 0) { print "0.00"; exit } printf "%.2f", d / (ms / 1000.0 * hz) * 100 }'
}

trap 'STOP=1' INT TERM

PROC_NAME=$(cat "/proc/$PID/comm" 2>/dev/null || echo "?")
CMDLINE=$(tr '\0' ' ' < "/proc/$PID/cmdline" 2>/dev/null || true)

{
    echo "pid=$PID"
    echo "name=$PROC_NAME"
    echo "cmdline=$CMDLINE"
    echo "interval_s=$INTERVAL"
    echo "duration_s=$DURATION"
    echo "label=$LABEL"
    echo "clk_tck=$HZ"
    echo "start=$(date '+%T' 2>/dev/null || date)"
} > "$META_TXT"

echo "ts_ms,wall_ms,label,cpu_pct,rss_kb,vmhwm_kb,threads,fd,temp_c,freq_mhz,vol_ctx,nonvol_ctx,pss_kb" > "$PROC_CSV"
if [ "$WANT_THREADS" -eq 1 ]; then
    echo "ts_ms,wall_ms,label,tid,comm,cpu_pct" > "$THREAD_CSV"
fi

t0=$(now_ms)
prev_ms=$t0
prev_proc=$(ticks_of "/proc/$PID/stat")

declare -A prev_thr=()
if [ "$WANT_THREADS" -eq 1 ]; then
    for t in /proc/"$PID"/task/*; do
        [ -d "$t" ] || continue
        tid=${t##*/}
        prev_thr["$tid"]=$(ticks_of "$t/stat")
    done
fi

echo "monitor: pid=$PID name=$PROC_NAME interval=${INTERVAL}s duration=${DURATION}s label=$LABEL"
if [ "$WANT_THREADS" -eq 1 ]; then
    echo "monitor: output $PROC_CSV, $THREAD_CSV"
else
    echo "monitor: output $PROC_CSV"
fi

samples=0

while [ "$STOP" -eq 0 ]; do
    sleep "$INTERVAL" &
    wait $! 2>/dev/null
    [ "$STOP" -ne 0 ] && break

    if [ ! -d "/proc/$PID" ]; then
        echo "monitor: process $PID exited" >&2
        break
    fi

    now=$(now_ms)
    dt=$((now - prev_ms))
    [ "$dt" -le 0 ] && dt=1

    cur_proc=$(ticks_of "/proc/$PID/stat")
    dproc=$((cur_proc - prev_proc))
    p_cpu=$(cpu_pct "$dproc" "$dt")

    rss=$(field_of VmRSS);      [ -z "$rss" ] && rss=0
    hwm=$(field_of VmHWM);      [ -z "$hwm" ] && hwm=0
    thr=$(field_of Threads);    [ -z "$thr" ] && thr=0
    vol=$(field_of voluntary_ctxt_switches);      [ -z "$vol" ] && vol=0
    nonvol=$(field_of nonvoluntary_ctxt_switches); [ -z "$nonvol" ] && nonvol=0
    fd=$(fd_count)
    pss=$(pss_of); [ -z "$pss" ] && pss=0
    temp=$(read_temp)
    freq=$(read_freq)

    echo "$((now - t0)),$now,$LABEL,$p_cpu,$rss,$hwm,$thr,$fd,$temp,$freq,$vol,$nonvol,$pss" >> "$PROC_CSV"

    if [ "$WANT_THREADS" -eq 1 ]; then
        for t in /proc/"$PID"/task/*; do
            [ -d "$t" ] || continue
            tid=${t##*/}
            cur_thr=$(ticks_of "$t/stat")
            prev=${prev_thr["$tid"]:-$cur_thr}
            dthr=$((cur_thr - prev))
            t_cpu=$(cpu_pct "$dthr" "$dt")
            comm=$(cat "$t/comm" 2>/dev/null || echo "?")
            echo "$((now - t0)),$now,$LABEL,$tid,$comm,$t_cpu" >> "$THREAD_CSV"
            prev_thr["$tid"]=$cur_thr
        done
    fi

    prev_ms=$now
    prev_proc=$cur_proc
    samples=$((samples + 1))

    if [ "$DURATION" -gt 0 ] && [ "$((now - t0))" -ge "$((DURATION * 1000))" ]; then
        break
    fi
done

echo
echo "=== summary: $LABEL ==="
awk -F, '
    NR > 1 {
        n++
        cpu_sum += $4
        if ($4 > cpu_max) cpu_max = $4
        if (n == 1) rss_start = $5
        rss_end = $5
        if (n == 1) pss_start = $13
        pss_end = $13
        if ($8 > fd_max) fd_max = $8
        if ($9 != "" && $9 > temp_max) temp_max = $9
        if ($10 != "" && (freq_min == "" || $10 < freq_min)) freq_min = $10
        samples = n
    }
    END {
        if (n == 0) { print "no samples"; exit }
        printf "samples          : %d\n", samples
        printf "cpu avg / max    : %.2f%% / %.2f%%  (100%% = 1 core)\n", cpu_sum / n, cpu_max
        printf "rss start / end  : %d KB / %d KB  (delta %+d KB)\n", rss_start, rss_end, rss_end - rss_start
        if (pss_end != "") printf "pss start / end  : %d KB / %d KB  (delta %+d KB)\n", pss_start, pss_end, pss_end - pss_start
        printf "fd max           : %d\n", fd_max
        if (temp_max != "") printf "temp max         : %.1f C\n", temp_max
        if (freq_min != "") printf "freq min         : %.0f MHz\n", freq_min
    }
' "$PROC_CSV"

if [ "$WANT_THREADS" -eq 1 ] && [ -s "$THREAD_CSV" ]; then
    echo
    echo "top threads by avg cpu%:"
    awk -F, '
        NR > 1 { k = $4 "\t" $5; sum[k] += $6; cnt[k]++ }
        END { for (k in sum) printf "%s\t%.2f\n", k, sum[k] / cnt[k] }
    ' "$THREAD_CSV" | sort -t$'\t' -k3 -nr | head -6 | \
        awk -F'\t' '{ printf "  tid=%-6s %-16s %6.2f%%\n", $1, $2, $3 }'
fi

echo
echo "files: $PROC_CSV $THREAD_CSV $META_TXT"
