## v0.1.7

`versionCode` 20261207。

### 变更

**移除 vendored 的 KallRecon 引擎。** `extra/kallrecon/` 已删除，四个 Makefile
不再链接它。上一版（v0.1.6）的这次集成其实从未生效：引擎的就绪检查永远过不了
——它依赖的旧式表扫描器默认就被编译掉了——所以每次符号解析本来就已经退回
kprobe，引擎只给每个模块多加了约 40 KB 和两个模块重定位。现在
`extra/compat/zram_symres.h` 的解析只走 kprobe：一个 kprobe 拿到
`kallsyms_lookup_name`，其余符号经它解析；拿不到、或它对某个符号返回 0，就用
自己的 kprobe 直接探测那个符号（厂商 zram 常是可加载模块，目标符号在那份符号表
里）。不再遍历 kallsyms 表，`register_kprobe` 是唯一的硬链接期依赖。

**`zram_list` 会重定位被顶掉的首条指令。** 以前遇到 PC 相对指令就拒绝挂钩，
现在支持 `ADR` ±1MB、`ADRP` ±4GB、`LDR`-literal / `PRFM` ±1MB、`B` / `BL`
±128MB、`CBZ` / `CBNZ` ±1MB、`TBZ` / `TBNZ` ±32KB；其余编码或装不下的立即数
仍然拒绝挂钩而不是猜。android16-6.12 的 `zcomp_available_show()` 开头就是
`ADRP`（`backends[]` 从 `const char *` 变成了 `const struct zcomp_ops *`），
按旧规则所有 6.12 内核都钩不上。

**`crypto_has_comp()` 结果缓存。** 它末尾是 `request_module()`，以前每读一次
`comp_algorithm`（Scene 这类工具会轮询）都要 fork 十几次 modprobe。现在缓存 24
个槽位、TTL 2 秒，开机后才加载的算法照样能出现。

### 修复

- `zram_list` 以前只在算法模块真的加载成功时才装；内核自带 `lz4k` 却没列进
  `comp_algorithm` 的机器什么都没得到。现在内核自己提供候选名字而列表没列它时
  也会加载。
- `action.sh` 的 `/proc/crypto` 列表补上 `scomp`：6.6+ 的压缩算法按
  `CRYPTO_ALG_TYPE_SCOMPRESS` 注册，只过滤 `compression` 会让它们看起来没注册。

### 新增

- `post-fs-data.sh` 把 `zram_list` 的 dmesg 行抄进
  `/data/adb/modules/zram_lkm/zram_lkm.log`，日志末尾写一行带时间戳的
  `=== done YYYY-MM-DD HH:MM:SS ===`：有 `done` 是开机慢，重启后没有就是崩在
  中间。
- `action.sh` 新增 `=== zram_list hook status (dmesg) ===` 段落。
- 开机日志能活过它记录的那次崩溃：上一轮日志改名成 `zram_lkm.log.old` 而不是被
  截断；开机时把 pstore 里的 console（`console-ramoops-0`，老内核
  `/proc/last_kmsg`）存成 `last-pstore.log` 并摘进日志的
  `--- previous boot (...) ---` 一节；每次 `insmod` 前 `sync`，让崩溃前的行真正
  落盘（panic 不回冲 page cache）。报障只要 `uname -r` + 这三个文件。

### 验证

重定位算术对照 LLVM 的 aarch64 汇编器验证 38 个用例：每种支持的编码、正负立即数、
越界拒绝，以及一个与位置无关的直通用例。

---

完整记录见 [CHANGELOG.md](CHANGELOG.md)。
