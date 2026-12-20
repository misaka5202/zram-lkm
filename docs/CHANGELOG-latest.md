## v0.2.0

`versionCode` 20261220。

- CI 增加全 7 个 KMI 的 QEMU 功能矩阵：压缩往返（comp/acomp）、zram 端到端、fuzz、并发压力、循环加载/卸载、卸载竞态与可选的跨 KMI 测试。
- 发布只保留一个合并 zip，按 `uname -r` 选模块。
- 修复 5.10/5.15 的 CFI/BTI 崩溃、旧版 zstd 接口、`lz4k_oplus` 编译错误；`zram_list` 挂钩后不可卸载，避免 use-after-free。
- 删除 842 调试统计，模块注释改为英文。

完整说明见 [docs/CHANGELOG.zh-CN.md](https://github.com/misaka5202/zram-lkm/blob/main/docs/CHANGELOG.zh-CN.md)。
