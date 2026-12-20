// SPDX-License-Identifier: GPL-2.0-only
/*
 * compress_probe - functional round-trip test for the compressors zram-lkm
 * registers.
 *
 * For every algorithm name it tries both consumer interfaces the kernel has
 * offered over the supported KMIs:
 *
 *   api=comp     crypto_alloc_comp()  - the legacy compression API, what zram
 *                                      used up to 6.1
 *   api=acomp    crypto_alloc_acomp() - the asynchronous front end that wraps
 *                                      scomp implementations, what the newer
 *                                      registrations are reachable through
 *
 * Each path compresses a deterministic 4K page, decompresses the result and
 * compares it with the source. One line per attempt:
 *
 *   FUNC <name> api=<comp|acomp> alloc=<ok|fail> compress=<ok|fail>
 *        decompress=<ok|fail> roundtrip=<ok|fail> ratio=<compressed bytes>
 *        cerr=<compress errno> derr=<decompress errno>
 *
 * "alloc=fail" is not a failure by itself: a module may register only one of
 * the two interfaces on a given KMI. But whenever alloc succeeds the round trip
 * must be correct, and every algorithm must be reachable through at least one
 * interface.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/workqueue.h>
#include <linux/string.h>
#include <linux/slab.h>
#include <linux/crypto.h>
#include <linux/scatterlist.h>
#include <crypto/acompress.h>

/* 一页：zram 就是按 PAGE_SIZE 调压缩器，lz4kd 也明确拒绝 >4K 的输入 */
#define SRC_LEN	4096
#define CMP_CAP	(SRC_LEN * 2)
#define DEC_CAP	SRC_LEN
#define GUARD	64
#define FUZZ_CASES 512

static const char *const targets[] = {
	"lz4k", "lz4kd", "lz4k_oplus", "lz4hc", "842", "zstdn", "zstdn_o",
};

static u8 *src;
static u8 *cmp;
static u8 *dec;
static u8 *fbuf;	/* 变异后的输入，CMP_CAP + GUARD */
static u8 *fdec;	/* 解压输出，DEC_CAP + GUARD，整块预填 0xAA */
static u32 rng_state = 0x5a17c0de;

static u32 rnd(void)
{
	rng_state ^= rng_state << 13;
	rng_state ^= rng_state >> 17;
	rng_state ^= rng_state << 5;
	return rng_state;
}

static unsigned int mutate(const u8 *base, unsigned int blen, int id)
{
	unsigned int len, i, n;

	memcpy(fbuf, base, blen);
	switch (id % 6) {
	case 0:	/* 截断 */
		len = rnd() % (blen + 1);
		break;
	case 1:	/* 翻转若干字节 */
		len = blen;
		n = 1 + rnd() % 4;
		for (i = 0; i < n && len; i++)
			fbuf[rnd() % len] ^= (u8)(1 + rnd() % 255);
		break;
	case 2:	/* 纯随机 */
		len = rnd() % (blen + GUARD);
		for (i = 0; i < len; i++)
			fbuf[i] = (u8)rnd();
		break;
	case 3:	/* 合法流 + 垃圾尾巴 */
		len = blen + rnd() % GUARD;
		for (i = blen; i < len; i++)
			fbuf[i] = (u8)rnd();
		break;
	case 4:	/* 极短输入 */
		len = 1 + rnd() % 64;
		for (i = 0; i < len; i++)
			fbuf[i] = (u8)rnd();
		break;
	default:	/* 重复前缀，制造自引用/重复 token */
		len = blen;
		for (i = 16; i < len; i++)
			fbuf[i] = fbuf[i % 16];
		break;
	}
	return len;
}

/* 返回 from 之后第一个被改写的字节偏移，0 = 干净 */
static unsigned int first_damage(unsigned int from)
{
	unsigned int i;

	if (from > DEC_CAP)
		from = DEC_CAP;
	for (i = from; i < DEC_CAP + GUARD; i++)
		if (fdec[i] != 0xAA)
			return i;
	return 0;
}

static void fuzz_report(const char *name, const char *api, int cases,
			int accepted, int overruns, int damaged)
{
	pr_info("FUZZ %s api=%s cases=%d accepted=%d overrun=%d canary=%s%s\n",
		name, api, cases, accepted, overruns, damaged ? "fail" : "ok",
		damaged ? " (wrote past the 4K buffer)" : "");
}

static void fill_pattern(u8 *p, unsigned int len)
{
	static const char text[] = "zram compressor round-trip probe: ";
	unsigned int i;

	for (i = 0; i < len; i++) {
		if ((i % 128) < 96)
			p[i] = (u8)text[i % (sizeof(text) - 1)];
		else
			p[i] = (u8)(i * 131 + 17);
	}
}

static void fill_src(void)
{
	fill_pattern(src, SRC_LEN);
}

static void report(const char *name, const char *api, int alloc,
		   int cok, int dok, unsigned int clen, int same,
		   int cerr, int derr)
{
	pr_info("FUNC %s api=%s alloc=%s compress=%s decompress=%s roundtrip=%s ratio=%u cerr=%d derr=%d\n",
		name, api, alloc ? "ok" : "fail",
		cok ? "ok" : "fail", dok ? "ok" : "fail",
		(cok && dok && same) ? "ok" : "fail", clen, cerr, derr);
}

static void test_comp(const char *name)
{
	struct crypto_comp *tfm;
	unsigned int clen = CMP_CAP;
	unsigned int dlen = DEC_CAP;
	int cret = -1, dret = -1;

	tfm = crypto_alloc_comp(name, 0, 0);
	if (IS_ERR(tfm)) {
		report(name, "comp", 0, 0, 0, 0, 0, (int)PTR_ERR(tfm), 0);
		return;
	}

	memset(cmp, 0, CMP_CAP);
	memset(dec, 0, DEC_CAP);
	cret = crypto_comp_compress(tfm, src, SRC_LEN, cmp, &clen);
	if (!cret)
		dret = crypto_comp_decompress(tfm, cmp, clen, dec, &dlen);
	report(name, "comp", 1, cret == 0, dret == 0, clen,
	       dret == 0 && dlen == SRC_LEN && !memcmp(src, dec, SRC_LEN),
	       cret, dret);

	if (!cret) {
		u32 seed = rng_state;
		int c, accepted = 0, overruns = 0, damaged = 0, first_bad = -1;

		for (c = 0; c < FUZZ_CASES; c++) {
			unsigned int inlen = mutate(cmp, clen, c);
			unsigned int cap = DEC_CAP;	/* zram 就是这么调的 */
			unsigned int flen = cap;
			unsigned int off;

			memset(fdec, 0xAA, DEC_CAP + GUARD);
			if (!crypto_comp_decompress(tfm, fbuf, inlen, fdec, &flen))
				accepted++;
			/* 超过逻辑输出但仍在 4K 缓冲内：zram 不用这些字节，只统计 */
			if (first_damage(flen))
				overruns++;
			off = first_damage(DEC_CAP);
			if (off && first_bad < 0) {
				first_bad = c;
				pr_err("FUZZ-DETAIL %s api=comp case=%d seed=%08x cap=%u out=%u off=%u\n",
				       name, c, seed, cap, flen, off);
			}
			damaged |= (off != 0);
		}
		fuzz_report(name, "comp", FUZZ_CASES, accepted, overruns, damaged);
	}
	crypto_free_comp(tfm);
}

static void test_acomp(const char *name)
{
	struct crypto_acomp *tfm;
	struct acomp_req *req;
	struct scatterlist sg_src, sg_cmp, sg_dec, sg_fsrc, sg_fdst;
	unsigned int clen = 0;
	unsigned int dlen = 0;
	int cret = -1, dret = -1;

	tfm = crypto_alloc_acomp(name, 0, 0);
	if (IS_ERR(tfm)) {
		report(name, "acomp", 0, 0, 0, 0, 0, (int)PTR_ERR(tfm), 0);
		return;
	}
	req = acomp_request_alloc(tfm);
	if (!req) {
		report(name, "acomp", 0, 0, 0, 0, 0, -ENOMEM, 0);
		crypto_free_acomp(tfm);
		return;
	}

	memset(cmp, 0, CMP_CAP);
	memset(dec, 0, DEC_CAP);
	sg_init_one(&sg_src, src, SRC_LEN);
	sg_init_one(&sg_cmp, cmp, CMP_CAP);
	sg_init_one(&sg_dec, dec, DEC_CAP);

	acomp_request_set_params(req, &sg_src, &sg_cmp, SRC_LEN, CMP_CAP);
	cret = crypto_acomp_compress(req);
	if (!cret) {
		clen = req->dlen;
		acomp_request_set_params(req, &sg_cmp, &sg_dec, clen, DEC_CAP);
		dret = crypto_acomp_decompress(req);
		if (!dret)
			dlen = req->dlen;
	}
	report(name, "acomp", 1, cret == 0, dret == 0, clen,
	       dret == 0 && dlen == SRC_LEN && !memcmp(src, dec, SRC_LEN),
	       cret, dret);

	if (!cret) {
		u32 seed = rng_state;
		int c, accepted = 0, overruns = 0, damaged = 0, first_bad = -1;

		for (c = 0; c < FUZZ_CASES; c++) {
			unsigned int inlen = mutate(cmp, clen, c);
			unsigned int cap = DEC_CAP;	/* zram 就是这么调的 */
			unsigned int off;

			memset(fdec, 0xAA, DEC_CAP + GUARD);
			sg_init_one(&sg_fsrc, fbuf, inlen);
			sg_init_one(&sg_fdst, fdec, DEC_CAP);
			acomp_request_set_params(req, &sg_fsrc, &sg_fdst,
						 inlen, cap);
			if (!crypto_acomp_decompress(req))
				accepted++;
			if (first_damage(req->dlen))
				overruns++;
			off = first_damage(DEC_CAP);
			if (off && first_bad < 0) {
				first_bad = c;
				pr_err("FUZZ-DETAIL %s api=acomp case=%d seed=%08x cap=%u out=%u off=%u\n",
				       name, c, seed, cap, req->dlen, off);
			}
			damaged |= (off != 0);
		}
		fuzz_report(name, "acomp", FUZZ_CASES, accepted, overruns, damaged);
	}

	acomp_request_free(req);
	crypto_free_acomp(tfm);
}

/* ------------------------------------------------------------ 并发压力 ---
 * 单线程往返只能说明算法正确，说明不了同一个 tfm 在多核上被同时使用、
 * 或者模块状态在多线程下是否稳定。每个线程有自己的 tfm 和缓冲区。
 */

#define STRESS_THREADS 4
#define STRESS_ITERS 200

struct stress_arg {
	struct work_struct work;
	const char *name;
	int api;	/* 0 = comp, 1 = acomp */
	int iters;
	int ok;
	int fail;
};

static void stress_work(struct work_struct *w)
{
	struct stress_arg *a = container_of(w, struct stress_arg, work);
	u8 *s, *c, *d;
	int i;

	s = kmalloc(SRC_LEN, GFP_KERNEL);
	c = kmalloc(CMP_CAP, GFP_KERNEL);
	d = kmalloc(DEC_CAP, GFP_KERNEL);
	if (!s || !c || !d) {
		a->fail = a->iters;
		goto out;
	}
	fill_pattern(s, SRC_LEN);

	if (a->api == 0) {
		struct crypto_comp *tfm = crypto_alloc_comp(a->name, 0, 0);

		if (IS_ERR(tfm)) {
			a->fail = a->iters;
			goto out;
		}
		for (i = 0; i < a->iters; i++) {
			unsigned int cl = CMP_CAP, dl = DEC_CAP;

			if (!crypto_comp_compress(tfm, s, SRC_LEN, c, &cl) &&
			    !crypto_comp_decompress(tfm, c, cl, d, &dl) &&
			    dl == SRC_LEN && !memcmp(s, d, SRC_LEN))
				a->ok++;
			else
				a->fail++;
		}
		crypto_free_comp(tfm);
	} else {
		struct crypto_acomp *tfm = crypto_alloc_acomp(a->name, 0, 0);
		struct acomp_req *req;
		struct scatterlist sgs, sgc, sgd;

		if (IS_ERR(tfm)) {
			a->fail = a->iters;
			goto out;
		}
		req = acomp_request_alloc(tfm);
		if (!req) {
			crypto_free_acomp(tfm);
			a->fail = a->iters;
			goto out;
		}
		sg_init_one(&sgs, s, SRC_LEN);
		sg_init_one(&sgc, c, CMP_CAP);
		sg_init_one(&sgd, d, DEC_CAP);
		for (i = 0; i < a->iters; i++) {
			acomp_request_set_params(req, &sgs, &sgc, SRC_LEN,
						 CMP_CAP);
			if (crypto_acomp_compress(req)) {
				a->fail++;
				continue;
			}
			acomp_request_set_params(req, &sgc, &sgd, req->dlen,
						 DEC_CAP);
			if (!crypto_acomp_decompress(req) &&
			    req->dlen == SRC_LEN && !memcmp(s, d, SRC_LEN))
				a->ok++;
			else
				a->fail++;
		}
		acomp_request_free(req);
		crypto_free_acomp(tfm);
	}
out:
	kfree(s);
	kfree(c);
	kfree(d);
}

static void stress_run(const char *name)
{
	int api;

	for (api = 0; api < 2; api++) {
		struct workqueue_struct *wq;
		struct stress_arg args[STRESS_THREADS];
		int i, ok = 0, fail = 0;

		/* WQ_UNBOUND + max_active = 线程数：4 个 work 真并发 */
		wq = alloc_workqueue("zram-stress", WQ_UNBOUND, STRESS_THREADS);
		if (!wq) {
			pr_err("STRESS %s api=%s wq=fail\n",
			       name, api ? "acomp" : "comp");
			continue;
		}
		for (i = 0; i < STRESS_THREADS; i++) {
			INIT_WORK(&args[i].work, stress_work);
			args[i].name = name;
			args[i].api = api;
			args[i].iters = STRESS_ITERS;
			args[i].ok = 0;
			args[i].fail = 0;
			queue_work(wq, &args[i].work);
		}
		flush_workqueue(wq);
		destroy_workqueue(wq);
		for (i = 0; i < STRESS_THREADS; i++) {
			ok += args[i].ok;
			fail += args[i].fail;
		}
		pr_info("STRESS %s api=%s threads=%d iters=%d ok=%d fail=%d\n",
			name, api ? "acomp" : "comp", STRESS_THREADS,
			STRESS_ITERS, ok, fail);
	}
}

static int __init probe_init(void)
{
	int i;

	/* 必须是线性映射内存：sg_init_one() 对 vmalloc 地址用
	 * virt_to_page() 会拿到错误的 page，scatterwalk 随后 flush 错误的
	 * 缓存行直接 Oops。 */
	src = kmalloc(SRC_LEN, GFP_KERNEL);
	cmp = kmalloc(CMP_CAP, GFP_KERNEL);
	dec = kmalloc(DEC_CAP, GFP_KERNEL);
	fbuf = kmalloc(CMP_CAP + GUARD, GFP_KERNEL);
	fdec = kmalloc(DEC_CAP + GUARD, GFP_KERNEL);
	if (!src || !cmp || !dec || !fbuf || !fdec) {
		kfree(src);
		kfree(cmp);
		kfree(dec);
		kfree(fbuf);
		kfree(fdec);
		return -ENOMEM;
	}
	fill_src();

	for (i = 0; i < ARRAY_SIZE(targets); i++) {
		test_comp(targets[i]);
		test_acomp(targets[i]);
		stress_run(targets[i]);
	}
	return 0;
}

static void __exit probe_exit(void)
{
	kfree(src);
	kfree(cmp);
	kfree(dec);
	kfree(fbuf);
	kfree(fdec);
}

module_init(probe_init);
module_exit(probe_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("round-trip probe for the zram compression algorithms");
MODULE_AUTHOR("misaka5202");
