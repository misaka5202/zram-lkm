# 运行期符号解析

## 厂商没导出的符号

有些厂商内核把函数留在 `kallsyms` 里，却没有导出。模块静态引用这种符号会
直接 `Unknown symbol` 装不上 —— 哪怕代码本体就在镜像里。

在 Qualcomm `SM7675 / 6.1.138` 上，六个算法模块里有三个是这种情况：

| 模块 | 运行时需要解析的符号 |
|---|---|
| `842` | `crypto_register_scomp`、`crypto_unregister_scomp` |
| `lz4hc` | 上面两个，加 `LZ4_compress_HC`、`LZ4_decompress_safe` |
| `zstdn` | 上面两个，加十个 `zstd_*()` 入口 |

做法改成 init 时解析地址。`extra/compat/zram_symres.h` 是这件事的唯一入口，
而且只走 kprobe：先用一个 kprobe 取到 `kallsyms_lookup_name()`，其余符号全部
经它查。这一步失败、或者某个名字查回来是 0，就退回用本模块自己的 kprobe 直接
探这个名字 —— 厂商 zram 通常是可加载模块，有些目标只存在于 `zram.ko` 的符号表
里，而不在 vmlinux。现在已经没有扫 kallsyms 表的路径了。调用走函数指针，凡是
这样调用的函数都标了 `__nocfi` —— `CONFIG_CFI_CLANG` 会校验间接调用目标，
不标就被拒。

剩下的唯一硬链接依赖是 `register_kprobe`（`EXPORT_SYMBOL_GPL`），所有
`CONFIG_KPROBES=y` 的内核都导出它。

**代价是什么。** 查找只在 `insmod` 时做一次。实测加载耗时跟符号数量无关：
`lz4k`（0 个）、`lz4hc`（4 个）、`zstdn`（12 个）都落在 50–90 ms 这一档，
那是模块加载器本身的成本。运行期唯一的差别是每次编解码调用多一层间接跳转，
而且只在 `lz4hc` 和 `zstdn` 上 —— `842` 自带编解码器，热路径一次都没有。

### 和「内核内置」版本的实测对比

「每次调用多一层间接跳转」只是推理。下面是实测：刷了一颗把这些算法全部编进
内核的 6.1，于是同一台设备上同一个算法存在两份 —— 一份是内核代码直接调用，
一份是模块经解析出来的指针调用。

Redmi Pad `2410CRP4CG` / `SM7675` / `6.1.138-android14-11-g5929004f86ffc-…-4k`。
60 MB 真实 `.so`，每个样本新建一个 zram 设备，取 9–13 个样本的中位数，原生和
模块交替测量以抵消漂移：

| 算法 | 内核内置 | 模块 | 差 |
|---|---|---|---|
| `lz4hc` | 574 ms | 568 ms | −1.0% |
| `lz4k` | 207 ms | 215 ms | +3.9% |
| `lz4kd` | 206 ms | 200 ms | −2.9% |
| `lz4k_oplus` | 233 ms | 236 ms | +1.3% |
| `lzo` —— 对照组，两行都是内核代码 | 228 ms | 229 ms | +0.4% |
| `zstd` —— 对照组 | 533 ms | 525 ms | −1.5% |
| `842` —— 对照组，模块那份永远选不上 | 839 ms | 841 ms | +0.2% |

三个对照组在物理上不可能有差别，它们把噪声底定在 ±1.5%。单个样本的离散度是
3–10%，九个样本的中位数差 4% 算不上信号；而且四个算法的正负号在来回翻 ——
这就是「没有差别」的样子。两种配置下压缩后字节数完全相同（lz4hc 都是
38,095,631），说明跑的确实是同一份编解码器。

**一条测量教训，代价是一个小时。** 第一轮测出来 `lz4hc` 模块版慢 5%，而且三趟
都稳定复现。那是错的：`insmod` 之后的第一个样本必然偏慢 —— 模块的代码段刚映射
进来，i-cache 和分支预测器都是冷的。先热身一次、把这个样本丢掉，差距就完全
消失了。**交替测量救不了这个**，因为冷样本是跟着每一次 `insmod` 走的。

### 如果内核本来就有这些算法

模块注册的算法名和内核完全一样，最后 `zram` 用哪一份取决于 `cra_priority`：

| 算法 | 优先级 | 谁生效 |
|---|---|---|
| `lz4k` `lz4kd` `lz4k_oplus` `lz4hc` | 内核 0，模块 0 | 后注册的那份 —— 也就是 `insmod` 之后的模块。两边同一份编解码器 |
| `842` | **内核 100**，模块 0 | 永远是内核。模块装上、注册成功，然后一次都不会被调用 |
| `zstdn` `zstdn_o` | OPPO 私有，一般内核都没有 | 只有模块这一个来源 |

`842` 这条是实测的：在上面那颗内核上让一个 zram 设备用着 `842`，模块引用计数
仍然是 0，`rmmod` 直接成功。它无害 —— 模块就在那儿挂着 —— 但如果有人以为装上
就能接管，那是不会发生的。把模块的 `cra_priority` 抬到内核之上可以翻过来；
不过两边跑的是同一份 `lib/842`，翻过来也没有意义。

实际结论：**在一颗把十个算法全部编进去的内核上，这个模块唯一还提供的是
`zstdn` / `zstdn_o`**。其余的只是重复，不快也不慢。

**前提是什么。** 需要 `CONFIG_KALLSYMS_ALL`。如果函数在内核里压根不存在，
什么办法都没有；模块会在 init 失败并报出是哪个符号。

**怎么看自己的内核缺什么。** 构建时会把每个模块的未定义符号写进
`ko/symcheck-<kmi>.txt`；「操作」按钮拿它比对 `/proc/kallsyms` 里的
`__ksymtab_` 条目，直接列出本内核没导出的那几个 —— 报 issue 时能说清缺什么，
而不是只贴一句 `Unknown symbol`。

**指针类型从哪来。** `extra/compat/zram_symproto.h` 由
`scripts/gen_symproto.py` 从内核自己的 BTF 生成 —— 那是运行中镜像对自己类型的
描述，不是谁手打的签名：

```sh
python3 scripts/gen_symproto.py --btf vmlinux.btf \
    --symbols crypto_register_scomp crypto_unregister_scomp \
              LZ4_compress_HC LZ4_decompress_safe \
    --out extra/compat/zram_symproto.h
```

`--from-ko` 反过来，从编译好的模块推它需要哪些符号；`--verify` 重新生成并与
已提交的头逐字节比对 —— 换一台陌生设备时用它确认，不用改任何代码。
`zstdn` 保持 `typeof(&f)`：那十个函数 `<linux/zstd.h>` 已经声明了，`typeof`
不可能和声明漂移；生成的头只覆盖没有包含对应头文件的那些符号。

### `zram_list` 与被它搬走的那条指令

`zram_list` 面对的是另一种问题：内核什么都不缺，但
`/sys/block/zramN/comp_algorithm` 只列出 `zcomp_available_show()` 在 zram 的
`backends[]` 里找得到的东西，所以「注册了、但不在这个数组里」的算法永远不会
出现。本模块 inline hook `zcomp_available_show()`，自己把这几个名字补上。

这意味着要改写函数的第一条指令，并让被搬走的那条从 trampoline 里执行。
**PC-relative 的第一条指令会重定位，而不是拒挂：**

| 被搬走的指令 | 可达范围 |
|---|---|
| `ADR` | ±1 MB |
| `ADRP` | ±4 GB |
| `LDR` 字面量、`PRFM` | ±1 MB |
| `B`、`BL` | ±128 MB |
| `CBZ`、`CBNZ` | ±1 MB |
| `TBZ`、`TBNZ` | ±32 KB |

其余情况 —— 或者重定位后立即数已经放不下 —— 仍然是拒挂并在 dmesg 里说明，
不去猜。

**为什么必须这样。** `android16-6.12` 的 `zcomp_available_show()` 第一句就是
`ADRP`：`backends[]` 从 `const char *` 的数组变成了 `const struct zcomp_ops *`
的数组。原来那条「PC-relative 一律拒挂」的规则，让所有 6.12 内核上都挂不上。
重定位的算术用 LLVM 的 aarch64 汇编器对过 38 组用例：上表每一种形式、正负
立即数、越界拒绝，以及一次与位置无关的直通。

**为什么读 `comp_algorithm` 又变快了。** `crypto_has_comp()` 最后会走
`request_module()`，所以缓存之前每读一次这个文件都要 fork 十几次 modprobe、
等 usermode helper 返回 —— 而 Scene 这类工具会反复轮询它。`zram_list` 把结果
缓存进 24 个槽位、TTL 2 秒，过期就不再返回；正是这个 TTL 让开机之后才
`insmod` 的算法仍能在两秒内出现。

