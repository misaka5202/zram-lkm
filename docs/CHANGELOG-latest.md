## v0.2.0 - 2026-12-20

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

---

## v0.2.0 - 2026-12-20

`versionCode` 20261220。

### 新增

**CI 里的功能性 QEMU 矩阵。** 现在每次 push 和 PR 都会构建全部 7 个 KMI，
并逐个在 QEMU 里启动（`qemu.yml`）：压缩算法在 legacy `comp` 与
`scomp`/`acomp` 两种接口上的往返、每个算法的 zram 端到端读写、带 guard 字节的
畸形输入 fuzz、4 线程压力、3 轮加载/卸载、卸载竞态检查，以及可选的跨 KMI
改写测试。5.10 的 CFI/BTI 崩溃、旧版 zstd 接口问题和 `zram_list` 卸载
use-after-free 都是在这里发现并修掉的。

### 变更

- **只发一个 zip。** 不再提供按 KMI 拆分的包；合并包
  `zram-lkm-<版本>-arm64.zip` 按 `uname -r` 选。
- **安装期按 KMI 分包。** `customize.sh` 只保留匹配 KMI 的 `.ko` 和
  `symcheck` 清单，安装后的模块是一个 KMI 的体积，而不是七个。
- 模块脚本注释全部改为英文。
- 删除 842 的调试统计和 `pr_debug` 输出。

### 修复

- `zstdn` 在 5.10/5.15 上改用原始 `ZSTD_*` 接口，能正常编译。
- `lz4k_oplus` 不再声明与语句混写（旧内核带 `-Werror`）。
- 5.10/5.15 上 `zr_lookup`、`lz4hc`、`zstdn`、`zram_list` 运行期解析调用的
  CFI 检查。
- `zram_list` 的 trampoline 改用直接分支返回以通过 BTI 检查；6.10+ 解析
  `__vmalloc_node_range_noprof`；挂钩后持有自身模块引用，不能再被卸载成
  use-after-free。
