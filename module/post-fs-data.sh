#!/system/bin/sh
# post-fs-data.sh - load the compression algorithm modules early at boot
#
# Why post-fs-data instead of service.sh:
#   KernelSU's docs mark post-fs-data as "blocking, avoid if you can", but this load
#   must complete before Android configures zram0 -- the algorithms have to be
#   registered by the time zram picks a compressor. late_start would be too late.
#   The script only does insmod, which takes milliseconds, nowhere near the 10 s limit.
#
# Module path is derived the canonical way: MODDIR=${0%/*}, no hardcoded /data/adb/modules/zram_lkm.
#
# **Loading modules** and **enabling an algorithm** are two separate things; this script
# only does the former.
#   Writing /sys/block/zram0/comp_algorithm resets the zram device (its contents are
#   lost), and Android normally uses zram0 as swap. Switching at boot would discard the
#   pages in swap, a real risk under memory pressure. So the default is load-only; the
#   user decides when to switch.
#
#   To switch automatically at boot, drop zram_lkm.conf into the module directory:
#       ALGO=lz4k_oplus
#       AUTO_SWITCH=1

MODDIR=${0%/*}
# The log lives in the module directory, not /data/local/tmp: the latter is world-writable,
# so an unprivileged user could plant a symlink pointing elsewhere and this script running
# as root at boot would truncate the link target via `: > "$LOG"` -- arbitrary file overwrite.
# /data/adb is root-only, so that attack surface disappears.
LOG="$MODDIR/zram_lkm.log"
CONF="$MODDIR/zram_lkm.conf"

# The previous log location was /data/local/tmp, and old issue templates still mention it.
# At boot move it to a same-directory .old backup for one cycle and clean up the old path,
# never following the link. The old path is user-writable and may be a symlink pointing
# elsewhere: delete the link, don't move it, and never read or write through it.
if [ -L /data/local/tmp/zram_lkm.log ]; then
    rm -f /data/local/tmp/zram_lkm.log
elif [ -f /data/local/tmp/zram_lkm.log ]; then
    mv -f /data/local/tmp/zram_lkm.log "$MODDIR/zram_lkm.log.old" 2>/dev/null
fi

# Message catalog. The property service is already up during post-fs-data, so getprop
# works; when it is unavailable, i18n.sh falls back to English on its own.
ZR_I18N="$MODDIR/i18n.sh"
[ -f "$ZR_I18N" ] && . "$ZR_I18N"
: "${M_MAINLINE_UNKNOWN:=unknown}"
: "${M_P_KMI_UNKNOWN:=[SKIP] cannot identify KMI, refusing to guess}"
: "${M_P_SKIP_LOADED:=[SKIP] %s (already loaded)}"
: "${M_P_AUTOSWITCH:=--- switching algorithm to %s ---}"
: "${M_P_UNKNOWN_ALGO:=[SKIP] zram0 does not know %s}"
: "${M_P_SWITCHED:=[OK]   switched to %s}"
: "${M_P_SWITCH_FAIL:=[FAIL] switching to %s failed}"

# Join a "%s template" with its value. On Android printf is an external command, measured
# at ~40 ms per call; seven log lines would be 300 ms, more than the half insmod it saves,
# so use pure parameter expansion here.
_fmt() {
    case "$1" in
        *%s*) echo "${1%%%s*}$2${1#*%s}" ;;
        *)    echo "$1" ;;
    esac
}

# Archive the previous log before starting a new one. A panic reboot can interrupt the
# script mid-run, and a plain `: >` would wipe the only evidence; with mv first, even a
# user who does nothing but reboot into a working system still has the previous cycle
# -- handing it over together with the new log gives the complete cause-and-effect chain.
if [ -s "$LOG" ]; then
    mv -f "$LOG" "$LOG.old" 2>/dev/null
fi
: > "$LOG"
echo "=== zram_lkm $(date) ===" >> "$LOG"
echo "kernel: $(uname -r)" >> "$LOG"

# ---- previous boot ended in a panic reboot ----
#
# That stack can never be in this log: the script was interrupted inside insmod, and
# dmesg is cleared on reboot. The kernel keeps the console in pstore (ramoops), which
# survives into this boot, so pull it out here. Save the whole thing as last-pstore.log
# for the user to upload, and keep only the relevant dozen or so lines in this log --
# so a 512 KB ramoops doesn't drown a few KB of boot log and hide the point.
ps_src=""
if [ -d /sys/fs/pstore ]; then
    # Some ROMs don't mount pstore from init, so mount it once here; if it is already
    # mounted, mount fails and the error is ignored.
    ls /sys/fs/pstore 2>/dev/null | grep -q . ||
        mount -t pstore pstore /sys/fs/pstore 2>/dev/null
    for f in /sys/fs/pstore/console-ramoops* /sys/fs/pstore/dmesg-ramoops*; do
        [ -s "$f" ] || continue
        cp -f "$f" "$MODDIR/last-pstore.log" 2>/dev/null
        ps_src="$f"
        break
    done
fi
# On older kernels without pstore, the pre-panic console is kept in /proc/last_kmsg.
if [ -z "$ps_src" ] && [ -s /proc/last_kmsg ]; then
    cp -f /proc/last_kmsg "$MODDIR/last-pstore.log" 2>/dev/null
    ps_src="/proc/last_kmsg"
fi
if [ -n "$ps_src" ]; then
    echo "--- previous boot ($ps_src) ---" >> "$LOG"
    grep -iE 'zram_list|zl_|zcomp|panic|Oops|BUG:|Call trace|Unable to handle'         "$ps_src" 2>/dev/null | tail -n 20 | sed 's/^/  /' >> "$LOG"
fi

# Every insmod may panic-reboot, and the lines above only sit in the page cache -- a
# panic does not flush it to disk. Sync once before insmod so the log keeps the lead-up
# even after a crash.
sync

# ---- pick the .ko by KMI ----
#
# The combined package has .ko files for every KMI under ko/ (5 algorithms x 7 KMIs = 35).
# Without filtering it would try modules built for other kernel versions; insmod just
# fails, but the log drowns in "unknown symbol" lines and the real problem becomes
# invisible.
#
# KMI detection matches service.sh: kernel major version first, and only for 5.10/5.15,
# which span two generations, are system properties consulted.
detect_kmi() {
    local krel major android pick rel
    krel=$(uname -r)
    major=$(echo "$krel" | grep -oE '^[0-9]+[.][0-9]+')
    android=$(echo "$krel" | grep -oE 'android[0-9]+' | head -1)

    if [ -z "$android" ]; then
        case "$major" in
            5.10) android="android12 android13" ;;
            5.15) android="android13 android14" ;;
            6.1)  android="android14" ;;
            6.6)  android="android15" ;;
            6.12) android="android16" ;;
            6.18) android="android17" ;;
            *)    android="" ;;
        esac
        if [ "$(echo $android | wc -w)" -gt 1 ]; then
            rel=$(getprop ro.build.version.release 2>/dev/null | grep -oE '^[0-9]+')
            [ -z "$rel" ] && rel=$(getprop ro.build.version.sdk 2>/dev/null)
            case "$rel" in
                31|32|12) pick=android12 ;; 33|13) pick=android13 ;;
                34|14) pick=android14 ;; 35|15) pick=android15 ;;
                36|16) pick=android16 ;; 37|17) pick=android17 ;;
                *) pick="" ;;
            esac
            for c in $android; do [ "$c" = "$pick" ] && { android="$pick"; break; }; done
        fi
        android=$(echo "$android" | cut -d" " -f1)
    fi
    [ -n "$android" ] && [ -n "$major" ] && echo "$android-$major"
}

KMI=$(detect_kmi)
echo "kmi: ${KMI:-$M_MAINLINE_UNKNOWN}" >> "$LOG"
if [ -z "$KMI" ]; then
    echo "$M_P_KMI_UNKNOWN" >> "$LOG"
fi

# ---- algorithms the kernel already has don't need modules ----
#
# Loading modules has two fixed costs, both paid in the blocking post-fs-data phase:
#   * insmod time      ~170 ms total for the seven modules, measured
#   * resident memory  ~150 KB coresize total, ~400 KB less MemFree, measured
#
# Some kernels build these algorithms in. The module then just sits there -- the
# algorithm name is already taken, nothing new appears, and both costs are wasted.
# 842 is the extreme case: vendors register their built-in copy with cra_priority=100,
# so the module's 0 can never be selected (measured: with the device using 842, the
# module refcount was still 0).
#
# So check /proc/crypto for the name first and skip insmod when it is already there.
# zram_list is decided separately: it is only worth loading when there is actually
# something to display.
#
# Neither file is cheap to read: /proc/crypto measured 70 ms per read and
# comp_algorithm 63 ms, because the kernel enumerates every algorithm each time. So
# read each once, cache it in a variable, then match against the cache -- otherwise
# just checking seven algorithms costs 500+ ms, more than the insmod it saves.
# The criterion is directly "can zram use this algorithm right now": if it appears in
# comp_algorithm the kernel already provides it, and loading the module is redundant.
#
# I first checked /proc/crypto (the more "authoritative" source), but that needs one
# more file: 70 ms for /proc/crypto plus 63 ms for comp_algorithm is 130 ms, a net loss
# on kernels that lack the algorithms. comp_algorithm alone answers both "is it there"
# and "is it usable", and can be logged while we're at it.
#
# If it can't be read (e.g. zram0 not created yet), treat everything as absent and
# degrade to the old behavior: load all.
ZR_COMP_FILE="${ZR_COMP_FILE:-/sys/block/zram0/comp_algorithm}"

_ZR_COMP_RAW=""
_ZR_COMP_SET=""
_ZR_COMP_LOADED=0

_comp_load() {
    [ "$_ZR_COMP_LOADED" = 1 ] && return 0
    _ZR_COMP_RAW=$(cat "$ZR_COMP_FILE" 2>/dev/null)
    # The currently selected one is written as [zstd]; strip the brackets before comparing
    _ZR_COMP_SET=" $(echo "$_ZR_COMP_RAW" | tr ' []' '   ') "
    _ZR_COMP_LOADED=1
}

comp_listed() {
    _comp_load
    case "$_ZR_COMP_SET" in *" $1 "*) return 0 ;; esac
    return 1
}

module_algos() {
    case "$1" in
        zstdn)     echo "zstdn zstdn_o" ;;
        zram_list) echo "" ;;
        *)         echo "$1" ;;
    esac
}

# 0 = should load (some algorithm is not provided by the kernel); 1 = no need to load
module_needed() {
    local a
    for a in $(module_algos "$1"); do
        comp_listed "$a" || return 0
    done
    return 1
}

# Names zram_list can print, kept in sync with zl_candidates in
# extra/zram_list/zram_list_main.c. Only used here to decide whether the list is
# missing anything; availability is still checked by the module itself via crypto.
LIST_CANDIDATES="lz4k lz4kd lz4k_oplus lz4hc 842 zstdp zstdn zstdn_o"

# Candidate algorithms the kernel has but comp_algorithm doesn't list.
#
# LOADED_ANY alone is not enough: vendor kernels often ship lz4k / zstdn without
# listing them in backends[]. On such machines no module needs loading, yet the list
# is still wrong (users flash and see "nothing changed"). Count scomp too -- 6.6+
# registers compression algorithms through scompress, with type "scomp".
hidden_algo() {
    _comp_load
    local n
    for n in $(awk '/^name/ {a = $3}
                    /^type/ {if ($3 == "compression" || $3 == "scomp") print a}' \
                   /proc/crypto 2>/dev/null); do
        case " $LIST_CANDIDATES " in
            *" $n "*) ;;
            *) continue ;;
        esac
        comp_listed "$n" || return 0
    done
    return 1
}

# Whether the list needs fixing: an algorithm module was loaded, or the kernel itself
# has unlisted candidate algorithms.
need_list() {
    [ "$LOADED_ANY" = "1" ] && return 0
    hidden_algo
}

_MODULES=$(cat /proc/modules 2>/dev/null)

mod_loaded() {
    case "$_MODULES" in *"$1 "*) return 0 ;; esac
    return 1
}

LOADED_ANY=0
LIST_KO=""
LIST_NAME=""

for ko in "$MODDIR"/ko/*.ko; do
    [ -f "$ko" ] || continue
    name=$(basename "$ko")
    # when KMI is known, load only the matching set
    case "$name" in
        *-"$KMI".ko) ;;
        *)
            [ -n "$KMI" ] && continue
            ;;
    esac
    # skip already-loaded modules instead of recording a failure -- common when the
    # script is re-run or invoked by hand
    modname=${name%-android*}
    if mod_loaded "$modname"; then
        _fmt "$M_P_SKIP_LOADED" "$name" >> "$LOG"
        continue
    fi

    # zram_list must come last: whether it is needed depends on what actually loaded
    # before. By filename it sorts before zstdn ('r' < 's'), so deciding in place would
    # miss the latter.
    if [ "$modname" = "zram_list" ]; then
        LIST_KO="$ko"; LIST_NAME="$name"
        continue
    fi

    if ! module_needed "$modname"; then
        _fmt "$M_P_SKIP_BUILTIN" "$name" >> "$LOG"
        continue
    fi

    if out=$(insmod "$ko" 2>&1); then
        echo "[OK]   $name" >> "$LOG"
        LOADED_ANY=1
    else
        echo "[FAIL] $name: $out" >> "$LOG"
    fi
done

# ---- zram_list is decided last ----
if [ -n "$LIST_KO" ]; then
    if mod_loaded zram_list; then
        _fmt "$M_P_SKIP_LOADED" "$LIST_NAME" >> "$LOG"
    elif need_list; then
        # zram_list is the only step that modifies kernel code pages
        # (aarch64_insn_patch_text_nosync), and the only one that can really take the
        # machine down. Flush the earlier records to disk first.
        sync
        if out=$(insmod "$LIST_KO" 2>&1); then
            echo "[OK]   $LIST_NAME" >> "$LOG"
        else
            echo "[FAIL] $LIST_NAME: $out" >> "$LOG"
        fi
    else
        _fmt "$M_P_SKIP_LIST" "$LIST_NAME" >> "$LOG"
    fi
fi

echo "--- loaded ---" >> "$LOG"
# The pattern must spell out 842 and lz4hc: 'lz4k' does not match 'lz4hc', and omitting
# them makes the log look like "no module loaded" when the grep was simply too narrow.
lsmod 2>/dev/null | grep -E '^(842|lz4hc|lz4k|lz4kd|lz4k_oplus|zstdn|zstdp|zram_list) ' >> "$LOG"

echo "--- zram0 comp_algorithm ---" >> "$LOG"
_comp_load; echo "$_ZR_COMP_RAW" >> "$LOG"

# zram_list's verdict only appears in dmesg (symbol not resolved / no near page found /
# first instruction not relocatable). Without capturing it here, a "it loaded but the
# list didn't change" report leaves us with a single [OK] line and nothing to go on.
echo "--- zram_list (dmesg) ---" >> "$LOG"
dmesg 2>/dev/null | grep -i 'zram_list' | tail -n 6 | sed 's/^/  /' >> "$LOG"

# What remains below is only the optional auto-switch (writing zram0 sysfs). Flush the
# hook verdict first so it isn't lost if the switch step hangs.
sync

# ---- optional: auto-switch the algorithm ----
ALGO=""
AUTO_SWITCH="0"
if [ -f "$CONF" ]; then
    # shellcheck disable=SC1090
    . "$CONF"
fi

if [ "$AUTO_SWITCH" = "1" ] && [ -n "$ALGO" ]; then
    _fmt "$M_P_AUTOSWITCH" "$ALGO" >> "$LOG"
    if ! comp_listed "$ALGO"; then
        _fmt "$M_P_UNKNOWN_ALGO" "$ALGO" >> "$LOG"
    else
        # record the current swap state and size, restore after switching
        SWAPSIZE=$(cat /sys/block/zram0/disksize 2>/dev/null)
        WAS_SWAP=0
        grep -q '^/dev/block/zram0' /proc/swaps 2>/dev/null && WAS_SWAP=1

        [ "$WAS_SWAP" = "1" ] && swapoff /dev/block/zram0 2>/dev/null
        if echo "$ALGO" > /sys/block/zram0/comp_algorithm 2>>"$LOG"; then
            _fmt "$M_P_SWITCHED" "$ALGO" >> "$LOG"
            [ -n "$SWAPSIZE" ] && echo "$SWAPSIZE" > /sys/block/zram0/disksize 2>/dev/null
            [ "$WAS_SWAP" = "1" ] && { mkswap /dev/block/zram0 >/dev/null 2>&1; swapon /dev/block/zram0 2>/dev/null; }
        else
            _fmt "$M_P_SWITCH_FAIL" "$ALGO" >> "$LOG"
        fi
    fi
fi

# Timestamped end marker. Without it you can't tell "slow" from "crashed" on a boot
# hang: a done line means slow, no done line after a reboot means it crashed midway.
echo "=== done $(date '+%F %T') ===" >> "$LOG"