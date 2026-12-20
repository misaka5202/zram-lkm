/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * zram_symres.h - runtime symbol resolution for vendor kernels that do not
 * export everything we link against
 *
 * Background
 * ----------
 * Some vendor kernels drop EXPORT_SYMBOL on crypto/zstd/lz4 helpers while the
 * functions themselves stay in kallsyms (CONFIG_KALLSYMS_ALL=y). Static linking
 * then makes the whole module fail to load, while runtime resolution works.
 *
 * Confirmed gaps:
 *   Qualcomm SM7675 / 6.1.138  crypto_register_scomp / crypto_unregister_scomp /
 *                              LZ4_compress_HC / LZ4_decompress_safe /
 *                              zstd_get_params and 10 more zstd APIs
 * Those names exist on the kernel, they are just not in __ksymtab.
 *
 * Mechanism
 * ---------
 * Probe `kallsyms_lookup_name` once with a kprobe (it is on the kprobe
 * allow-list), then resolve everything else through it: kprobe alone only finds
 * probe-able functions, while kallsyms_lookup_name reaches anything kallsyms
 * knows about, including symbols of loaded modules.
 *
 * This header is the single symbol-resolution entry point of every module:
 * lz4hc / 842 / zstdn use ZR_SYM / ZR_REQUIRE, zram_list calls zr_lookup
 * directly.
 *
 * Two paths, resolved per name
 * ----------------------------
 * 1. kallsyms_lookup_name, resolved once through kprobe. Fast path.
 * 2. Plain kprobe on the name itself. Covers kernels that hide
 *    kallsyms_lookup_name and targets that are probe-able but unreachable
 *    through it.
 *
 * There is no table-walking path any more. An earlier KallRecon integration
 * could never reach a ready layout (its legacy scanner was compiled out), so it
 * never resolved anything: it only added code size and two extra module
 * relocations to every module that linked it.
 *
 * register_kprobe is EXPORT_SYMBOL_GPL and exported by every CONFIG_KPROBES=y
 * kernel, so it stays as our one hard link-time dependency.
 *
 * CFI note
 * --------
 * CONFIG_CFI_CLANG=y kernels type-check indirect call sites. A caller invoking
 * a pointer resolved here must be marked __nocfi.
 */

#ifndef _ZRAM_SYMRES_H
#define _ZRAM_SYMRES_H

#include <linux/kernel.h>
#include <linux/kprobes.h>
#include <linux/string.h>

/*
 * 5.10 的 GKI 树开了 CFI 却没有定义 __nocfi；空的 fallback 会让
 * "间接调用已经免检" 变成一句谎话，运行期直接 CFI failure panic。
 * 5.10 GKI enables CFI but does not define __nocfi; an empty fallback would
 * still instrument the indirect calls and panic at runtime.
 */
#ifndef __nocfi
#ifdef CONFIG_CFI_CLANG
#define __nocfi __attribute__((__no_sanitize__("cfi")))
#else
#define __nocfi
#endif
#endif

typedef unsigned long (*zr_kln_fn)(const char *name);

/* One copy per translation unit, no cross-unit conflict */
static zr_kln_fn zr_kln;

static unsigned long zr_lookup_probe(const char *name)
{
	struct kprobe kp;
	unsigned long addr;

	memset(&kp, 0, sizeof(kp));
	kp.symbol_name = name;
	if (register_kprobe(&kp))
		return 0;
	addr = (unsigned long)kp.addr;
	unregister_kprobe(&kp);
	return addr;
}

/* 通过函数指针调用 kallsyms_lookup_name，必须有 __nocfi：
 * CONFIG_CFI_CLANG 会对间接调用点做类型哈希校验，我们强转的签名
 * 与内核里的真实签名不一致，5.10 上会直接 CFI failure panic。 */
static __nocfi unsigned long zr_lookup(const char *name)
{
	unsigned long addr = 0;

	if (!zr_kln)
		zr_kln = (zr_kln_fn)zr_lookup_probe("kallsyms_lookup_name");
	if (zr_kln)
		addr = zr_kln(name);
	if (addr)
		return addr;

	/* Not (or no longer) reachable through kallsyms: try the name directly.
	 * Deliberately per-name rather than all-or-nothing -- a kernel that
	 * exports zram as a module resolves some targets here and some there. */
	return zr_lookup_probe(name);
}

/* Resolve one slot, leave it NULL on failure */
#define ZR_SYM(slot, name)						\
	do {								\
		if (!(slot))						\
			(slot) = (void *)zr_lookup(#name);		\
	} while (0)

/* Resolve one slot, return -ENOENT on failure (init-time only) */
#define ZR_REQUIRE(slot, name)						\
	do {								\
		ZR_SYM(slot, name);					\
		if (!(slot)) {						\
			pr_err("[zram] cannot resolve %s: not exported and not in kallsyms\n", \
			       #name);					\
			return -ENOENT;					\
		}							\
	} while (0)

#endif /* _ZRAM_SYMRES_H */
