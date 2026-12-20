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
 * Each path compresses a deterministic 8K buffer, decompresses the result and
 * compares it with the source. One line per attempt:
 *
 *   FUNC <name> api=<comp|acomp> alloc=<ok|fail> compress=<ok|fail>
 *        decompress=<ok|fail> roundtrip=<ok|fail> ratio=<compressed bytes>
 *
 * "alloc=fail" is not a failure by itself: a module may register only one of
 * the two interfaces on a given KMI. But whenever alloc succeeds the round trip
 * must be correct, and every algorithm must be reachable through at least one
 * interface.
 */

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/vmalloc.h>
#include <linux/crypto.h>
#include <linux/scatterlist.h>
#include <crypto/acompress.h>

#define SRC_LEN	8192
#define CMP_CAP	(SRC_LEN * 2)
#define DEC_CAP	SRC_LEN

static const char *const targets[] = {
	"lz4k", "lz4kd", "lz4k_oplus", "lz4hc", "842", "zstdn", "zstdn_o",
};

static u8 *src;
static u8 *cmp;
static u8 *dec;

static void fill_src(void)
{
	static const char text[] = "zram compressor round-trip probe: ";
	unsigned int i;

	for (i = 0; i < SRC_LEN; i++) {
		if ((i % 128) < 96)
			src[i] = (u8)text[i % (sizeof(text) - 1)];
		else
			src[i] = (u8)(i * 131 + 17);
	}
}

static void report(const char *name, const char *api, int alloc,
		   int cok, int dok, unsigned int clen, int same)
{
	pr_info("FUNC %s api=%s alloc=%s compress=%s decompress=%s roundtrip=%s ratio=%u\n",
		name, api, alloc ? "ok" : "fail",
		cok ? "ok" : "fail", dok ? "ok" : "fail",
		(cok && dok && same) ? "ok" : "fail", clen);
}

static void test_comp(const char *name)
{
	struct crypto_comp *tfm;
	unsigned int clen = CMP_CAP;
	unsigned int dlen = DEC_CAP;
	int cret = -1, dret = -1;

	tfm = crypto_alloc_comp(name, 0, 0);
	if (IS_ERR(tfm)) {
		report(name, "comp", 0, 0, 0, 0, 0);
		return;
	}

	memset(cmp, 0, CMP_CAP);
	memset(dec, 0, DEC_CAP);
	if (!crypto_comp_compress(tfm, src, SRC_LEN, cmp, &clen)) {
		cret = 0;
		if (!crypto_comp_decompress(tfm, cmp, clen, dec, &dlen))
			dret = 0;
	}
	report(name, "comp", 1, cret == 0, dret == 0, clen,
	       dret == 0 && dlen == SRC_LEN && !memcmp(src, dec, SRC_LEN));
	crypto_free_comp(tfm);
}

static void test_acomp(const char *name)
{
	struct crypto_acomp *tfm;
	struct acomp_req *req;
	struct scatterlist sg_src, sg_cmp, sg_dec;
	unsigned int clen = 0;
	unsigned int dlen = 0;
	int cret = -1, dret = -1;

	tfm = crypto_alloc_acomp(name, 0, 0);
	if (IS_ERR(tfm)) {
		report(name, "acomp", 0, 0, 0, 0, 0);
		return;
	}
	req = acomp_request_alloc(tfm);
	if (!req) {
		report(name, "acomp", 0, 0, 0, 0, 0);
		crypto_free_acomp(tfm);
		return;
	}

	memset(cmp, 0, CMP_CAP);
	memset(dec, 0, DEC_CAP);
	sg_init_one(&sg_src, src, SRC_LEN);
	sg_init_one(&sg_cmp, cmp, CMP_CAP);
	sg_init_one(&sg_dec, dec, DEC_CAP);

	acomp_request_set_params(req, &sg_src, &sg_cmp, SRC_LEN, CMP_CAP);
	if (!crypto_acomp_compress(req)) {
		cret = 0;
		clen = req->dlen;
		acomp_request_set_params(req, &sg_cmp, &sg_dec, clen, DEC_CAP);
		if (!crypto_acomp_decompress(req)) {
			dret = 0;
			dlen = req->dlen;
		}
	}
	report(name, "acomp", 1, cret == 0, dret == 0, clen,
	       dret == 0 && dlen == SRC_LEN && !memcmp(src, dec, SRC_LEN));

	acomp_request_free(req);
	crypto_free_acomp(tfm);
}

static int __init probe_init(void)
{
	int i;

	src = vzalloc(SRC_LEN);
	cmp = vzalloc(CMP_CAP);
	dec = vzalloc(DEC_CAP);
	if (!src || !cmp || !dec) {
		vfree(src);
		vfree(cmp);
		vfree(dec);
		return -ENOMEM;
	}
	fill_src();

	for (i = 0; i < ARRAY_SIZE(targets); i++) {
		test_comp(targets[i]);
		test_acomp(targets[i]);
	}
	return 0;
}

static void __exit probe_exit(void)
{
	vfree(src);
	vfree(cmp);
	vfree(dec);
}

module_init(probe_init);
module_exit(probe_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("round-trip probe for the zram compression algorithms");
MODULE_AUTHOR("misaka5202");
