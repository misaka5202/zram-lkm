#!/system/bin/sh
# service.sh - take one more status snapshot in the late_start phase
#
# Loading already happened in post-fs-data.sh; this non-blocking extra record helps
# diagnose things like "insmod succeeded but the algorithm doesn't show in the list".

MODDIR=${0%/*}
# Same as post-fs-data.sh: the log lives in the module directory (root-only), not /data/local/tmp
LOG="$MODDIR/zram_lkm.log"

sleep 20
{
    echo "--- late check $(date) ---"
    echo "loaded modules:"
    lsmod 2>/dev/null | grep -E 'lz4k|lz4kd|lz4hc|842|zstdn|zstdp' || echo "  (none)"
    echo "zram0 comp_algorithm:"
    cat /sys/block/zram0/comp_algorithm 2>/dev/null || echo "  (no zram0)"
} >> "$LOG" 2>&1
