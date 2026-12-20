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