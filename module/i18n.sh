#!/system/bin/sh
# i18n.sh - message catalog for the module
#
# Sourced by customize.sh / action.sh / service.sh / post-fs-data.sh / uninstall.sh.
#
# Design constraint (important): **machine-readable parts are never translated**.
#   [OK] / [FAIL] / [SKIP] / [--]         markers
#   algorithm names, KMI tags, kernel version strings, paths     data
# Only the human-readable description after these markers is translated, so logs
# users paste stay both readable and correctly parseable by grep.
#
# Language detection order:
#   persist.sys.locale  →  ro.product.locale  →  ro.product.locale.language
# English when none is available (international users first, rather than Chinese by default).
#
# Only used on kernels in [5.10, 6.19); elsewhere the caller decides whether to source it.

_i18n_locale() {
    # A full getprop dump costs ~100 ms, while a single-property query costs ~55 ms;
    # during post-fs-data the property service is busy, so three separate queries are
    # 165 ms of pure waiting. Dump everything once and parse it here to save two thirds.
    local _dump _p _v
    _dump=$(getprop 2>/dev/null)
    for _p in persist.sys.locale ro.product.locale ro.product.locale.language; do
        _v=$(echo "$_dump" | sed -n "s/^\[$_p\]: \[\(.*\)\]\$/\1/p" | head -1)
        [ -n "$_v" ] && { echo "$_v"; return; }
    done
    echo en
}

# Allow the installer / user to force a language: ZRAM_LKM_LANG=zh
if [ -n "$ZRAM_LKM_LANG" ]; then
    _RAW=$ZRAM_LKM_LANG
else
    _RAW=$(_i18n_locale)
fi

# Look at the language part only, ignoring the region: zh-CN / zh_CN / zh-Hans-CN / zh-rTW all map to zh
case "$_RAW" in
    zh*|*Hans*|*Hant*|*CN*|*TW*|*HK*) LANG_CODE=zh ;;
    ja*|*JP*)                         LANG_CODE=ja ;;
    *)                                LANG_CODE=en ;;
esac

# ---------------------------------------------------------------------------
# Messages
#
# All variables use the M_ prefix. English is the fallback: any key missing from
# the target language falls back to English.
# ---------------------------------------------------------------------------
M_TITLE="ZRAM LKM"
M_TAGLINE="ZRAM compression algorithm extension"

# --- customize.sh ---
M_ARCH_UNSUPPORTED="This module is arm64-only. Current architecture: "
M_INSTALL_ABORTED="Installation aborted"
M_KERNEL="Kernel  : "
M_MODULE_VER="Version : "
M_MAINLINE_510="Mainline: 5.10 (Android 12 / 13)"
M_MAINLINE_515="Mainline: 5.15 (Android 13 / 14)"
M_MAINLINE_61="Mainline: 6.1 (Android 14)"
M_MAINLINE_66="Mainline: 6.6 (Android 15)"
M_MAINLINE_612="Mainline: 6.12 (Android 16)"
M_MAINLINE_618="Mainline: 6.18 (Android 17)"
M_MAINLINE_UNSUPPORTED="Mainline not in the supported list: "
M_MAINLINE_UNKNOWN="unknown"
M_ALGOS="Algorithms: lz4k / lz4kd / lz4k_oplus / lz4hc / 842"
M_EXTRA="Extra     : zram_list (makes the module algorithms show in comp_algorithm)"
M_LOAD_ONLY="Loads the modules only, does not switch algorithms"
M_SWITCH_RISK="  switching rebuilds the zram contents; doing that at boot risks data loss"
M_MANUAL_SWITCH="Manual switch:"
M_LOG_PATH="Log: /data/adb/modules/zram_lkm/zram_lkm.log"
M_REBOOT_HINT="Reboot after installation"

# --- action.sh ---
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

# --- kernel export check ---
M_SEC_EXPORT="Kernel export check"
M_EXPORT_NONE="cannot identify the running KMI, skipping"
M_EXPORT_NOFILE="no symbol list for %s (built without nm?); skipping"
M_EXPORT_ALL_OK="every symbol this package needs is exported by this kernel"
M_EXPORT_MISS_ONE="%s is NOT exported by this kernel"
M_EXPORT_MISS_HEAD="%s symbol(s) missing in total. This is a vendor export-table"
M_EXPORT_MISS_TAIL="difference, not a corrupt package -- paste this into an issue."

# --- post-fs-data.sh (log only) ---
M_P_KMI_UNKNOWN="[SKIP] cannot identify KMI, refusing to guess (would load modules built for another kernel version)"
M_P_SKIP_LOADED="[SKIP] %s (already loaded)"
M_P_AUTOSWITCH="--- switching algorithm to %s ---"
M_P_UNKNOWN_ALGO="[SKIP] zram0 does not know %s (the module probably did not load)"
M_P_SWITCHED="[OK]   switched to %s"
M_P_SWITCH_FAIL="[FAIL] switching to %s failed"
M_P_SKIP_BUILTIN="[SKIP] %s (the kernel already provides it)"
M_P_SKIP_LIST="[SKIP] %s (no module-provided algorithm to expose)"

# --- uninstall.sh ---
M_U_NOTE="Module removed. Rebooting is cleaner: the algorithms stay registered"
M_U_NOTE2="until the next reboot even after the .ko files are gone."
M_U_NO_REBOOT="(no reboot performed)"

# ---------------------------------------------------------------------------
# Language overrides
# ---------------------------------------------------------------------------
case "$LANG_CODE" in
zh)
    M_TITLE="ZRAM LKM"
    M_TAGLINE="ZRAM 压缩算法扩展"

    M_ARCH_UNSUPPORTED="本模块只支持 arm64，当前架构："
    M_INSTALL_ABORTED="安装已中止"
    M_KERNEL="内核版本: "
    M_MODULE_VER="模块版本: "
    M_MAINLINE_510="内核主线: 5.10（Android 12 / 13）"
    M_MAINLINE_515="内核主线: 5.15（Android 13 / 14）"
    M_MAINLINE_61="内核主线: 6.1（Android 14）"
    M_MAINLINE_66="内核主线: 6.6（Android 15）"
    M_MAINLINE_612="内核主线: 6.12（Android 16）"
    M_MAINLINE_618="内核主线: 6.18（Android 17）"
    M_MAINLINE_UNSUPPORTED="未在支持列表中的内核主线："
    M_MAINLINE_UNKNOWN="未知"
    M_ALGOS="算法: lz4k / lz4kd / lz4k_oplus / lz4hc / 842"
    M_EXTRA="附加: zram_list（让模块算法出现在 comp_algorithm）"
    M_LOAD_ONLY="只加载模块，不自动切换算法"
    M_SWITCH_RISK="  切换会重建 zram 内容，开机阶段做这件事有掉数据风险"
    M_MANUAL_SWITCH="手动切换:"
    M_LOG_PATH="日志: /data/adb/modules/zram_lkm/zram_lkm.log"
    M_REBOOT_HINT="安装完成后请重启设备"

    M_A_LOADED="=== 已加载的算法模块 ==="
    M_A_NONE="未加载"
    M_A_CRYPTO="=== crypto 已注册的 compression 算法 ==="
    M_A_COMP="=== zram0 的 comp_algorithm ==="
M_A_HOOK="=== zram_list 挂钩状态（dmesg）==="
    M_A_NO_ZRAM0="  (没有 zram0)"
    M_A_HINTS="=== 提示 ==="
    M_A_HINT_SWITCH="  切换算法会重建 zram 内容（Android 上 zram0 通常是 swap）："
    M_A_HINT_SWITCH2=""
    M_A_HINT_ZRAMLIST="  zram_list 只美化列表显示，不影响实际可用性。"
    M_A_LOG="=== 日志（末尾 20 行）==="
    M_A_NO_LOG="(无日志)"

    M_SEC_EXPORT="内核导出检查"
    M_EXPORT_NONE="无法识别当前 KMI，跳过"
    M_EXPORT_NOFILE="没有 %s 的符号清单（打包时缺 nm？），跳过"
    M_EXPORT_ALL_OK="本包需要的符号在这台内核上全部导出"
    M_EXPORT_MISS_ONE="%s 本内核未导出"
    M_EXPORT_MISS_HEAD="共 %s 个符号缺失。这是厂商内核导出表差异，"
    M_EXPORT_MISS_TAIL="不是包损坏 —— 报 issue 时请把这整段贴上去。"

    M_P_KMI_UNKNOWN="[SKIP] 无法识别 KMI，拒绝猜测（会加载错内核版本编的模块）"
    M_P_SKIP_LOADED="[SKIP] %s (已加载)"
    M_P_AUTOSWITCH="--- 自动切换算法到 %s ---"
    M_P_UNKNOWN_ALGO="[SKIP] zram0 不认识 %s（模块可能没加载成功）"
    M_P_SWITCHED="[OK]   已切到 %s"
    M_P_SWITCH_FAIL="[FAIL] 切换 %s 失败"
    M_P_SKIP_BUILTIN="[SKIP] %s（内核已经提供该算法，不必再装模块）"
    M_P_SKIP_LIST="[SKIP] %s（没有需要额外列出的算法）"

    M_U_NOTE="模块已移除。建议重启：.ko 文件删掉后算法仍会保持注册，"
    M_U_NOTE2="直到下次重启。"
    M_U_NO_REBOOT="(未执行重启)"
    ;;
ja)
    M_TITLE="ZRAM LKM"
    M_TAGLINE="ZRAM 圧縮アルゴリズム拡張"

    # customize.sh
    M_ARCH_UNSUPPORTED="このモジュールは arm64 専用です。現在のアーキテクチャ: "
    M_INSTALL_ABORTED="インストールを中止しました"
    M_KERNEL="カーネル: "
    M_MODULE_VER="バージョン: "
    M_MAINLINE_510="メインライン: 5.10 (Android 12 / 13)"
    M_MAINLINE_515="メインライン: 5.15 (Android 13 / 14)"
    M_MAINLINE_61="メインライン: 6.1 (Android 14)"
    M_MAINLINE_66="メインライン: 6.6 (Android 15)"
    M_MAINLINE_612="メインライン: 6.12 (Android 16)"
    M_MAINLINE_618="メインライン: 6.18 (Android 17)"
    M_MAINLINE_UNSUPPORTED="サポート対象外のメインライン: "
    M_MAINLINE_UNKNOWN="不明"
    M_ALGOS="アルゴリズム: lz4k / lz4kd / lz4k_oplus / lz4hc / 842"
    M_EXTRA="追加: zram_list（モジュールのアルゴリズムを comp_algorithm に表示させる）"
    M_LOAD_ONLY="モジュールを読み込むだけで、アルゴリズムは切り替えません"
    M_SWITCH_RISK="  切り替えると zram の内容が再構築されます。起動時にこれを行うとデータ消失の恐れがあります"
    M_MANUAL_SWITCH="手動切り替え:"
    M_LOG_PATH="ログ: /data/adb/modules/zram_lkm/zram_lkm.log"
    M_REBOOT_HINT="インストール後に再起動してください"

    # action.sh
    M_A_LOADED="=== 読み込み済みのアルゴリズムモジュール ==="
    M_A_NONE="未読み込み"
    M_A_CRYPTO="=== crypto に登録された compression アルゴリズム ==="
    M_A_COMP="=== zram0 の comp_algorithm ==="
M_A_HOOK="=== zram_list フック状態（dmesg）==="
    M_A_NO_ZRAM0="  (zram0 がありません)"
    M_A_HINTS="=== 補足 ==="
    M_A_HINT_SWITCH="  アルゴリズムを切り替えると zram の内容が再構築されます（Android では zram0 は通常 swap）："
    M_A_HINT_SWITCH2=""
    M_A_HINT_ZRAMLIST="  zram_list は一覧表示を見やすくするだけで、実際の可用性には影響しません。"
    M_A_LOG="=== ログ（末尾 20 行）==="
    M_A_NO_LOG="(ログなし)"

    # kernel export check
    M_SEC_EXPORT="カーネルのエクスポート検査"
    M_EXPORT_NONE="実行中の KMI を判別できないためスキップします"
    M_EXPORT_NOFILE="%s のシンボル一覧がない（nm なしでビルドした？）ためスキップします"
    M_EXPORT_ALL_OK="このパッケージが必要とするシンボルは、このカーネルがすべてエクスポートしています"
    M_EXPORT_MISS_ONE="%s はこのカーネルでエクスポートされていません"
    M_EXPORT_MISS_HEAD="合計 %s 個のシンボルが不足しています。これはベンダーカーネルの"
    M_EXPORT_MISS_TAIL="エクスポート表の差異であり、パッケージの破損ではありません。issue にはこの部分をそのまま貼ってください。"

    # post-fs-data.sh (log only)
    M_P_KMI_UNKNOWN="[SKIP] KMI を判別できません。推測はしません（別カーネル向けのモジュールを読み込むため）"
    M_P_SKIP_LOADED="[SKIP] %s (読み込み済み)"
    M_P_AUTOSWITCH="--- アルゴリズムを %s に切り替え ---"
    M_P_UNKNOWN_ALGO="[SKIP] zram0 は %s を知りません（モジュールの読み込みに失敗した可能性）"
    M_P_SWITCHED="[OK]   %s に切り替えました"
    M_P_SWITCH_FAIL="[FAIL] %s への切り替えに失敗"
    M_P_SKIP_BUILTIN="[SKIP] %s（カーネルが既に提供しています）"
    M_P_SKIP_LIST="[SKIP] %s（追加で表示すべきアルゴリズムがありません）"

    # uninstall.sh
    M_U_NOTE="モジュールを削除しました。再起動を推奨します: .ko を消してもアルゴリズムは"
    M_U_NOTE2="次回の再起動まで登録されたままです。"
    M_U_NO_REBOOT="(再起動は実行していません)"
    ;;
esac
