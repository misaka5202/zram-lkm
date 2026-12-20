// SPDX-License-Identifier: GPL-2.0-only
/*
 * zram_list - make module-loaded compressors show up in
 * /sys/block/zramN/comp_algorithm
 *
 * The problem
 * -----------
 * zram validates a compressor name with crypto_has_comp(), so any algorithm the
 * crypto API knows works -- that is why this project's modules are usable at
 * all. But the *list* the sysfs file prints comes from a different place:
 *
 *   static const char * const backends[] = { "lzo", "lzo-rle", "lz4", ... };
 *
 * zcomp_available_show() walks that array and nothing else. It is fixed at
 * build time, so every algorithm a module adds works but stays invisible. Users
 * read that file to see what they can pick, so "works but is not listed" reads
 * as "not supported".
 *
 * The fix
 * -------
 * Same shape as lkm4ctr's namespace work: the implementation already behaves
 * correctly and only its published view is wrong, so redirect the one function
 * that produces that view instead of fighting the data it reads.
 *
 * zcomp_available_show() is a global symbol in zram.ko (declared in zcomp.h,
 * called only from the comp_algorithm sysfs show handler), so it is resolvable
 * and hooking it covers every zram device.
 *
 * The hook is an inline branch, not a kprobe: a 4-byte b written over the first
 * instruction, with a trampoline holding the displaced instruction plus a
 * branch back. The trampoline is allocated next to the target because with
 * VA_BITS=39 the general vmalloc area sits tens of GB away from kernel text
 * (measured ~95GB on this device) and b only reaches +/-128MB.
 *
 * The displaced instruction is relocated when it is PC-relative: ADR/ADRP,
 * LDR-literal, B/BL, CBZ/CBNZ and TBZ/TBNZ, each within its own reach. This is
 * what makes android16 work -- its zcomp_available_show() opens with an ADRP to
 * reach backends[], which changed from an array of char pointers to an array of
 * ops pointers, so refusing PC-relative displacements meant refusing the hook
 * on every 6.12 kernel. Anything we cannot relocate still makes the module
 * refuse rather than guess: a wrong trampoline writes garbage into live kernel
 * text.
 */

#include <linux/crypto.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/kprobes.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/rcupdate.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/vmalloc.h>
#include <linux/workqueue.h>
#include <asm/cacheflush.h>

#include "../compat/zram_symres.h"

#define ZL_NAME		"zram_list"
#define ZL_REACH	0x7000000UL	/* 112MB：b 的量程留 16MB 余量 */

/* 本项目可能提供的算法；只决定"列表里要不要多印一个名字" */
static const char * const zl_candidates[] = {
	"lz4k", "lz4kd", "lz4k_oplus", "lz4hc", "842",
	/*
	 * 厂商内核自带的树外算法也要列：本机 zstdp 已注册但不在 backends[]
	 * 里，属于"能用但看不见"。zl_candidates 只决定要不要补印名字，
	 * 是否真的存在仍由 crypto_has_comp() 判断，所以多写几个没副作用。
	 */
	"zstdp", "zstdn", "zstdn_o",
};

/* 内核自带的，用于在原函数不可用时兜底拼列表 */
static const char * const zl_builtin[] = {
	"lzo", "lzo-rle", "lz4", "lz4hc", "842", "zstd", "deflate",
};

typedef ssize_t (*zcomp_available_show_fn)(const char *comp, char *buf);
/* 内核自己的单条指令改写原语：处理页权限、icache 与 stop_machine */
typedef int (*zl_patch_insn_fn)(void *addr, u32 insn);
/* __vmalloc_node_range 没导出给模块，只能用 kallsyms 解析后调用 */
typedef void *(*zl_vmalloc_range_fn)(unsigned long size, unsigned long align,
				     unsigned long start, unsigned long end,
				     gfp_t gfp_mask, pgprot_t prot,
				     unsigned long vm_flags, int node,
				     const void *caller);

static zcomp_available_show_fn zl_orig;
static zl_patch_insn_fn zl_patch_insn;
static zl_vmalloc_range_fn zl_vmalloc_range;
static unsigned long zl_target;
static void *zl_tramp;
static u32 zl_saved;
static bool zl_hooked;

/*
 * 符号解析统一走 compat/zram_symres.h 的 zr_lookup()。
 *
 * 这里原本有第二份 kprobe 探测实现（zl_lookup_probe/zl_lookup），与
 * zram_symres.h 的 zr_lookup_probe/zr_lookup 逐字相同 —— 同一个模式抄了两遍，
 * 改一处漏一处。现在四个 crypto 模块 + 本模块共用一个入口：
 * 先 kprobe 拿 kallsyms_lookup_name，再交给它查全部符号。
 *
 * 已知边界：整套解析以 kprobe 为前提。内核既没导出 register_kprobe 又没编
 * CONFIG_KPROBES 时 zr_lookup 返回 0 —— 本模块按"挂不上就放弃"处理
 * （zl_target 为空即不 hook），不会因此 panic。
 */

static bool zl_reachable(unsigned long from, unsigned long to);

/*
 * 在目标附近找一页可执行内存。
 *
 * vmap 树只跟踪它自己分配出去的区域，内核镜像的静态映射它并不知道，所以
 * 窗口必须先夹到镜像之外，否则分配器会把正在执行的代码页当空闲分出来。
 */
static __nocfi void *zl_alloc_near(unsigned long near, size_t size)
{
	unsigned long img_s, img_e;
	void *mem;

	if (!near)
		return NULL;

	img_s = zr_lookup("_text");
	img_e = zr_lookup("_end");

	/*
	 * [WINDOW] 多窗口尝试。
	 *
	 * 只搜"夹取后剩下的一块"不够用：模块本身也分配在 vmalloc 区，镜像和
	 * 目标之间的那几十 MB 往往已经被别的模块占满，vmap 找不到空洞直接
	 * 返回 NULL。所以按多个距离、上下两个方向分别开窗。
	 */
	if (!zl_vmalloc_range) {
		zl_vmalloc_range = (zl_vmalloc_range_fn)zr_lookup("__vmalloc_node_range");
		/*
		 * 6.10+ 在 CONFIG_MEM_ALLOC_PROFILING 下把分配函数改名成
		 * *_noprof，6.12 上原名的符号就不在 kallsyms 里了。
		 * Since 6.10 the allocator wrappers may be renamed *_noprof.
		 */
		if (!zl_vmalloc_range)
			zl_vmalloc_range = (zl_vmalloc_range_fn)zr_lookup("__vmalloc_node_range_noprof");
		if (!zl_vmalloc_range) {
			pr_warn(ZL_NAME ": __vmalloc_node_range unresolved\n");
			return NULL;
		}
	}

	{
		/*
		 * 从近到远试。头两档是给"窄量程"首指令留的：adr / ldr-literal
		 * 只能挪 ±1MB、tbz 只有 ±32KB，先在这些距离上找洞，搬不动才
		 * 退到远处的窗口（那时重定位会失败并明确拒绝）。
		 */
		static const unsigned long edges[] = {
			SZ_32K, SZ_1M, SZ_4M, SZ_16M, SZ_64M,
			ZL_REACH - SZ_16M,
		};
		unsigned int k;

		for (k = 0; k < ARRAY_SIZE(edges); k++) {
			unsigned long span = edges[k];
			int dir;

			for (dir = 0; dir < 2; dir++) {
				unsigned long wlo, whi;

				if (dir == 0) {
					wlo = near > span ? near - span : 0;
					whi = near - SZ_4K;
				} else {
					wlo = near + SZ_4K;
					whi = near + span;
				}
				if (wlo >= whi)
					continue;

				/* 夹到镜像之外 */
				if (img_s && img_e && wlo < img_e && whi > img_s) {
					if (near >= img_e)
						wlo = img_e;
					else if (near <= img_s)
						whi = img_s;
					else
						continue;
					if (wlo >= whi)
						continue;
				}

				mem = zl_vmalloc_range(size, 1, wlo, whi,
						       GFP_KERNEL | __GFP_NOWARN,
						       PAGE_KERNEL_EXEC,
						       VM_FLUSH_RESET_PERMS,
						       NUMA_NO_NODE,
						       __builtin_return_address(0));
				if (mem) {
					if (zl_reachable(near, (unsigned long)mem))
						return mem;
					vfree(mem);
					mem = NULL;
				}
			}
		}
		pr_info(ZL_NAME ": no vmap hole in any window around %px\n",
			(void *)near);
		return NULL;
	}

	/* 拿到未必够得着，够不着就还回去 */
	if (!zl_reachable(near, (unsigned long)mem)) {
		vfree(mem);
		return NULL;
	}
	return mem;
}

/* 有符号距离判定，和 hk_branch_reachable 同义 */
static bool zl_reachable(unsigned long from, unsigned long to)
{
	long d = (long)to - (long)from;

	return d > -(long)ZL_REACH && d < (long)ZL_REACH;
}

/*
 * 取 `bits` 位有符号字段。
 *
 * 必须先过 s32 再拉宽：`v << (32 - bits)` 是在 u32 里移的，符号位落在 bit31，
 * 直接转 s64 会零扩展成正数（负数立即数全部读错）。
 */
static long zl_sext(u32 v, unsigned int bits)
{
	s32 x = (s32)(v << (32 - bits));

	return (long)(x >> (32 - bits));
}

/*
 * ADR / ADRP。立即数是 immhi:immlo 拼出来的 21 位有符号数，两段不连续
 * （23:5 与 30:29）。单位不同：adr 是字节（±1MB），adrp 是页（±4GB），所以
 * 由调用方决定传字节差还是页差。
 *
 * 为什么必须处理 adrp：android16 的 zcomp_available_show() 第一句就是 adrp
 * （backends[] 从 char* 数组变成了 ops* 数组，不能再 adr 够到）。
 */
static bool zl_reloc_pcpage(u32 insn, long adj, u32 *out)
{
	long imm = zl_sext((((insn >> 5) & 0x7FFFF) << 2) |
			   ((insn >> 29) & 0x3), 21);
	long nimm = imm - adj;

	if (nimm < -(1L << 20) || nimm > (1L << 20) - 1)
		return false;

	*out = (insn & ~((0x7FFFFu << 5) | (0x3u << 29))) |
	       ((((u32)nimm >> 2) & 0x7FFFFu) << 5) |
	       (((u32)nimm & 0x3u) << 29);
	return true;
}

/* 立即数连续的那些：ldr-literal(imm19)、b/bl(imm26)、cbz/cbnz(imm19)、tbz/tbnz(imm14) */
static bool zl_reloc_imm(u32 insn, long delta, unsigned int lo,
			 unsigned int bits, unsigned int shift, u32 *out)
{
	u32 mask = ((1u << bits) - 1) << lo;
	long imm = zl_sext((u32)((insn & mask) >> lo), bits) << shift;
	long nimm = imm - delta;
	long lim = 1L << (bits - 1 + shift);

	if (nimm < -lim || nimm >= lim)
		return false;

	*out = (insn & ~mask) |
	       ((((u32)(nimm >> shift)) & ((1u << bits) - 1)) << lo);
	return true;
}

/*
 * 把第 1 条指令搬到 tramp 上执行。能重定位就重定位，不能就报失败。
 *
 * 原理只有一句：被搬走的指令算出来的地址必须和原来完全一致。所以把偏移量
 * 减去"两条指令的地址差"即可 ——
 *
 *   绝对型（adr / ldr-literal / b / cbz / tbz）：PC 就是指令本身，减字节差；
 *   页型  （adrp）：立即数的单位就是页，所以减"页序号差"；也不能拿字节差
 *          直接右移 12 位 —— tramp 页对齐、target 不是，两者页内偏移不同。
 *
 * 不需要管被 adrp 撑起来的 add/ldr：寄存器里的值不变，后续指令原样不动。
 */
static bool zl_reloc_first(u32 insn, unsigned long from, unsigned long to,
			   u32 *out)
{
	long delta = (long)to - (long)from;
	long page_delta = (long)(to >> PAGE_SHIFT) - (long)(from >> PAGE_SHIFT);

	if ((insn & 0x9F000000) == 0x10000000)		/* adr */
		return zl_reloc_pcpage(insn, delta, out);
	if ((insn & 0x9F000000) == 0x90000000)		/* adrp */
		return zl_reloc_pcpage(insn, page_delta, out);
	if ((insn & 0x3B000000) == 0x18000000)		/* ldr literal / prfm */
		return zl_reloc_imm(insn, delta, 5, 19, 2, out);
	if ((insn & 0x7C000000) == 0x14000000)		/* b / bl */
		return zl_reloc_imm(insn, delta, 0, 26, 2, out);
	if ((insn & 0x7E000000) == 0x34000000)		/* cbz / cbnz */
		return zl_reloc_imm(insn, delta, 5, 19, 2, out);
	if ((insn & 0x7E000000) == 0x36000000)		/* tbz / tbnz */
		return zl_reloc_imm(insn, delta, 5, 14, 2, out);

	/* 其余编码与位置无关，原样搬 */
	*out = insn;
	return true;
}

static u32 zl_enc_b(long off)
{
	return 0x14000000u | ((u32)(off >> 2) & 0x03FFFFFFu);
}

/* 名字是否已经在 buf 里（按 token 边界比较，避免 lz4 命中 lz4hc） */
static bool zl_has_token(const char *buf, size_t len, const char *name)
{
	size_t n = strlen(name), i;

	for (i = 0; i + n <= len; i++) {
		if (strncmp(buf + i, name, n))
			continue;
		if (i > 0 && buf[i - 1] != ' ' && buf[i - 1] != '[')
			continue;
		if (i + n < len && buf[i + n] != ' ' && buf[i + n] != ']')
			continue;
		return true;
	}
	return false;
}

static size_t zl_append(char *buf, size_t n, const char *name, bool active)
{
	size_t room;
	int w;

	/*
	 * 防御性检查：n 一旦超过 PAGE_SIZE，(PAGE_SIZE - n) 会按 size_t 下溢成
	 * 一个巨大的值，scnprintf 就会写穿缓冲区。当前两个调用点都有上界检查，
	 * 但把保证放在函数内部更稳 —— 以后改调用点不会重新引入这个洞。
	 */
	if (n >= PAGE_SIZE)
		return n;
	room = PAGE_SIZE - n;

	w = scnprintf(buf + n, room, "%s%s%s ",
		      active ? "[" : "", name, active ? "]" : "");
	return n + (size_t)w;
}

/*
 * crypto_has_comp() 的结果缓存。
 *
 * 为什么需要：crypto_has_comp() 内部是 crypto_alg_mod_lookup()，查不到时会
 * request_module("crypto-<name>") —— 一次 sysfs 读就可能 fork 十几次 modprobe
 * 并等 usermode helper 返回。Scene 这类工具是轮询读 comp_algorithm 的，代价
 * 直接落在用户手感上（实测读一次 60ms 量级），而绝大多数名字内核根本不会提供，
 * 每次都是白跑。
 *
 * 正例稳定，可以放心缓存到 TTL 之后重查；负例不能永久缓存 —— 用户在开机后
 * 才 insmod 算法时，列表必须自己恢复过来。TTL 就取这个"自愈上限"。
 */
#define ZL_CACHE_SLOTS	24
#define ZL_CACHE_TTL	(2 * HZ)

struct zl_cache_ent {
	char name[24];
	bool ok;
	unsigned long expires;		/* 0 = 空槽 */
};

static struct zl_cache_ent zl_cache[ZL_CACHE_SLOTS];
static DEFINE_SPINLOCK(zl_cache_lock);

static bool zl_avail(const char *name)
{
	unsigned long flags, now = jiffies;
	struct zl_cache_ent *e, *slot = NULL;
	bool ok = false, hit = false;
	int i;

	if (strlen(name) >= sizeof(zl_cache[0].name))
		return crypto_has_comp(name, 0, 0);

	spin_lock_irqsave(&zl_cache_lock, flags);
	for (i = 0; i < ZL_CACHE_SLOTS; i++) {
		e = &zl_cache[i];
		if (!e->expires)
			continue;
		if (!strcmp(e->name, name)) {
			if (time_before(now, e->expires)) {
				ok = e->ok;
				hit = true;
			} else {
				slot = e;	/* 过期，原地重填 */
			}
			break;
		}
	}

	if (!hit && !slot) {
		/* 空槽优先，全满就拿最早过期的那个 */
		slot = &zl_cache[0];
		for (i = 0; i < ZL_CACHE_SLOTS; i++) {
			e = &zl_cache[i];
			if (!e->expires) {
				slot = e;
				break;
			}
			if (time_before(e->expires, slot->expires))
				slot = e;
		}
	}
	spin_unlock_irqrestore(&zl_cache_lock, flags);

	if (hit)
		return ok;

	/*
	 * 查询必须在锁外：miss 会 request_module() 并睡眠，锁里做这件事会让
	 * 另一个 CPU 上的 sysfs 读卡死在自旋锁上。
	 */
	ok = crypto_has_comp(name, 0, 0);

	spin_lock_irqsave(&zl_cache_lock, flags);
	strscpy(slot->name, name, sizeof(slot->name));
	slot->ok = ok;
	/* 用写回时的 jiffies：查询本身可能睡眠，拿查询前的时刻会让 TTL 白扣 */
	slot->expires = jiffies + ZL_CACHE_TTL;
	spin_unlock_irqrestore(&zl_cache_lock, flags);

	return ok;
}

static size_t zl_build_builtin(const char *active, char *buf)
{
	size_t n = 0;
	int i;

	for (i = 0; i < (int)ARRAY_SIZE(zl_builtin); i++) {
		if (!zl_avail(zl_builtin[i]))
			continue;
		n = zl_append(buf, n, zl_builtin[i],
			      active && !strcmp(active, zl_builtin[i]));
		if (n >= PAGE_SIZE - 32)
			break;
	}
	return n;
}

/*
 * 把原函数印出来的列表再筛一遍：只留 crypto_has_comp() 认可的。
 *
 * 本机实测厂商 backends[] 里有 zstdn / zstdn_o，列得出来但根本没注册，
 * 用户照着选必然被 zram 拒绝。既然这个文件现在由我们生成，就不该继续
 * 展示不可用的名字。
 */
static size_t zl_filter(char *buf, size_t n, const char *active)
{
	size_t out = 0, i = 0;

	/*
	 * 原地过滤，不额外开缓冲区。
	 *
	 * 之前用 char tmp[PAGE_SIZE]，6.1+ 的 -Wframe-larger-than=2048 直接
	 * 报错（android14-6.1 / 15-6.6 / 16-6.12 三个 KMI 因此没有产物）。
	 * out 始终 <= 读位置，边读边往回写是安全的。
	 */
	while (i < n) {
		size_t s, e, len;
		char name[64];
		size_t w;
		bool bracketed = false;

		while (i < n && buf[i] == ' ')
			i++;
		s = i;
		while (i < n && buf[i] != ' ')
			i++;
		e = i;
		if (e <= s)
			continue;

		len = e - s;
		if (buf[s] == '[' && buf[e - 1] == ']') {
			bracketed = true;
			s++;
			len -= 2;
		}
		if (len >= sizeof(name))
			continue;
		memcpy(name, buf + s, len);
		name[len] = 0;

		if (!zl_avail(name))
			continue;

		/*
		 * 不能用 scnprintf 往这里写：它写完后会补一个 \0，而
		 * out 后面紧跟的正是还没读到的下一个 token。第一版就是这么
		 * 踩掉的 —— 写完 "lzo " 后 buf[4] 被置 0，下一个 token
		 * "lzo-rle" 被当成空串丢掉，最终列表里少了 lzo-rle。
		 *
		 * 直接按字节搬，只在最后统一补一次结尾。
		 */
		w = len + 1 + (bracketed ? 2 : 0);
		if (out + w >= n)
			continue;
		if (bracketed)
			buf[out++] = '[';
		memcpy(buf + out, name, len);
		out += len;
		if (bracketed)
			buf[out++] = ']';
		buf[out++] = ' ';
	}

	if (out < n)
		buf[out] = 0;
	return out;
}

static __nocfi ssize_t zl_show(const char *comp, char *buf)
{
	size_t n;
	int i;

	/* 原函数存在就用它——内置列表的格式和顺序保持内核原样 */
	if (zl_orig) {
		ssize_t r = zl_orig(comp, buf);

		n = r >= 0 ? (size_t)r : zl_build_builtin(comp, buf);
	} else {
		n = zl_build_builtin(comp, buf);
	}

	/* 去掉列着但没注册的幽灵条目 */
	n = zl_filter(buf, n, comp);

	for (i = 0; i < (int)ARRAY_SIZE(zl_candidates); i++) {
		const char *name = zl_candidates[i];

		if (!zl_avail(name))
			continue;
		if (zl_has_token(buf, n, name))
			continue;
		if (n >= PAGE_SIZE - 32)
			break;
		n = zl_append(buf, n, name, comp && !strcmp(comp, name));
	}

	if (n >= PAGE_SIZE)
		n = PAGE_SIZE - 1;
	buf[n] = '\0';
	return (ssize_t)n;
}

static __nocfi int zl_install(void)
{
	u32 first, raw, patch;
	u32 *w;
	long off;
	int ret;

	zl_target = zr_lookup("zcomp_available_show");
	if (!zl_target) {
		pr_info(ZL_NAME ": zcomp_available_show not found; "
			"is zram loaded?\n");
		return -ENOENT;
	}

	zl_patch_insn = (zl_patch_insn_fn)zr_lookup("aarch64_insn_patch_text_nosync");
	if (!zl_patch_insn) {
		pr_warn(ZL_NAME ": aarch64_insn_patch_text_nosync unavailable\n");
		return -ENODATA;
	}

	zl_tramp = zl_alloc_near(zl_target, PAGE_SIZE);
	if (!zl_tramp) {
		pr_warn(ZL_NAME ": no executable page within reach of %px; "
			"refusing to hook\n", (void *)zl_target);
		return -ENOMEM;
	}

	ret = copy_from_kernel_nofault(&raw, (void *)zl_target, sizeof(raw));
	if (ret) {
		pr_warn(ZL_NAME ": cannot read the prologue\n");
		goto err;
	}
	/*
	 * 第 1 条指令要在 trampoline 上执行，PC 相对编码必须先重定位。搬不了
	 * 就把编码打出来 —— 厂商一改 zcomp 就能从 dmesg 直接看出是哪条指令。
	 */
	if (!zl_reloc_first(raw, zl_target, (unsigned long)zl_tramp, &first)) {
		pr_warn(ZL_NAME ": first instruction %08x cannot be relocated; "
			"refusing to hook\n", raw);
		ret = -EOPNOTSUPP;
		goto err;
	}

	/*
	 * 近址页里放两段：
	 *
	 *   +0   被搬走的第 1 条指令
	 *   +4   ldr x17,#8 ; br x17 ; .quad (target+4)    <- zl_orig 指这里
	 *   +20  ldr x17,#8 ; br x17 ; .quad zl_show       <- 入口跳到这儿
	 *
	 * 为什么不能直接 b 到 zl_show：它在模块里，和 target 隔着几十 GB，
	 * 4 字节 b 够不到。所以入口只 b 到近址页（够得着），再由近址页用
	 * ldr+br 做绝对跳转。
	 */
	w = (u32 *)zl_tramp;
	w[0] = first;			/* 被搬走的指令 */
	/*
	 * 回到 target+4 必须用直接 b，不能用 br：BTI 只认函数入口的
	 * landing pad，跳到 +4 会被 BTI 拦下（5.10 实测 "Bad mode --
	 * BTI"）。trampoline 是按 ±128MB 内的范围分配的，b 一定够得着。
	 * The return to target+4 must be a direct branch: BTI rejects an
	 * indirect branch to a non-landing-pad address.
	 */
	w[1] = zl_enc_b((long)(zl_target + 4) - (long)((unsigned long)zl_tramp + 4));
	w[2] = 0xd503201f;		/* nop */
	w[3] = 0xd503201f;		/* nop */
	w[4] = 0xd503201f;		/* nop */
	w[5] = 0x58000051;		/* ldr x17, #8 */
	w[6] = 0xD61F0220;		/* br  x17     */
	((u64 *)&w[7])[0] = (u64)(unsigned long)zl_show;

	/*
	 * [F-5] trampoline 是用普通数据写（w[...] = …）填进 vmalloc 可执行页
	 * 的，arm64 的 icache 与 dcache 不保证一致。zl_patch_insn 内部只对
	 * **目标函数**那一处指令做 caches_clean_inval_pou，管不到 trampoline
	 * 这一页。所以入口被 b 过来时，其它 CPU（甚至本 CPU 在 isb 之后）可能
	 * 从 icache 取到这一页的陈旧（未初始化）内容。写入后、patch 入口前，
	 * 显式把 trampoline 整页刷到一致。
	 */
	flush_icache_range((unsigned long)zl_tramp,
			   (unsigned long)zl_tramp + 64);

	zl_orig = (zcomp_available_show_fn)zl_tramp;

	/* 入口：b (近址页 + 20) */
	off = (long)((unsigned long)zl_tramp + 20) - (long)zl_target;
	patch = zl_enc_b(off);
	ret = zl_patch_insn((void *)zl_target, patch);
	if (ret) {
		pr_warn(ZL_NAME ": patch failed %d\n", ret);
		zl_orig = NULL;
		goto err;
	}

	zl_saved = raw;		/* 原指令，不是重定位后的那份 */
	zl_hooked = true;
	/*
	 * 钩子生效后拒绝卸载：内核文本里留着指向本模块的跳转，
	 * delete_module 一旦成功就是 use-after-free（0 参 exit 无法阻止）。
	 * 持有一个永不释放的引用，delete_module 只会得到 -EBUSY。
	 * Once hooked, the kernel text points into this module; refuse to
	 * unload by holding a reference that is never dropped.
	 */
	try_module_get(THIS_MODULE);
	pr_info(ZL_NAME ": hooked zcomp_available_show at %px -> %px\n",
		(void *)zl_target, zl_tramp);
	return 0;

err:
	vfree(zl_tramp);
	zl_tramp = NULL;
	return ret;
}

static __nocfi void zl_remove(void)
{
	if (!zl_hooked)
		return;
	zl_hooked = false;

	/* 先把入口恢复成原指令，新调用不会再进来 */
	if (zl_patch_insn && zl_target)
		zl_patch_insn((void *)zl_target, zl_saved);

	/*
	 * [UAF] 这里**不能** vfree(zl_tramp)。
	 *
	 * synchronize_rcu() 只保证 RCU 读临界区结束，而 trampoline 是普通代码，
	 * 不在任何 RCU 读临界区里。下面这条路径是真实存在的：
	 *
	 *   线程 A 读 sysfs -> 入口 b 到 tramp+20 -> 进 zl_show
	 *   A 在 zl_show 里被抢占（sysfs 读可抢占）
	 *   rmmod -> 恢复入口 -> synchronize_rcu() 立即返回（A 还没结束）
	 *          -> vfree(tramp)
	 *   A 恢复执行 -> 调 zl_orig -> 跳进已释放的 vmalloc 内存
	 *
	 * stop_machine() 也救不了：A 被抢占时并不在 trampoline 里，它是"准备"
	 * 跳过去。所以唯一可靠的做法是让这块代码永远有效 —— 4KB 换掉一条 panic
	 * 路径，值得。模块只在卸载时走这里，泄漏有上界。
	 *
	 * zl_orig 同理保留，不置 NULL：还在 zl_show 里的线程要继续用它。
	 */
	pr_info(ZL_NAME ": unhooked; trampoline page kept alive on purpose\n");
}

/*
 * [RETRY] zram 可能比本模块晚就绪。
 *
 * zram 是独立模块，开机顺序不保证。若本模块先加载，zcomp_available_show 还
 * 解析不到；一次性放弃就意味着 Scene 这类读 comp_algorithm 的界面永远看不到
 * 模块提供的算法。失败后挂延迟工作，每 3 秒重试，最多 20 次（约 1 分钟）——
 * 够覆盖开机阶段的先后差异，zram 真没编进内核时也不会白转。
 */
#define ZL_RETRY_MAX	20
#define ZL_RETRY_MS	3000

static struct delayed_work zl_retry_work;
static int zl_retry_left;

static void zl_retry_fn(struct work_struct *w)
{
	int ret;

	if (zl_hooked || zl_retry_left <= 0)
		return;

	ret = zl_install();
	if (ret == -ENOENT && zl_retry_left-- > 0) {
		schedule_delayed_work(&zl_retry_work,
				      msecs_to_jiffies(ZL_RETRY_MS));
		return;
	}
	if (ret)
		pr_info(ZL_NAME ": giving up after retries (%d)\n", ret);
}

static int __init zl_init(void)
{
	int ret;

	INIT_DELAYED_WORK(&zl_retry_work, zl_retry_fn);
	zl_retry_left = ZL_RETRY_MAX;

	ret = zl_install();
	if (ret == -ENOENT) {
		pr_info(ZL_NAME ": zram not ready; retrying every %dms (max %d)\n",
			ZL_RETRY_MS, ZL_RETRY_MAX);
		schedule_delayed_work(&zl_retry_work,
				      msecs_to_jiffies(ZL_RETRY_MS));
	} else if (ret) {
		pr_info(ZL_NAME ": not hooked (%d); comp_algorithm stays as-is\n", ret);
	}
	return 0;
}

static void __exit zl_exit(void)
{
	cancel_delayed_work_sync(&zl_retry_work);
	zl_remove();
}

module_init(zl_init);
module_exit(zl_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("list module-loaded compressors in zram's comp_algorithm");
MODULE_AUTHOR("misaka5202");