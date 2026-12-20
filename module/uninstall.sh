#!/system/bin/sh
# uninstall.sh - cleanup on uninstall
#
# No rmmod: a registered crypto algorithm may still be held by zram or another user,
# and force-unloading it is a use-after-free. After a reboot it simply won't load.
#
# Removing the .ko is not the same as the algorithm disappearing: implementations
# already registered with crypto stay until the next reboot. Without saying so, users
# would think the uninstall didn't work.

MODDIR=${0%/*}
ZR_I18N="$MODDIR/i18n.sh"
[ -f "$ZR_I18N" ] || ZR_I18N=/data/adb/modules/zram_lkm/i18n.sh
[ -f "$ZR_I18N" ] && . "$ZR_I18N"

: "${M_U_NOTE:=Module removed. Rebooting is cleaner: the algorithms stay registered}"
: "${M_U_NOTE2:=until the next reboot even after the .ko files are gone.}"
: "${M_U_NO_REBOOT:=(no reboot performed)}"

rm -f "$MODDIR/zram_lkm.log" "$MODDIR/zram_lkm.log.old"
# Older versions logged to /data/local/tmp (a symlink attack surface, now deprecated);
# clean it up on uninstall too
rm -f /data/local/tmp/zram_lkm.log

echo "$M_U_NOTE"
echo "$M_U_NOTE2"
echo "$M_U_NO_REBOOT"