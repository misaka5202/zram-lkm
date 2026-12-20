#!/system/bin/sh
# action.sh - KernelSU module page "Action" button
#
# Answers two questions at a glance: are the algorithms loaded, and are they visible in the list?
#
# User-facing strings come from i18n.sh; the language is picked from system properties, English by default.

MODDIR=${0%/*}
[ "$MODDIR" = "$0" ] && MODDIR=.
LOG="$MODDIR/zram_lkm.log"

ZR_I18N="$MODDIR/i18n.sh"
[ -f "$ZR_I18N" ] || ZR_I18N=/data/adb/modules/zram_lkm/i18n.sh
if [ -f "$ZR_I18N" ]; then
    . "$ZR_I18N"
else
    M_TITLE="ZRAM LKM"
    M_A_LOADED="=== Loaded algorithm modules ==="
    M_A_NONE="none loaded"
    M_A_CRYPTO="=== compression algorithms registered in crypto ==="
    M_A_COMP="=== zram0 comp_algorithm ==="
    M_A_HOOK="=== zram_list hook status (dmesg) ==="
    M_A_NO_ZRAM0="  (no zram0)"
    M_A_HINTS="=== Notes ==="
    M_A_HINT_SWITCH="  switching the algorithm rebuilds the zram contents (on Android zram0"
    M_A_HINT_SWITCH2="  is usually swap):"
    M_A_HINT_ZRAMLIST="  zram_list only prettifies the list display; it does not affect usability."
    M_A_LOG="=== Log (last 20 lines) ==="
    M_A_NO_LOG="(no log)"
fi

echo "=== $M_TITLE ==="
echo "$M_KERNEL$(uname -r)"
echo "$M_MODULE_VER$(grep -m1 '^version=' "$MODDIR/module.prop" 2>/dev/null | cut -d= -f2)"
echo

echo "$M_A_LOADED"
if lsmod | grep -qE '^(lz4k|lz4kd|lz4hc|842|zram_list) '; then
    lsmod | grep -E '^(lz4k|lz4kd|lz4k_oplus|lz4hc|842|zstdn|zstdp|zram_list) '
else
    echo "$M_A_NONE"
fi
echo

echo "$M_A_CRYPTO"
awk '/^name/ {n=$3} /^type/ {if ($3=="compression" || $3=="scomp") print "  " n}' /proc/crypto 2>/dev/null | sort -u
echo

echo "$M_A_COMP"
cat /sys/block/zram0/comp_algorithm 2>/dev/null || echo "$M_A_NO_ZRAM0"
echo

# zram_list's verdict only appears in dmesg (symbol not resolved / no near page found /
# first instruction not relocatable). This line answers "why didn't the list change";
# if dmesg is unreadable, the whole section is skipped.
_dm=$(dmesg 2>/dev/null | grep -i 'zram_list' | tail -n 3)
if [ -n "$_dm" ]; then
    echo "$M_A_HOOK"
    echo "$_dm" | sed 's/^/  /'
    echo
fi

echo "$M_A_HINTS"
echo "$M_A_HINT_SWITCH"
[ -n "$M_A_HINT_SWITCH2" ] && echo "$M_A_HINT_SWITCH2"
echo "    echo lz4k_oplus > /sys/block/zram0/comp_algorithm"
echo "$M_A_HINT_ZRAMLIST"
echo

echo "$M_SEC_EXPORT"
# At build time each .ko's undefined symbols are exported to ko/symcheck-<kmi>.txt.
# Here that list is checked against the __ksymtab_ entries in /proc/kallsyms -- reporting
# exactly what this kernel lacks, without relying on dmesg (unreadable on some vendor
# kernels, where the user only sees a vague "unknown symbol").
_krel=$(uname -r)
_kandroid=$(echo "$_krel" | grep -oE 'android[0-9]+' | head -1)
_kmajor=$(echo "$_krel" | grep -oE '^[0-9]+[.][0-9]+' | head -1)
_kmi=""
[ -n "$_kandroid" ] && [ -n "$_kmajor" ] && _kmi="${_kandroid}-${_kmajor}"
# Fallback: post-fs-data.sh already wrote the derived result to the log at boot
if [ -z "$_kmi" ] && [ -f "$LOG" ]; then
    _kmi=$(grep -a 'kmi:' "$LOG" 2>/dev/null | tail -1 | sed 's/.*kmi:[[:space:]]*//' | tr -d ' \r')
    case "$_kmi" in android*) ;; *) _kmi="" ;; esac
fi
_sf="$MODDIR/ko/symcheck-${_kmi}.txt"
if [ -z "$_kmi" ]; then
    echo "  [--]   $M_EXPORT_NONE"
elif [ ! -f "$_sf" ]; then
    echo "  [--]   $(printf "$M_EXPORT_NOFILE" "$_kmi")"
else
    # Read /proc/kallsyms once: extract the exported symbol names (what follows
    # __ksymtab_), then compare in a single awk pass. Grepping per symbol would hang
    # on a 200k+ line kallsyms.
    _have=$(mktemp)
    grep -a '__ksymtab_' /proc/kallsyms 2>/dev/null \
        | sed 's/.*__ksymtab_//' | sort -u > "$_have"

    # List format: one symbol per line; "# <module>" is a group marker and is not compared.
    # Counting and printing must use the same condition, or you get "0 missing" next to
    # several listed entries.
    _miss=$(awk '
        FNR == NR { have[$1] = 1; next }
        /^#/ { next }
        NF >= 1 && !($1 in have) { n++ }
        END { print n + 0 }
    ' "$_have" "$_sf" 2>/dev/null)
    _miss=${_miss:-0}

    if [ "$_miss" -eq 0 ]; then
        echo "  [OK]   $M_EXPORT_ALL_OK"
    else
        awk -v fmt="$M_EXPORT_MISS_ONE" '
            FNR == NR { have[$1] = 1; next }
            /^#/ { next }
            NF >= 1 && !($1 in have) { printf "  [SYM]  "; printf fmt "\n", $1, $1 }
        ' "$_have" "$_sf" 2>/dev/null
        echo "         $(printf "$M_EXPORT_MISS_HEAD" "$_miss")"
        echo "         $M_EXPORT_MISS_TAIL"
    fi
    rm -f "$_have"
fi
echo

echo "$M_A_LOG"
tail -20 "$LOG" 2>/dev/null || echo "$M_A_NO_LOG"