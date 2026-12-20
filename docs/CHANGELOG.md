# Changelog

[中文](CHANGELOG.zh-CN.md)

## About the version numbers

This project has **no stable release yet**. Everything published so far is a
GitHub pre-release (preview).

Early builds used `1.0.x`, but those numbers looked stable while only
"compiles and loads by hand on one device" had been verified. All of those
releases are deleted and numbering restarted at `0.1.0`.

`versionCode` is date-encoded (`v0.1.0` → `20261115`). The old `1.0.x` line used
small integers like `10001`–`10003`; continuing with small numbers would let the
KernelSU updater decide the new build is *older* and never push it. Date
encoding is monotonic by construction, so a version reset cannot move it
backwards.

## v0.2.0

`versionCode` 20261220.

### Added

**A functional QEMU matrix in CI.** Every push and pull request now builds all
7 KMIs and boots each one under QEMU (`qemu.yml`): compressor round-trip through
both the legacy `comp` and the `scomp`/`acomp` interfaces, zram end-to-end
write/read with each algorithm, malformed-input fuzzing with guard bytes,
4-thread stress, three load/unload cycles, an unload race check, and an optional
cross-KMI retarget trial. The 5.10 CFI/BTI failures, the old zstd API usage and
the `zram_list` unload use-after-free were all found and fixed here.

### Changed

- **One zip only.** Releases no longer ship per-KMI packages; the combined
  `zram-lkm-<version>-arm64.zip` picks the right build from `uname -r`.
- **Install-time KMI pruning.** `customize.sh` keeps only the matching KMI's
  `.ko` files (and its `symcheck` list) under `ko/`, so the installed module is
  one KMI's size instead of seven.
- Module script comments are English throughout.
- 842's debug statistics and `pr_debug` traces are removed.

### Fixed

- `zstdn` builds on 5.10/5.15 by using the raw `ZSTD_*` API there.
- `lz4k_oplus` no longer mixes declarations and code (old kernels build with
  `-Werror`).
- CFI checks on runtime-resolved calls in `zr_lookup`, `lz4hc`, `zstdn` and
  `zram_list` (5.10/5.15).
- `zram_list`'s trampoline returns with a direct branch so BTI kernels accept
  it, resolves `__vmalloc_node_range_noprof` on 6.10+, and pins its own module
  once hooked so it cannot be unloaded into a use-after-free.

## v0.1.7

`versionCode` 20261207.

### Changed

**The vendored KallRecon engine is gone.** `extra/kallrecon/` is deleted and the
four Makefiles no longer link it. The v0.1.6 integration never actually took
effect: the engine's readiness check could never pass, because the legacy table
scanner it depended on was compiled out by default — so `kallrecon_klp` stayed
NULL and every resolution already went through kprobe. It cost roughly 40 KB per
module plus two extra module relocations (`sprint_symbol`,
`copy_from_kernel_nofault`) and bought nothing.

Symbol resolution in `extra/compat/zram_symres.h` is now kprobe-only: one kprobe
resolves `kallsyms_lookup_name`, and every other symbol is resolved through it.
If that name cannot be resolved, or it returns 0 for a specific symbol, the
module probes that exact symbol with its own kprobe — the per-symbol fallback
matters because vendor zram is often a loadable module, so the target lives in
that module's symbol table. There is no kallsyms table walking, and
`register_kprobe` (`EXPORT_SYMBOL_GPL`) is the single hard link-time dependency.

**`zram_list` relocates the displaced instruction instead of refusing it.** The
hook used to refuse any PC-relative first instruction. It now relocates it:
`ADR` ±1MB, `ADRP` ±4GB, `LDR`-literal / `PRFM` ±1MB, `B` / `BL` ±128MB,
`CBZ` / `CBNZ` ±1MB, `TBZ` / `TBNZ` ±32KB. Anything else, or an immediate that no
longer fits after relocation, still makes the module refuse to hook instead of
guessing. android16-6.12's `zcomp_available_show()` opens with an `ADRP` because
`backends[]` changed from an array of `const char *` to an array of
`const struct zcomp_ops *`, so the old rule made the hook impossible on every
6.12 kernel.

**`crypto_has_comp()` results are cached in `zram_list`.** The call ends in
`request_module()`, so each read of `comp_algorithm` used to fork modprobe about
a dozen times and wait for the usermode helper — and tools such as Scene poll
that file. Results go into 24 slots with a 2-second TTL; the TTL is what lets an
algorithm loaded after boot still appear.

### Fixed

**`zram_list` loaded too rarely.** It only loaded when one of the algorithm
modules actually loaded, so a vendor kernel with a built-in but unlisted `lz4k`
got nothing. It now also loads when the kernel itself provides one of the
candidate names (`lz4k lz4kd lz4k_oplus lz4hc 842 zstdp zstdn zstdn_o`) and
`comp_algorithm` does not list it.

**Compression algorithms looked unregistered in the action output.** `action.sh`
filtered `/proc/crypto` on `compression` only; 6.6+ registers them as
`CRYPTO_ALG_TYPE_SCOMPRESS`, which prints `scomp`, so they were filtered out.
Both types are listed now.

### Added

**`zram_list`'s verdict in the boot log.** `post-fs-data.sh` copies the
`zram_list` lines out of dmesg into
`/data/adb/modules/zram_lkm/zram_lkm.log` — symbol not found, no executable
page, first instruction not relocatable and patch failed were previously only in
dmesg. The log now also ends with a timestamped `=== done YYYY-MM-DD HH:MM:SS ===`
line, so "boot was slow" can be told from "boot died": a `done` line means slow,
a missing `done` after a reboot means it crashed midway.

**A hook-status section in `action.sh`.** `=== zram_list hook status (dmesg) ===`
prints those same lines without a log file.

**The boot log now outlives the crash it documents.** Previously the boot script
truncated `zram_lkm.log` on its first line, so the evidence of a crashed boot was
wiped by the very next reboot — and a panic interrupts the script inside
`insmod`, before it can copy dmesg anywhere, so there was no stack to find in the
first place. Three changes: the previous log is renamed to `zram_lkm.log.old`
instead of truncated, the kernel's pstore dump (`console-ramoops-0`, older
kernels `/proc/last_kmsg`) is copied to `last-pstore.log` at boot and its zram
lines are quoted into the log under `--- previous boot (...) ---`, and each
`insmod` is preceded by `sync` so the lines written before the crash reach the
disk at all (a panic does not flush the page cache).

### Verified

The relocation arithmetic was checked against LLVM's aarch64 assembler over 38
cases — every supported form, positive and negative immediates, out-of-range
refusals, and a position-independent passthrough.

## v0.1.6

### Changed

**KallRecon is now the primary resolver.** `extra/kallrecon/` — vendored from
[Dere3046/KallRecon](https://github.com/Dere3046/KallRecon), see
`extra/kallrecon/ORIGIN.md` — parses the kernel's kallsyms table directly, so symbol resolution no longer depends on
kprobe: no `register_kprobe` requirement, no kprobe blacklist (targets such as
`aarch64_insn_patch_text_nosync` resolve fine), and independent of
`kptr_restrict`. The kprobe probe remains as a fallback when KallRecon's layout
discovery fails. All five modules that resolve symbols (lz4hc / 842 / zstdn /
zram_list, plus the resolver itself) go through `extra/compat/zram_symres.h`.

**`zram_list` no longer carries a second copy of the resolver.** Its
`zl_lookup_probe`/`zl_lookup` were byte-for-byte the same as
`zr_lookup_probe`/`zr_lookup`; one entry point now serves all five modules.

### Verified

Full KMI matrix builds green, and the 6.1 artifact's `.symtab` confirms
`find_kallsyms_base` / `kallrecon_klp` are resolved (no longer undefined), so
the engine is really linked in.

## v0.1.5

`versionCode` 20261120.

### Fixed

**A decompression overflow in `lz4k_oplus`.** The small-literal fast path copied
`NR_COPY_MIN` (32) bytes without ever checking the *destination* capacity, while
the large-literal branch right below it did. A crafted compressed stream — zram
decompresses data from the backing store, so this is attacker-reachable, the same
surface as the two upstream 842 fixes already applied here — could write past the
vmalloc output buffer by up to ~31 bytes. Both branches now carry the destination
check the sibling Huawei decoder (`extra/lz4k/lz4k_decode.c`) has always had.

**A NULL dereference on malformed input.** `get_size()` returns NULL when the
extended length runs past the end of the input; both call sites passed it straight
into `literal_decompress()`, which dereferences it immediately. The entry point also
gained the non-NULL / minimum-length checks the Huawei decoder performs.

**Log writes through a world-writable path.** `/data/local/tmp/zram_lkm.log` (and
the `zram-bench` work directory) were truncated and appended by root scripts with no
symlink check, while `/data/local/tmp` is writable by any app — so a planted symlink
made root truncate or append an arbitrary file. Logs moved under `/data/adb`
(root-only); the old location is migrated once as `.old`, and if it is a symlink it
is deleted rather than followed.

**Workflow input injection.** `release.yml` interpolated `${{ inputs.tag }}` into a
`run:` block, where Actions substitutes text *before* the shell parses it: a tag
containing `"`, `;` or `$( )` escaped the quoting and ran arbitrary commands on the
runner with `contents: write`. The value now arrives via `env`, plus an anchored
whitelist and a line-count check.

**A stale instruction cache on the inline hook.** `zram_list` fills its trampoline
with ordinary stores into an executable vmalloc page; on arm64 the icache and dcache
are not coherent, and `aarch64_insn_patch_text_nosync` only cleans the one target
instruction, never the trampoline. Another CPU branching there could fetch stale
bytes. `flush_icache_range()` now runs over the trampoline before the entry is
patched.

**Corrupted diagnostic strings.** Two messages in `zram_list_main.c` still contained
a mangled `'+ BS + 'n` where `\n` belonged (leftover from an earlier scripted
edit); they printed that literal instead of a newline.

### Changed

**Package names carry the version.** Artifacts are now
`zram-lkm-<version>-arm64.zip`, `zram-lkm-<version>-<kmi>-arm64.zip` and
`source-<version>.tar.gz` — previously every download was named identically and you
could not tell which build you had. The version is read from `module.prop`, so a
release cannot silently produce the previous version's filenames.

## v0.1.4

`versionCode` 20261119.

### Fixed

**Runtime symbol resolution for `842`, `lz4hc`, `zstdn`.** Vendor kernels may
retain a function in `kallsyms` without exporting it; static references then
fail with `Unknown symbol` at `insmod`. Addresses are now resolved at init via a
kprobe on `kallsyms_lookup_name()` (`extra/compat/zram_symres.h`), and calls go
through function pointers marked `__nocfi` (`CONFIG_CFI_CLANG` rejects
unannotated indirect calls).

Modules now load on kernels that never exported these symbols.

**`uninstall.sh` message.** Now states that registered algorithms remain active
until the next reboot.

### Added

- `scripts/gen_symproto.py` — generates pointer prototypes from the running
  kernel's BTF; also reports which symbols a built `.ko` requires but the kernel
  does not export.
- Action button output lists the specific missing symbols for the current kernel.
- Japanese translation: 26/48 → 48/48 strings; `scripts/check-i18n.sh` wired into
  CI and fails on drift.

### Changed

- Loader skips modules for algorithms the kernel already provides.
- `post-fs-data` script: removed per-line process creation overhead (`printf` is
  an external binary on Android; the previous implementation forked three times
  per log line).

### Performance

| Condition | Before | After |
|---|---|---|
| Kernel supplies the algorithms | 1013 ms, 7 modules | 701 ms, 2 modules |
| Kernel lacks them | 1013 ms, 7 modules | 906 ms, 7 modules |

Per-module load cost 60–110 ms and 20–24 KB resident. Runtime throughput is
within the ±1.5% noise floor measured against a kernel with the codecs built in
(same device, alternating runs).

### Known issues

- A vendor kernel that registers its own `842` at `cra_priority 100` prevents the
  module's copy from being selected: it loads and registers but does not take
  over. Verify with `grep -A3 'name *: 842' /proc/crypto`.

## v0.1.0 — first tagged preview

`versionCode` 20261115.

Module packaging and installation were reworked; the algorithms themselves are
unchanged (still lz4k / lz4kd / lz4k_oplus / lz4hc / 842, plus zram_list).

- **`.ko` files no longer go into `system/lib/modules/`.** KernelSU only mounts
  `system/` when a metamodule is installed, so that layout silently assumed
  something the user may not have: without the metamodule, installing the zip
  did nothing at all. They now live in the module's own `ko/` directory and
  `post-fs-data.sh` insmods them from there.
- **CI and release are decoupled.** `ci.yml` only builds and leaves artifacts;
  `release.yml` runs only on a tag and forces `--prerelease`. A green CI run can
  no longer push an unverified build to users.
- Module layout follows the KernelSU convention: `MODDIR=${0%/*}`, no
  `set_perm*`, and a new `action.sh`.
- **The combined package loaded modules built for the wrong KMI.**
  `post-fs-data.sh` used to "insmod whatever is in `ko/`". That is fine for a
  single-KMI package, but the combined package carries 5 algorithms × 7 KMIs =
  35 `.ko` files and would try each one, including builds for other kernel
  versions. The KMI filter was dropped when the layout changed; it is back in
  the script, deriving the KMI from the kernel major version first and loading
  only the matching set.
- Fixed `842` failing to load: `module_param_named` sat in a header included by
  two translation units, producing two sysfs parameters with the same name, so
  the module failed with `-EEXIST` before init ever ran.
- **`zram_list` ate names out of the list.** The in-place filter wrote back with
  `scnprintf`, which appends a `\0` that lands exactly on the first byte of the
  next token — observed turning `lzo-rle` into an empty string. It now moves
  bytes and appends the terminator once at the end.
- Fixed `zram_list` only adding its own five names: the vendor's `zstdp` is
  registered but was equally invisible, and is now included. Conversely,
  `zstdn` / `zstdn_o` in the vendor's `backends[]` are not registered at all,
  so they are now filtered out instead of inviting users to pick an algorithm
  that does not exist.

## v0.1.3 — two upstream 842 decompression overflow fixes

`versionCode` 20261118. **Security fix, upgrade recommended.**

Auditing the vendored 842 codec showed the 6.1 copy is missing two upstream
fixes, and both defects land **exactly on the reason this module exists** — the
zram compression write-back path.

**1. index / short-data output overflow** (upstream `38ed7182f349`)

```c
if (size > p->olen)      // absent in our copy
    return -ENOSPC;
memcpy(p->out, &p->ostart[offset], size);
p->olen -= size;
```

The indexed copy writes 2/4/8 bytes and short-data writes up to 7, and neither
checks the caller's capacity. After writing past an undersized destination
buffer, `p->olen` is **unsigned** and underflows to a huge value, so every later
`olen` bounds check in the stream is defeated and the overrun continues. The
upstream commit notes it is reachable by tampering with compressed data on the
zram backing device; a KASAN kernel reports `vmalloc-out-of-bounds` in
`__do_index()` / `sw842_decompress()`.

**2. repeat template missing a full history block** (upstream `deb631649882`)

```c
if (p.out == out)              // old: only refuse when nothing was output
if (p.out - p.ostart < 8)      // new: require at least one full 8-byte block
```

repeat copies the preceding 8-byte output block. Short-data can produce as few
as 1–7 bytes, and an immediately following repeat then reads from **before the
start** of the output buffer — faulting depending on the mapping, or pulling
adjacent kernel memory into the decompressed result.

Both are applied locally and verified line by line against upstream master.
**Kernels 6.15 and earlier do not have these fixes**; only mainline does.

`CONFIG_CRYPTO_USER` is off on this device, so `AF_ALG` is unavailable and an
unprivileged process cannot feed data directly; the zram write-back path and
devices with `AF_ALG` enabled are still affected, so they are patched anyway.

## v0.1.2 — zstdn / zstdn_o added

`versionCode` 20261117.

These two names are OPPO/OnePlus house algorithms that `zram_list` had been
filtering out as "registered nowhere, dead entries". OnePlus 15 (sm8850) source
proves they are real: `vendor/oplus/kernel/mm/zstd_o/`, where `crypto_zstd.c`
registers `zstdn_o`, the comment says `replace zstdn -> zstdn_o`, and the only
difference from stock zstd is one line:

```c
#define ZSTD_DEF_LEVEL	1
```

Stock zstd runs level 3; this runs level 1 — compression ratio traded for
speed, which is the right trade on a swap device.

OPPO compiles the whole zstd stack (27 files) into their own module because they
build out of tree. This project does what it does for `lz4hc`: the kernel
already has the zstd codec built in and exports the one-shot API
(`zstd_get_params` / `zstd_cctx_workspace_bound` / `zstd_init_cctx` /
`zstd_compress_cctx` and the dctx counterparts), so only registration is needed
here, about 500 lines.

Both `zstdn` and `zstdn_o` are registered, because OPPO's own list
(`backends[]` says `zstdn`) and its registration (the module registers
`zstdn_o`) disagree, and either firmware may want either name.

Measured (32 MB mixed sample, this device, android14-6.1):

| Algorithm | Ratio | Time |
|---|---|---|
| zstdn | 1.96x | — |
| zstdn_o | 1.96x | 116ms |

After loading, `comp_algorithm` becomes:

```
lzo lzo-rle lz4 zstd lz4k zstdn zstdn_o [lz4k_oplus] lz4kd lz4hc 842
```

The vendor's two dead entries are now real algorithms.

## v0.1.1 — zram_list ships and autostarts

`versionCode` 20261116.

`zram_list` had been excluded from the package on the grounds that it "rewrites
kernel text and is unverified". It has since been verified repeatedly by hand
(it hooks a single function, `zcomp_available_show`, and gives up silently on
failure), and **not loading it means the algorithms this module provides never
appear in any UI that reads `comp_algorithm`** — including Scene, whose APK
contains no hardcoded compressor names and takes the list entirely from
`/sys/block/zram0/comp_algorithm`.

So:

- `zram_list` now ships and autostarts, in both the combined and single-KMI
  packages
- Loading no longer requires "zram already up": if it is missing it retries
  every 3 seconds for about a minute (module load order is not guaranteed, and
  giving up after one attempt used to mean a permanent failure when loading
  happened too early at boot)

Measured: after loading, `comp_algorithm` goes from
`lzo lzo-rle lz4 zstd lz4k zstdn zstdn_o [lz4k_oplus]`
to
`lzo lzo-rle lz4 zstd lz4k [lz4k_oplus] lz4kd lz4hc 842` —
the module's algorithms appear, and the vendor's unregistered `zstdn`/`zstdn_o`
are filtered out.