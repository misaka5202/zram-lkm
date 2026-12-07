# How many zram compression types are there?

[中文](ZRAM-ALGORITHMS.zh-CN.md)

The short answer: **as many as the crypto API knows about** — zram has no list
of its own that it enforces.

## Why there is no fixed number

In `drivers/block/zram/zcomp.c`:

```c
bool zcomp_available_algorithm(const char *comp)
{
	return crypto_has_comp(comp, 0, 0) == 1;
}
```

That single call is the whole validation. Writing a name to
`/sys/block/zramN/comp_algorithm` asks the crypto API whether such a
`compression` algorithm is registered. If it is, zram accepts it.

The `backends[]` array in the same file is easy to mistake for a whitelist:

```c
static const char * const backends[] = {
#if IS_ENABLED(CONFIG_CRYPTO_LZO)
	"lzo", "lzo-rle",
#endif
#if IS_ENABLED(CONFIG_CRYPTO_LZ4)
	"lz4",
#endif
#if IS_ENABLED(CONFIG_CRYPTO_LZ4HC)
	"lz4hc",
#endif
#if IS_ENABLED(CONFIG_CRYPTO_842)
	"842",
#endif
#if IS_ENABLED(CONFIG_CRYPTO_ZSTD)
	"zstd",
#endif
};
```

It is only read by `zcomp_available_show()`, which prints the contents of
`comp_algorithm` and brackets the active one. An algorithm absent from that
array works perfectly but never appears in the listing — which is exactly what
happens to every algorithm this project ships. It is also why `deflate`, present
in many vendor kernels, never shows up in that file.

## What upstream ships

Seven algorithms have a `cra_name` a zram disk can use, all from `crypto/`:

| # | `cra_name` | `cra_driver_name` | Kconfig gate |
|---|---|---|---|
| 1 | `842` | `842-generic` | `CONFIG_CRYPTO_842` |
| 2 | `deflate` | `deflate-generic` | `CONFIG_CRYPTO_DEFLATE` |
| 3 | `lz4` | `lz4-generic` | `CONFIG_CRYPTO_LZ4` |
| 4 | `lz4hc` | `lz4hc-generic` | `CONFIG_CRYPTO_LZ4HC` |
| 5 | `lzo` | `lzo-generic` | `CONFIG_CRYPTO_LZO` |
| 6 | `lzo-rle` | `lzo-rle-generic` | `CONFIG_CRYPTO_LZO` |
| 7 | `zstd` | `zstd-generic` | `CONFIG_CRYPTO_ZSTD` |

Anything else is either an out-of-tree codec (the lz4k family, and dozens of
vendor variants) or something nobody has wrapped yet.

## What this project adds

| Module | Name | Needs the kernel to export the codec? |
|---|---|---|
| `lz4k` | `lz4k` | no — the codec is compiled into the module |
| `lz4kd` | `lz4kd` | no — same |
| `lz4k_oplus` | `lz4k_oplus` | no — same |
| `lz4hc` | `lz4hc` | yes — reuses `LZ4_compress_HC` / `LZ4_decompress_safe` |
| `842` | `842` | no — the codec is not built at all, so the module carries lib/842 |
| `zstdn` / `zstdn_o` | `zstdn`, `zstdn_o` | yes — reuses the kernel's exported zstd single-pass API at level 1 |

`lz4hc` is the interesting case. Vendor kernels commonly build the LZ4HC codec
(`CONFIG_LZ4HC_COMPRESS=y`) but trim its crypto registration
(`# CONFIG_CRYPTO_LZ4HC is not set`), because the registration is what a GKI ABI
check trips over. The codec functions are `EXPORT_SYMBOL`ed, so the module only
has to register a `crypto_alg` — no codec copy, a few dozen lines, and the
resulting `.ko` is a couple hundred kilobytes instead of megabytes.

That is the same situation user namespaces were in: the implementation is
already in the kernel, and only the glue that publishes it was compiled out.

## When the kernel already ships it

Some kernels build all of these in, which means two implementations of the same
name live side by side and the crypto core picks one by `cra_priority`:

- `lz4k`, `lz4kd`, `lz4k_oplus`, `lz4hc` — both at priority 0, so the newer
  registration wins and the module's copy is the one used after `insmod`. Same
  codec either way.
- `842` — some vendor kernels register it at **priority 100**. The module's copy
  (priority 0) is then never selected: it loads, registers, and does nothing.
  Check with `grep -A3 'name *: 842' /proc/crypto` and look at the priorities.
- `zstdn` / `zstdn_o` are OPPO-specific and normally absent, so there the module
  is the only source.

The README carries a measured comparison between a built-in implementation and
the module's on the same device: they do not differ beyond run-to-run noise.

One measurement caveat if you repeat it yourself: the first sample after
`insmod` is always slow, because the module's text is freshly mapped and cold.
Warm up once and throw that sample away, or you will attribute about 5% to the
module that is not there. Alternating the two configurations does not help —
the cold sample follows every `insmod`.

## Checking a device

```sh
# what the kernel actually exposes
grep -E '^name|^driver' /proc/crypto | paste - - | grep -B1 -A0 -i comp

# simpler: ask the crypto API by trying to use the name
echo lz4hc > /sys/block/zram0/comp_algorithm && echo worked
```

`/proc/crypto` lists every registered transform with its type; the zram
candidates are the ones with `type : compression`, or `type : scomp` on 6.6+
(compression algorithms register as `CRYPTO_ALG_TYPE_SCOMPRESS` there).

## Which to use

Ratio and speed are device- and workload-specific, so this project ships
`scripts/zram-bench.sh` rather than a table of claims. The README does carry one
measured run with its provenance and its noise stated — useful as an order of
magnitude, useless as a ranking. See
[Choosing an algorithm](../README.md#choosing-an-algorithm).

As a rough ordering on ARM64, from fastest to best-ratio: `lz4` → `lz4k` →
`lz4hc` (`lz4hc_level` 3-16) → `zstd`. `lzo-rle` sits near `lz4k` on ratio with
lower CPU. `lz4kd` and `lz4k_oplus` are worth trying when your pages are similar
to each other, which is the common case for zram swap.

## Making them appear in the list

Everything above works, but `comp_algorithm` never printed any of it. That file
comes from `zcomp_available_show()` walking a `static const char * const
backends[]` array compiled into zram.ko -- fixed at build time. A module can
register whatever it likes; the list will not change, and users read that list
as the answer to "what can I pick".

`zram_list.ko` fixes the view rather than the data: redirect the one function
that produces the published view.

- `zcomp_available_show()` is a global symbol in zram.ko, called only from the
  `comp_algorithm` sysfs show handler, so one hook covers every zram device.
- The hook is a 4-byte `b` over the first instruction; the displaced
  instruction plus an absolute jump live in a page allocated next to the
  target. It cannot be a direct branch to the module: with VA_BITS=39 the
  general vmalloc area is tens of GB from kernel text (measured ~95GB here) and
  `b` reaches 128MB.
- The replacement calls the original through the trampoline for the built-in
  list, then appends any of its candidate names (`zl_candidates[]`: `lz4k`,
  `lz4kd`, `lz4k_oplus`, `lz4hc`, `842`, `zstdp`, `zstdn`, `zstdn_o`) that
  `crypto_has_comp()` reports -- the same question zram itself asks, so nothing
  is hardcoded about which modules happen to be loaded.

### Relocating the displaced instruction

The displaced instruction is relocated, not simply copied: the trampoline sits
at a different address, so a PC-relative instruction computes the wrong target
there. Supported forms and reach: `ADR` ±1MB, `ADRP` ±4GB (page-scaled),
`LDR`-literal / `PRFM` ±1MB, `B` / `BL` ±128MB, `CBZ` / `CBNZ` ±1MB, `TBZ` /
`TBNZ` ±32KB. Anything else -- or an immediate that no longer fits after
relocation -- makes the module refuse to hook rather than guess. A wrong
trampoline writes garbage into live kernel text.

`ADRP` is not a corner case. android16-6.12's `zcomp_available_show()` opens
with one, because `backends[]` changed from an array of `const char *` to an
array of `const struct zcomp_ops *`; while relocation was refused, that made the
hook impossible on every 6.12 kernel.

### Caching `crypto_has_comp()`

`crypto_has_comp()` ends in `request_module()`, so a miss forks modprobe and
waits for the usermode helper -- about a dozen times per read of
`comp_algorithm`, a file tools such as Scene poll. Results are cached in 24
slots with a 2-second TTL: repeated reads stop forking, and the TTL is short
enough that an algorithm loaded after boot still appears on the next read.

### Diagnostics

Every refusal and failure prints one line to dmesg (symbol not found, no
executable page within reach, first instruction not relocatable, patch failed).
`post-fs-data.sh` copies the `zram_list` lines into
`/data/adb/modules/zram_lkm/zram_lkm.log`, and `action.sh` prints them under a
`zram_list hook status` heading, so "installed it, the list did not change" is
answerable without a kernel log.

**Ships in the module zip and loads at boot.** It loads when one of the
algorithm modules loaded, and also when the kernel itself already provides one
of the candidate names (`lz4k lz4kd lz4k_oplus lz4hc 842 zstdp zstdn zstdn_o`)
but `comp_algorithm` does not list it -- a vendor kernel with a built-in but
unlisted `lz4k` needs only the view fixed, no module loaded. Tools that read
`/sys/block/zram0/comp_algorithm` for their algorithm picker -- Scene, for
instance, which has no hardcoded compressor names and parses that file directly
-- therefore see the module-provided algorithms too.

If `zram` is not up yet when this module loads, it retries every 3 s for up to
about a minute instead of giving up, since module load order is not guaranteed.
When hooking fails it stays out of the way and the file remains untouched.
`rmmod zram_list` restores the original bytes.
