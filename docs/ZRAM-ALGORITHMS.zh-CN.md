# zram 到底有多少种压缩算法？

[English](ZRAM-ALGORITHMS.md)

一句话：**crypto API 认识多少个，就有多少个** —— zram 自己没有强制名单。

## 为什么没有固定数字

`drivers/block/zram/zcomp.c`：

```c
bool zcomp_available_algorithm(const char *comp)
{
	return crypto_has_comp(comp, 0, 0) == 1;
}
```

整个校验就这一句。往 `/sys/block/zramN/comp_algorithm` 写名字时，zram 只是
问 crypto API「有没有注册这个 compression 算法」，有就接受。

同文件里的 `backends[]` 数组很容易被当成白名单：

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

它只被 `zcomp_available_show()` 读，作用是打印 `comp_algorithm` 的内容并用
方括号标出当前算法。不在这张表里的算法**照样能用**，只是永远不出现在那个
文件里——本项目提供的每一个算法都是这种情况。`deflate` 在很多厂商内核里是
开着的，却也从不显示，原因相同。

## 上游自带的 7 个

`crypto/` 下 zram 能用的 `cra_name` 共七个：

| # | `cra_name` | `cra_driver_name` | 配置开关 |
|---|---|---|---|
| 1 | `842` | `842-generic` | `CONFIG_CRYPTO_842` |
| 2 | `deflate` | `deflate-generic` | `CONFIG_CRYPTO_DEFLATE` |
| 3 | `lz4` | `lz4-generic` | `CONFIG_CRYPTO_LZ4` |
| 4 | `lz4hc` | `lz4hc-generic` | `CONFIG_CRYPTO_LZ4HC` |
| 5 | `lzo` | `lzo-generic` | `CONFIG_CRYPTO_LZO` |
| 6 | `lzo-rle` | `lzo-rle-generic` | `CONFIG_CRYPTO_LZO` |
| 7 | `zstd` | `zstd-generic` | `CONFIG_CRYPTO_ZSTD` |

除此之外要么是树外编解码器（lz4k 系列，以及几十种厂商变体），要么还没人包过。

## 本项目新增的

| 模块 | 算法名 | 需要内核导出编解码器吗 |
|---|---|---|
| `lz4k` | `lz4k` | 不需要，编解码器编进模块里 |
| `lz4kd` | `lz4kd` | 不需要，同上 |
| `lz4k_oplus` | `lz4k_oplus` | 不需要，同上 |
| `lz4hc` | `lz4hc` | 需要，复用 `LZ4_compress_HC` / `LZ4_decompress_safe` |
| `842` | `842` | 不需要，编解码器根本没编进来，模块自带 lib/842 |
| `zstdn` / `zstdn_o` | `zstdn`、`zstdn_o` | 需要，复用内核导出的 zstd 单遍 API，level 1 |

`lz4hc` 是有意思的那个。厂商内核通常把 LZ4HC 编解码器编进去
（`CONFIG_LZ4HC_COMPRESS=y`），却把 crypto 注册那一层裁掉
（`# CONFIG_CRYPTO_LZ4HC is not set`），因为 GKI ABI 检查卡的正是注册。
而那两个编解码函数是 `EXPORT_SYMBOL` 的，所以模块只需要注册一个
`crypto_alg`——不用搬编解码器，几十行代码，产物几百 KB 而不是几 MB。

这和 user namespace 是同一个局面：**实现体已经在核心里，被编掉的只是把它
公布出来的那层胶水。**

## 内核本来就有这些算法时

有些内核把这几个全编进去了，于是同名实现并存，crypto 核心按 `cra_priority`
挑一个用：

- `lz4k`、`lz4kd`、`lz4k_oplus`、`lz4hc` —— 两边都是 0，后注册的赢，所以
  `insmod` 之后用的是模块那份。反正同一份编解码器。
- `842` —— 部分厂商内核把它注册成 **priority 100**。模块那份（0）就永远选不上：
  装上、注册成功、然后什么都不做。判断方法：
  `grep -A3 'name *: 842' /proc/crypto` 看两边的优先级。
- `zstdn` / `zstdn_o` 是 OPPO 私有的，内核一般没有，那里模块是唯一来源。

README 里有同一台设备上「内核内置 vs 模块」的实测对比：差别没有超出测量噪声。

自己复测的话有一条坑：`insmod` 之后的第一个样本必然偏慢，因为模块的代码段刚
映射进来是冷的。先热身一次把这个样本丢掉，否则会凭空得出「模块慢 5%」。
交替测量救不了这个 —— 冷样本是跟着每次 `insmod` 走的。

## 怎么查自己的设备

```sh
# 内核到底暴露了哪些
grep -E 'name|driver' /proc/crypto | grep -i comp

# 更直接：拿名字去试
echo lz4hc > /sys/block/zram0/comp_algorithm && echo 可以用
```

`/proc/crypto` 列出所有已注册的变换及其类型，zram 候选是 `type : compression`
的那些；6.6 及以后压缩算法按 `CRYPTO_ALG_TYPE_SCOMPRESS` 注册，打出来是
`type : scomp`，同样算候选。

## 该选哪个

压缩率和速度取决于设备和负载，所以本项目给的是 `scripts/zram-bench.sh`，
而不是一张拍脑袋的对比表。README 里有一轮带出处、也带抖动范围的实测 —— 那
适合拿来估量级，不适合拿来排名次，见
[选择算法](../README.zh-CN.md#选择算法)。

ARM64 上大致从快到高压缩率：`lz4` → `lz4k` → `lz4hc`（`lz4hc_level` 3-16）
→ `zstd`。`lzo-rle` 的压缩率接近 `lz4k`、CPU 更低。页之间相似度高时
（zram swap 的常见情况）值得试 `lz4kd` 和 `lz4k_oplus`。

## 怎么让它们出现在列表里

上面这些都能用，但 `comp_algorithm` 一个都没印出来。那个文件来自
`zcomp_available_show()` 遍历编进 zram.ko 的 `static const char * const
backends[]` 数组——编译期就定死了。模块随便注册多少算法，列表都不会变，而用户
恰恰把那个列表当成「我能选什么」的答案。

`zram_list.ko` 不改数据，改的是这个视图：把生成已发布视图的那个函数重定向掉。

- `zcomp_available_show()` 是 zram.ko 的全局符号，只被 `comp_algorithm` 的
  sysfs show 处理函数调用，钩一个函数就覆盖所有 zram 设备。
- 钩法是往首条指令上写一个 4 字节的 `b`；被搬走的指令和一个绝对跳转放在紧邻
  目标分配的页里。不能直接跳到模块：VA_BITS=39 时通用 vmalloc 区离内核 text
  几十 GB（本机实测约 95GB），而 `b` 只够 ±128MB。
- 替换函数先经 trampoline 调原函数拿到内核自己的列表，再追加 `zl_candidates[]`
  里 `crypto_has_comp()` 认可的名字（`lz4k`、`lz4kd`、`lz4k_oplus`、`lz4hc`、
  `842`、`zstdp`、`zstdn`、`zstdn_o`）——问的就是 zram 自己问的那个问题，所以
  没有硬编码「哪些模块已加载」。

### 搬走的那条指令要重定位

首条指令不是照抄，而是重定位：trampoline 在另一个地址，PC 相对指令搬过去就会
算出错误目标。支持的编码与量程：`ADR` ±1MB、`ADRP` ±4GB（按页缩放）、
`LDR`-literal / `PRFM` ±1MB、`B` / `BL` ±128MB、`CBZ` / `CBNZ` ±1MB、
`TBZ` / `TBNZ` ±32KB。其余编码，或重定位后立即数已经装不下，模块就直接拒绝
挂钩，绝不猜——错的 trampoline 是往运行中的内核 text 里写垃圾。

`ADRP` 不是边角情况：android16-6.12 的 `zcomp_available_show()` 开头就是一条
`ADRP`，因为 `backends[]` 从 `const char *` 数组变成了
`const struct zcomp_ops *` 数组。在支持重定位之前，这等于所有 6.12 内核都钩不上。

### `crypto_has_comp()` 结果缓存

`crypto_has_comp()` 末尾是 `request_module()`，所以每次未命中都要 fork modprobe
并等 usermode helper——读一次 `comp_algorithm` 就会发生十几次，而 Scene 这类工具
是轮询读这个文件的。结果缓存在 24 个槽位里，TTL 2 秒：连续读不再 fork，TTL 又短
到开机后才 load 的算法下一次读就能自己冒出来。

### 诊断

每一种拒绝和失败都会往 dmesg 打一行（符号没解析到 / 附近找不到可执行页 / 首条
指令搬不了 / patch 失败）。`post-fs-data.sh` 会把 `zram_list` 的那几行抄进
`/data/adb/modules/zram_lkm/zram_lkm.log`，`action.sh` 也会以
`zram_list hook status` 为标题打印出来——「装上了但列表没变」不用再翻内核日志。

**随模块包发布，开机自动加载。** 触发条件是：某个算法模块加载成功，或者内核自己
就带着候选名字（`lz4k lz4kd lz4k_oplus lz4hc 842 zstdp zstdn zstdn_o`）之一、但
`comp_algorithm` 没列它——后一种机器一个模块都不用装，只需要改视图，以前却是
什么都不做。读 `/sys/block/zram0/comp_algorithm` 做算法选择器的工具（例如 Scene，
它的 APK 里没有任何硬编码压缩算法名，完全解析这个文件）因此也能看到模块提供的
算法。

如果加载时 zram 还没起来，它会每 3 秒重试，最多约一分钟，而不是一次放弃（模块
加载顺序不保证）。挂钩失败时它不干扰任何东西，文件保持原样。`rmmod zram_list`
会恢复原始字节。
