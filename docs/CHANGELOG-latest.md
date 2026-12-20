## v0.2.0

`versionCode` 20261220.

### English

- CI adds a functional QEMU matrix across all 7 KMIs: compressor round-trip (`comp`/`acomp`), zram end-to-end, fuzzing, concurrency stress, load/unload cycles, an unload race check and an optional cross-KMI test.
- Releases ship a single combined zip that picks the matching build from `uname -r`; `customize.sh` keeps only the matching KMI's `.ko` and `symcheck` at install time, cutting the installed module to one KMI's size.
- Fixes 5.10/5.15 CFI checks and BTI compatibility, old zstd API usage and `lz4k_oplus` build errors; `zram_list` pins its own module once hooked so it cannot be unloaded into a use-after-free.
- 842 debug statistics removed; module script comments are English.

Full details: [docs/CHANGELOG.md](https://github.com/misaka5202/zram-lkm/blob/main/docs/CHANGELOG.md).

### 中文

- CI 增加全 7 个 KMI 的 QEMU 功能矩阵：压缩往返（`comp`/`acomp`）、zram 端到端、fuzz、并发压力、循环加载/卸载、卸载竞态与可选的跨 KMI 测试。
- 发布只保留一个合并 zip，按 `uname -r` 选模块；`customize.sh` 在安装时只保留匹配 KMI 的 `.ko` 和 `symcheck`，安装后体积降到单个 KMI。
- 修复 5.10/5.15 的 CFI 检查与 BTI 兼容问题、旧版 zstd 接口调用、`lz4k_oplus` 编译错误；`zram_list` 挂钩后持有自身模块引用，不能再被卸载成 use-after-free。
- 删除 842 调试统计，模块脚本注释改为英文。

完整说明见 [docs/CHANGELOG.zh-CN.md](https://github.com/misaka5202/zram-lkm/blob/main/docs/CHANGELOG.zh-CN.md)。
