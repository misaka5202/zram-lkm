# Runtime symbol resolution

## Symbols the vendor did not export

Some vendor kernels keep a function in `kallsyms` and still do not export it.
A module that references such a function statically fails to load with
`Unknown symbol`, even though the code sits right there in the image.

Three of the modules are in that position on Qualcomm `SM7675 / 6.1.138`:

| Module | Symbols it needs at run time |
|---|---|
| `842` | `crypto_register_scomp`, `crypto_unregister_scomp` |
| `lz4hc` | the two above, plus `LZ4_compress_HC` and `LZ4_decompress_safe` |
| `zstdn` | the two above, plus ten `zstd_*()` entry points |

They resolve those addresses at init instead. `extra/compat/zram_symres.h` is
the single entry point for that, and it is kprobe-only: one kprobe resolves
`kallsyms_lookup_name()`, and every other symbol is looked up through it. If that
first probe fails, or the lookup comes back 0 for a particular name, the module
falls back to probing that exact name with its own kprobe — which is what reaches
targets living in `zram.ko`'s symbol table rather than in vmlinux, since vendor
zram is usually a loadable module. There is no kallsyms-table walking left.
Calls go through function pointers, and every function that does so is marked
`__nocfi` — `CONFIG_CFI_CLANG` validates indirect call targets and would
otherwise refuse the call.

`register_kprobe` is the one hard link-time dependency left; it is
`EXPORT_SYMBOL_GPL` and every `CONFIG_KPROBES=y` kernel exports it.

**What it costs.** The lookups happen once, at `insmod`. Measured load time does
not move with the number of symbols: `lz4k` (0 symbols), `lz4hc` (4) and
`zstdn` (12) all land in the same 50–90 ms band, which is the module loader
itself. At run time the only difference is one more indirect branch per codec
call, and only on `lz4hc` and `zstdn` — `842` carries its codec, so its hot
path has none.

### Measured against a kernel that has them built in

"One more indirect branch per call" is an argument. Here is the measurement,
made possible by flashing a kernel that builds all of these in, so the same
algorithm exists twice on the same device: once as kernel text called directly,
once as a module reached through the resolved pointers.

`Redmi Pad 2410CRP4CG` / `SM7675` / `6.1.138-android14-11-g5929004f86ffc-…-4k`.
60 MB of real `.so` files, fresh zram device per sample, median of 9–13 samples,
native and module measurements alternating so drift cancels:

| Algorithm | built into the kernel | from the module | difference |
|---|---|---|---|
| `lz4hc` | 574 ms | 568 ms | −1.0% |
| `lz4k` | 207 ms | 215 ms | +3.9% |
| `lz4kd` | 206 ms | 200 ms | −2.9% |
| `lz4k_oplus` | 233 ms | 236 ms | +1.3% |
| `lzo` — control, both rows are kernel code | 228 ms | 229 ms | +0.4% |
| `zstd` — control | 533 ms | 525 ms | −1.5% |
| `842` — control, the module's copy is never selected | 839 ms | 841 ms | +0.2% |

The three control rows cannot differ, and they bound the noise floor at ±1.5%.
Per-sample spread is 3–10%, so a 4% move in a median of nine samples is not a
signal; across the four algorithms the sign flips, which is what "no difference"
looks like. Compressed size is byte-identical in both configurations
(lz4hc: 38,095,631 either way), so both really are running the same codec.

**Measurement note, because it cost me an hour.** The first attempt reported
`lz4hc` 5% slower from the module, reproducibly, across three passes. It was
wrong: the first sample after `insmod` is always slow, because the module's text
is freshly mapped and its i-cache and branch-predictor state are cold. Warming
up once and discarding that sample removed the gap entirely. Alternating the two
configurations does *not* fix this — the cold sample travels with each `insmod`.

### If your kernel already ships these algorithms

The module registers the same algorithm names the kernel does, so which
implementation `zram` gets depends on `cra_priority`:

| Algorithm | Priority | Who wins |
|---|---|---|
| `lz4k` `lz4kd` `lz4k_oplus` `lz4hc` | kernel 0, module 0 | the newer registration — the module, once `insmod`'d. Same codec either way |
| `842` | **kernel 100**, module 0 | always the kernel. The module loads, registers, and is never selected |
| `zstdn` `zstdn_o` | OPPO-specific, usually absent | the module is the only source |

The `842` case is real: verified on the kernel above by holding a zram device on
`842` and watching the module's reference count stay at 0 while `rmmod` succeeded.
It is harmless — the module just sits there — but if you installed it expecting
it to take over, it will not. Raising the module's `cra_priority` above the
kernel's would flip that; it buys nothing, since both run the same `lib/842`.

The practical read: on a kernel that builds all ten algorithms in, the module
adds only `zstdn` / `zstdn_o`. Everything else is a duplicate that is neither
faster nor slower.

**What it needs.** `CONFIG_KALLSYMS_ALL`. If the function is absent from the
kernel entirely, nothing can help; the module then fails at init and names the
symbol it could not find.

**Find out what your kernel lacks.** The build writes each module's
undefined-symbol list to `ko/symcheck-<kmi>.txt`; the Action button compares it
against the `__ksymtab_` entries in `/proc/kallsyms` and prints exactly which
ones this kernel does not export — so an issue can say what is missing instead
of quoting a bare `Unknown symbol`.

**Where the pointer types come from.** `extra/compat/zram_symproto.h` is
generated by `scripts/gen_symproto.py` from the kernel's own BTF — the running
image's description of its own types, not a signature typed by hand:

```sh
python3 scripts/gen_symproto.py --btf vmlinux.btf \
    --symbols crypto_register_scomp crypto_unregister_scomp \
              LZ4_compress_HC LZ4_decompress_safe \
    --out extra/compat/zram_symproto.h
```

`--from-ko` works backwards from a built module, and `--verify` regenerates and
diffs against the committed header — that is how you check an unfamiliar device
without editing anything. `zstdn` stays on `typeof(&f)`, because `<linux/zstd.h>`
already declares those ten functions and `typeof` cannot drift from a
declaration; the generated header covers only the symbols whose headers are not
included.

### `zram_list` and the instruction it relocates

`zram_list` has a different problem: nothing is missing, but
`/sys/block/zramN/comp_algorithm` only lists what `zcomp_available_show()` finds
in zram's `backends[]`, so an algorithm that is registered but absent from that
array never appears. The module inline-hooks `zcomp_available_show()` and appends
the names itself.

That means patching the function's first instruction, and running the displaced
one from a trampoline. **A PC-relative first instruction is relocated, not
refused:**

| displaced form | reach |
|---|---|
| `ADR` | ±1 MB |
| `ADRP` | ±4 GB |
| `LDR` literal, `PRFM` | ±1 MB |
| `B`, `BL` | ±128 MB |
| `CBZ`, `CBNZ` | ±1 MB |
| `TBZ`, `TBNZ` | ±32 KB |

Anything else — or an immediate that no longer fits after relocation — still
makes the module refuse to hook and say so in dmesg, instead of guessing.

**Why that was necessary.** `android16-6.12`'s `zcomp_available_show()` opens
with an `ADRP`, because `backends[]` changed from an array of `const char *` to
an array of `const struct zcomp_ops *`. The earlier "refuse anything
PC-relative" rule made the hook impossible on every 6.12 kernel. The relocation
arithmetic is cross-checked against LLVM's aarch64 assembler over 38 cases: every
form above, positive and negative immediates, out-of-range refusals, and a
position-independent passthrough.

**Why reading `comp_algorithm` is cheap.** `crypto_has_comp()` ends in
`request_module()`, so before caching every read of that file forked modprobe a
dozen times and waited for the usermode helper — and tools such as Scene poll it.
`zram_list` caches the answers in 24 slots with a 2-second TTL, and serves
nothing past its expiry; that TTL is what lets an algorithm `insmod`ed after boot
still appear, within two seconds.

