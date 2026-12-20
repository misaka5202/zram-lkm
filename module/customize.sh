# customize.sh - installer (KernelSU runs this after unzipping the zip)
#
# The module ships no system/ overlay: the .ko files live in the module's own ko/
# directory and the boot scripts insmod them directly. KernelSU only mounts system/
# when an extra metamodule (e.g. meta-overlayfs) is installed, so putting .ko files
# there would silently add a prerequisite for the user.
#
# set_perm/set_perm_recursive are not used either -- those are Magisk installer-era
# helpers; plain chmod behaves the same across managers.
#
# User-facing strings come from i18n.sh; the language is picked from system properties, English by default.

SKIPUNZIP=0

# The message catalog sits next to this script; if it is unavailable, fall back to the
# hardcoded English values below.
ZR_I18N="${0%/*}/i18n.sh"
[ -f "$ZR_I18N" ] || ZR_I18N="/data/adb/modules/zram_lkm/i18n.sh"
if [ -f "$ZR_I18N" ]; then
    . "$ZR_I18N"
else
    M_TITLE="ZRAM LKM"
    M_TAGLINE="ZRAM compression algorithm extension"
    M_ARCH_UNSUPPORTED="This module is arm64-only. Current architecture: "
    M_INSTALL_ABORTED="Installation aborted"
    M_KERNEL="Kernel  : "
    M_MAINLINE_UNSUPPORTED="Mainline not in the supported list: "
    M_MAINLINE_UNKNOWN="unknown"
    M_ALGOS="Algorithms: lz4k / lz4kd / lz4k_oplus / lz4hc / 842"
    M_EXTRA="Extra     : zram_list (makes the module algorithms show in comp_algorithm)"
    M_LOAD_ONLY="Loads the modules only, does not switch algorithms"
    M_SWITCH_RISK="  switching rebuilds the zram contents; doing that at boot risks data loss"
    M_MANUAL_SWITCH="Manual switch:"
    M_LOG_PATH="Log: /data/adb/modules/zram_lkm/zram_lkm.log"
    M_REBOOT_HINT="Reboot after installation"
fi

ui_print " "
ui_print "*********************************"
ui_print "  $M_TITLE"
ui_print "  $M_TAGLINE"
ui_print "*********************************"
ui_print " "

case "$(uname -m)" in
    aarch64|arm64) ;;
    *)
        ui_print "! ${M_ARCH_UNSUPPORTED}$(uname -m)"
        abort "  $M_INSTALL_ABORTED"
        ;;
esac

KREL=$(uname -r)
ui_print "- ${M_KERNEL}$KREL"

major=$(echo "$KREL" | grep -oE '^[0-9]+[.][0-9]+')
case "$major" in
    5.10) ui_print "- $M_MAINLINE_510" ;;
    5.15) ui_print "- $M_MAINLINE_515" ;;
    6.1)  ui_print "- $M_MAINLINE_61" ;;
    6.6)  ui_print "- $M_MAINLINE_66" ;;
    6.12) ui_print "- $M_MAINLINE_612" ;;
    6.18) ui_print "- $M_MAINLINE_618" ;;
    *)    ui_print "! ${M_MAINLINE_UNSUPPORTED}${major:-$M_MAINLINE_UNKNOWN}" ;;
esac

# ---- keep only this device's KMI (install-time pruning, like nomount) ----
#
# The zip carries every KMI, but nothing on the device ever needs the other
# six builds. Drop them here so the installed module under
# /data/adb/modules/zram_lkm contains one set of .ko files, not 35.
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
if [ -n "$KMI" ] && [ -n "$MODPATH" ] && [ -d "$MODPATH/ko" ]; then
    ui_print "- KMI: $KMI"
    for f in "$MODPATH"/ko/*; do
        [ -f "$f" ] || continue
        case "$(basename "$f")" in
            *-"$KMI".ko|symcheck-"$KMI".txt) ;;
            *) rm -f "$f" ;;
        esac
    done
else
    ui_print "- KMI not detected; keeping every build"
fi

ui_print "- $M_ALGOS"
ui_print "- $M_EXTRA"
ui_print " "
ui_print "- $M_LOAD_ONLY"
ui_print "$M_SWITCH_RISK"
ui_print "- $M_MANUAL_SWITCH"
ui_print "    echo lz4k_oplus > /sys/block/zram0/comp_algorithm"
ui_print "- $M_LOG_PATH"
ui_print " "
ui_print "$M_REBOOT_HINT"
ui_print " "