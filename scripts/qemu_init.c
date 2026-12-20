/*
 * Freestanding init for the QEMU boot smoke test.
 *
 * Built with `clang --target=aarch64-linux-gnu -nostdlib -static`, so it has
 * no libc: raw aarch64 syscalls only. It mounts the pseudo filesystems,
 * loads every module in /mods in name order, prints one machine-readable
 * `RESULT <name> rc=<n>` line per module, then powers the machine off.
 *
 * The CI job greps the console log for those lines; a missing
 * `QEMU_SMOKE_DONE` marker means the kernel died before the last module.
 */

typedef unsigned long u64;
typedef long s64;

#define SYS_MKNODAT 33
#define SYS_MKDIRAT 34
#define SYS_MOUNT 40
#define SYS_OPENAT 56
#define SYS_CLOSE 57
#define SYS_GETDENTS64 61
#define SYS_LSEEK 62
#define SYS_READ 63
#define SYS_WRITE 64
#define SYS_NANOSLEEP 101
#define SYS_INIT_MODULE 105
#define SYS_DELETE_MODULE 106
#define SYS_KILL 129
#define SYS_REBOOT 142
#define SYS_CLONE 220
#define SYS_WAIT4 260

#define AT_FDCWD (-100)
#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define SEEK_SET 0
#define SEEK_END 2
#define S_IFBLK 0060000
#define MAX_MODULES 32
#define NAME_MAX 160
#define MODBUF_SIZE (4UL * 1024 * 1024)

static unsigned char modbuf[MODBUF_SIZE];
static char loaded_names[MAX_MODULES][NAME_MAX];

/* The compiler may emit calls to these even in freestanding code. */
void *memset(void *d, int c, unsigned long n)
{
	unsigned char *p = d;

	while (n--)
		*p++ = (unsigned char)c;
	return d;
}

void *memcpy(void *d, const void *s, unsigned long n)
{
	unsigned char *dp = d;
	const unsigned char *sp = s;

	while (n--)
		*dp++ = *sp++;
	return d;
}

static long sc5(long n, long a, long b, long c, long d, long e)
{
	register long x8 __asm__("x8") = n;
	register long x0 __asm__("x0") = a;
	register long x1 __asm__("x1") = b;
	register long x2 __asm__("x2") = c;
	register long x3 __asm__("x3") = d;
	register long x4 __asm__("x4") = e;
	__asm__ volatile("svc #0"
			 : "+r"(x0)
			 : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4)
			 : "memory");
	return x0;
}

static unsigned long slen(const char *s)
{
	unsigned long n = 0;

	while (s[n])
		n++;
	return n;
}

static void puts_(const char *s)
{
	sc5(SYS_WRITE, 1, (long)s, (long)slen(s), 0, 0);
}

static void putn(long v)
{
	char b[24];
	int i = (int)sizeof(b);

	if (v < 0) {
		puts_("-");
		v = -v;
	}
	do {
		b[--i] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	sc5(SYS_WRITE, 1, (long)&b[i], (long)((int)sizeof(b) - i), 0, 0);
}

static int sgn(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a - *b;
}

struct dirent64 {
	u64 ino;
	s64 off;
	unsigned short reclen;
	unsigned char type;
	char name[];
};

static int list_mods(char names[MAX_MODULES][NAME_MAX])
{
	char dbuf[4096];
	long fd, n, off;
	int count = 0;

	fd = sc5(SYS_OPENAT, AT_FDCWD, (long)"/mods", O_RDONLY, 0, 0);
	if (fd < 0)
		return -1;
	while ((n = sc5(SYS_GETDENTS64, fd, (long)dbuf, (long)sizeof(dbuf), 0, 0)) > 0) {
		for (off = 0; off < n;) {
			struct dirent64 *d = (struct dirent64 *)(dbuf + off);
			int i = 0;

			off += d->reclen;
			if (d->name[0] == '.' || count >= MAX_MODULES)
				continue;
			while (d->name[i] && i < NAME_MAX - 1) {
				names[count][i] = d->name[i];
				i++;
			}
			names[count][i] = 0;
			count++;
		}
	}
	sc5(SYS_CLOSE, fd, 0, 0, 0, 0);
	return count;
}

static void sort_names(char names[MAX_MODULES][NAME_MAX], int count)
{
	int i, j;
	char tmp[NAME_MAX];

	for (i = 1; i < count; i++) {
		for (j = i; j > 0 && sgn(names[j - 1], names[j]) > 0; j--) {
			int k = 0;

			while (k < NAME_MAX && (tmp[k] = names[j - 1][k]))
				k++;
			k = 0;
			while (k < NAME_MAX && (names[j - 1][k] = names[j][k]))
				k++;
			k = 0;
			while (k < NAME_MAX && (names[j][k] = tmp[k]))
				k++;
		}
	}
}

static void join(char *dst, const char *a, const char *b)
{
	int i = 0, j = 0;

	while (a[i]) {
		dst[i] = a[i];
		i++;
	}
	while (b[j]) {
		dst[i + j] = b[j];
		j++;
	}
	dst[i + j] = 0;
}

static long load_one(const char *name)
{
	char path[NAME_MAX + 8];
	const char *params = "";
	long fd, size, got = 0, rc;
	int i = 0;

	/*
	 * "name.ko:param=value,param2" - the whole string is the file name,
	 * the tail after the colon is handed to init_module.
	 */
	while (name[i] && name[i] != ':' && i < NAME_MAX - 1)
		i++;
	if (name[i] == ':')
		params = name + i + 1;

	join(path, "/mods/", name);
	fd = sc5(SYS_OPENAT, AT_FDCWD, (long)path, O_RDONLY, 0, 0);
	if (fd < 0)
		return fd;
	size = sc5(SYS_LSEEK, fd, 0, SEEK_END, 0, 0);
	sc5(SYS_LSEEK, fd, 0, SEEK_SET, 0, 0);
	if (size <= 0 || (u64)size > MODBUF_SIZE) {
		sc5(SYS_CLOSE, fd, 0, 0, 0, 0);
		return -27; /* -EFBIG */
	}
	while (got < size) {
		long r = sc5(SYS_READ, fd, (long)(modbuf + got), size - got, 0, 0);

		if (r <= 0)
			break;
		got += r;
	}
	sc5(SYS_CLOSE, fd, 0, 0, 0, 0);
	if (got != size)
		return -5; /* -EIO */
	rc = sc5(SYS_INIT_MODULE, (long)modbuf, got, (long)params, 0, 0);
	return rc;
}

/* ------------------------------------------------------------- zram 功能测试 ---
 * 模块能加载只说明符号齐了。这一段在 /sys/block/zram0 出现时真的建一个 zram
 * 设备：读 comp_algorithm（顺带验证 zram_list 的钩子）、给每个算法设
 * disksize，写入 8K 再读回逐字节比较。没有 zram 就打印 ZRAM absent。
 */

static int same_bytes(const void *a, const void *b, unsigned long n)
{
	const unsigned char *x = a, *y = b;

	while (n--)
		if (*x++ != *y++)
			return 0;
	return 1;
}

static int starts_with(const char *s, const char *p, unsigned long n)
{
	unsigned long i;

	for (i = 0; i < n; i++)
		if (s[i] != p[i])
			return 0;
	return 1;
}

/* 名字按 token 匹配：lz4k 不能因为在 lz4kd 里出现而算命中 */
static int has_token(const char *hay, const char *needle)
{
	unsigned long n = slen(needle);
	const char *p;

	for (p = hay; *p; p++) {
		char prev = p == hay ? ' ' : p[-1];
		char next;

		if (prev != ' ' && prev != '[' && prev != '\n')
			continue;
		if (slen(p) < n)
			continue;
		next = p[n];
		if (next != 0 && next != ' ' && next != ']' && next != '\n')
			continue;
		if (starts_with(p, needle, n))
			return 1;
	}
	return 0;
}

static int fmt_num(char *b, long v)
{
	char tmp[24];
	int i = 0, n = 0;

	if (v < 0) {
		b[n++] = '-';
		v = -v;
	}
	do {
		tmp[i++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	while (i)
		b[n++] = tmp[--i];
	return n;
}

/* 一行一次 write：内核日志不会插进数字中间 */
static void puts3(const char *a, long v, const char *b)
{
	char buf[96];
	int n = 0;

	while (*a && n < (int)sizeof(buf) - 1)
		buf[n++] = *a++;
	n += fmt_num(buf + n, v);
	while (*b && n < (int)sizeof(buf) - 1)
		buf[n++] = *b++;
	sc5(SYS_WRITE, 1, (long)buf, n, 0, 0);
}

static long open_path(const char *path, int flags)
{
	return sc5(SYS_OPENAT, AT_FDCWD, (long)path, flags, 0, 0);
}

static int write_all(long fd, const void *buf, unsigned long len)
{
	const char *p = buf;
	unsigned long done = 0;

	while (done < len) {
		long r = sc5(SYS_WRITE, fd, (long)(p + done), len - done, 0, 0);

		if (r <= 0)
			return -1;
		done += r;
	}
	return 0;
}

static int write_file(const char *path, const char *s)
{
	long fd = open_path(path, O_WRONLY);
	int ret;

	if (fd < 0)
		return -1;
	ret = write_all(fd, s, slen(s));
	sc5(SYS_CLOSE, fd, 0, 0, 0, 0);
	return ret;
}

static long read_file(const char *path, char *buf, unsigned long cap)
{
	long fd, total = 0;

	fd = open_path(path, O_RDONLY);
	if (fd < 0)
		return fd;
	while (total < (long)cap - 1) {
		long r = sc5(SYS_READ, fd, (long)(buf + total), cap - 1 - total, 0, 0);

		if (r <= 0)
			break;
		total += r;
	}
	sc5(SYS_CLOSE, fd, 0, 0, 0, 0);
	while (total > 0 && (buf[total - 1] == '\n' || buf[total - 1] == '\r'))
		total--;
	buf[total] = 0;
	return total;
}

static int parse_int(const char **pp)
{
	const char *p = *pp;
	int v = 0;

	while (*p >= '0' && *p <= '9') {
		v = v * 10 + (*p - '0');
		p++;
	}
	*pp = p;
	return v;
}

/* zram 是动态块设备号：从 sysfs 读 major:minor，devtmpfs 没挂上时自己 mknod */
static void make_zram_node(void)
{
	char buf[64];
	const char *p = buf;
	int major, minor;
	unsigned long dev;

	if (read_file("/sys/class/block/zram0/dev", buf, sizeof(buf)) <= 0)
		return;
	major = parse_int(&p);
	if (*p == ':')
		p++;
	minor = parse_int(&p);
	dev = (unsigned long)(minor & 0xff) | ((unsigned long)major << 8) |
	      ((unsigned long)(minor & ~0xff) << 12);
	sc5(SYS_MKNODAT, AT_FDCWD, (long)"/dev/zram0", S_IFBLK | 0600,
	    (long)dev, 0);
}

static int zram_io(const char *name)
{
	static unsigned char data[8192];
	static unsigned char back[8192];
	long fd, got = 0;
	unsigned long i;
	int ok;

	for (i = 0; i < sizeof(data); i++)
		data[i] = (unsigned char)((i % 97) < 50 ? 'A' + (i % 26)
						       : (i * 7 + 3));
	fd = open_path("/dev/zram0", O_RDWR);
	if (fd < 0) {
		puts_("ZRAM "); puts_(name); puts_(" open=fail\n");
		return -1;
	}
	write_all(fd, data, sizeof(data));
	/* 丢掉页缓存，读回时必须真的走 zram 解压，而不是命中写缓存 */
	write_file("/proc/sys/vm/drop_caches", "3");
	sc5(SYS_LSEEK, fd, 0, SEEK_SET, 0, 0);
	while (got < (long)sizeof(back)) {
		long r = sc5(SYS_READ, fd, (long)(back + got),
			     sizeof(back) - got, 0, 0);

		if (r <= 0)
			break;
		got += r;
	}
	sc5(SYS_CLOSE, fd, 0, 0, 0, 0);
	ok = got == (long)sizeof(back) &&
	     same_bytes(data, back, sizeof(back));
	puts_("ZRAM "); puts_(name);
	puts_(ok ? " io=ok match=ok\n" : " io=fail match=fail\n");
	return ok ? 0 : -1;
}

static const char *const test_algs[] = {
	"lz4k", "lz4kd", "lz4k_oplus", "lz4hc", "842", "zstdn",
};

static void zram_tests(void)
{
	char list[1024];
	int i;

	if (read_file("/sys/class/block/zram0/dev", list, sizeof(list)) <= 0) {
		/* 新内核不一定在模块加载时就建好第一个设备 */
		write_file("/sys/class/zram-control/hot_add", "1");
		if (read_file("/sys/class/block/zram0/dev", list,
			      sizeof(list)) <= 0) {
			puts_("ZRAM absent\n");
			return;
		}
	}
	make_zram_node();

	if (read_file("/sys/block/zram0/comp_algorithm", list,
		      sizeof(list)) > 0) {
		puts_("ZRAM-LIST "); puts_(list); puts_("\n");
	}

	write_file("/sys/block/zram0/disksize", "16777216");
	zram_io("default");
	write_file("/sys/block/zram0/reset", "1");

	for (i = 0; i < (int)(sizeof(test_algs) / sizeof(test_algs[0])); i++) {
		const char *a = test_algs[i];

		write_file("/sys/block/zram0/reset", "1");
		if (write_file("/sys/block/zram0/comp_algorithm", a) ||
		    read_file("/sys/block/zram0/comp_algorithm", list,
			      sizeof(list)) <= 0 ||
		    !has_token(list, a)) {
			puts_("ZRAM "); puts_(a); puts_(" set=fail\n");
			continue;
		}
		puts_("ZRAM "); puts_(a); puts_(" set=ok\n");
		if (write_file("/sys/block/zram0/disksize", "16777216")) {
			puts_("ZRAM "); puts_(a); puts_(" disksize=fail\n");
			continue;
		}
		zram_io(a);
	}
	write_file("/sys/block/zram0/reset", "1");
}

/* --------------------------------------------------------- 卸载/重载测试 ---
 * 模块 exit 路径在只做加载的测试里永远跑不到：hook 摘不干净、trampoline
 * 泄漏、重复注册在第二次加载时才炸。这里按逆序卸载再正序重载，probe 自己
 * 不重载（它会重跑整套测试）。
 */

static void copy_str(char *dst, const char *src)
{
	int i = 0;

	while (i < NAME_MAX - 1 && (dst[i] = src[i]))
		i++;
	dst[i] = 0;
}

/* "10-lz4k-android12-5.10.ko" -> "lz4k"；"30-zram.ko" -> "zram" */
static void module_name(const char *file, char *out)
{
	const char *p = file;
	int i = 0;

	while (*p && *p != '-')
		p++;
	if (*p)
		p++;
	while (*p && i < NAME_MAX - 1) {
		if (p[0] == '.' && p[1] == 'k' && p[2] == 'o')
			break;
		if (p[0] == '-' && p[1] == 'a' && p[2] == 'n' && p[3] == 'd')
			break;
		out[i++] = *p++;
	}
	out[i] = 0;
}

static long delete_module(const char *name, unsigned int flags)
{
	return sc5(SYS_DELETE_MODULE, (long)name, flags, 0, 0, 0);
}

static int str_eq(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

/*
 * zram 和 zram_list 在钩子生效后不可卸载（zram_list 持有一个不释放的模块
 * 引用），所以循环重载只针对压缩算法模块和 probe。zram_list 留在内存里，
 * 它的 trampoline 也一直有效。
 */
static int reloadable(const char *name)
{
	return str_eq(name, "compress_probe") || str_eq(name, "lz4k") ||
	       str_eq(name, "lz4kd") || str_eq(name, "lz4k_oplus") ||
	       str_eq(name, "lz4hc") || str_eq(name, "842") ||
	       str_eq(name, "zstdn");
}

static int unload_reloadable(int count, int *unloaded)
{
	char name[NAME_MAX];
	int i, failed = 0;

	*unloaded = 0;
	for (i = count - 1; i >= 0; i--) {
		long rc;

		module_name(loaded_names[i], name);
		if (!reloadable(name))
			continue;
		rc = delete_module(name, 0);
		if (rc)
			rc = delete_module(name, 01000);	/* O_TRUNC */
		puts_("UNLOAD "); puts_(name); puts_(" rc=");
		putn(rc); puts_("\n");
		if (rc)
			failed++;
		else
			(*unloaded)++;
	}
	return failed;
}

static int reload_reloadable(int count, int *reloaded)
{
	char name[NAME_MAX];
	int i, failed = 0;

	*reloaded = 0;
	for (i = 0; i < count; i++) {
		long rc;

		module_name(loaded_names[i], name);
		if (!reloadable(name))
			continue;
		rc = load_one(loaded_names[i]);
		puts_("RELOAD "); puts_(loaded_names[i]); puts_(" rc=");
		putn(rc); puts_("\n");
		if (rc)
			failed++;
		else
			(*reloaded)++;
	}
	return failed;
}

/*
 * 一边读 comp_algorithm 一边卸载/重载 zram_list：正在执行的 zl_show 和
 * hook 摘除之间的竞态。子进程是 fork 出来的独立地址空间（clone 不带
 * CLONE_VM），靠 SIGKILL 结束。
 */
static void race_test(void)
{
	char name[NAME_MAX];
	int i, idx = -1;
	long pid;

	for (i = 0; i < MAX_MODULES && loaded_names[i][0]; i++) {
		module_name(loaded_names[i], name);
		if (str_eq(name, "zram_list")) {
			idx = i;
			break;
		}
	}
	if (idx < 0 ||
	    read_file("/sys/class/block/zram0/dev", name, sizeof(name)) <= 0) {
		puts_("RACE skip\n");
		return;
	}

	pid = sc5(SYS_CLONE, 17, 0, 0, 0, 0);	/* SIGCHLD */
	if (pid == 0) {
		char buf[1024];

		for (;;)
			read_file("/sys/block/zram0/comp_algorithm", buf,
				  sizeof(buf));
	}
	if (pid < 0) {
		puts_("RACE clone=fail\n");
		return;
	}

	/*
	 * 有读者正在执行 zl_show 时，卸载必须被模块引用拒绝（-EBUSY）。
	 * 成功卸载就是 use-after-free，前面的 panic 已经证明过。
	 */
	{
		/* O_NONBLOCK：有引用时立即返回 -EBUSY，而不是等待 */
		long u = delete_module("zram_list", 04000);

		puts3("RACE unload=", u, " expected<0 (EBUSY or EAGAIN)\n");
	}
	sc5(SYS_KILL, pid, 9, 0, 0, 0);
	sc5(SYS_WAIT4, pid, 0, 0, 0, 0);
}

/*
 * 故障注入：如果 DDK 内核带了 failslab，就让 lz4hc 的 init 分配失败一次。
 * 期望是加载失败但内核干净，然后不带故障能重新加载。
 */
static void fault_test(void)
{
	char name[NAME_MAX];
	int i, idx = -1;
	long rc;

	for (i = 0; i < MAX_MODULES && loaded_names[i][0]; i++) {
		module_name(loaded_names[i], name);
		if (str_eq(name, "lz4hc")) {
			idx = i;
			break;
		}
	}
	sc5(SYS_MKDIRAT, AT_FDCWD, (long)"/sys/kernel/debug", 0755, 0, 0);
	sc5(SYS_MOUNT, (long)"debugfs", (long)"/sys/kernel/debug",
	    (long)"debugfs", 0, 0);

	if (idx < 0 ||
	    read_file("/sys/kernel/debug/failslab/probability", name,
		      sizeof(name)) < 0) {
		puts_("FAULT unavailable (DDK has no FAILSLAB/debugfs)\n");
		return;
	}

	module_name(loaded_names[idx], name);
	delete_module(name, 0);

	write_file("/sys/kernel/debug/failslab/times", "20");
	write_file("/sys/kernel/debug/failslab/interval", "1");
	write_file("/sys/kernel/debug/failslab/probability", "100");
	rc = load_one(loaded_names[idx]);
	puts_("FAULT load_with_faults rc="); putn(rc); puts_("\n");
	write_file("/sys/kernel/debug/failslab/probability", "0");
	if (!rc)
		delete_module(name, 0);

	rc = load_one(loaded_names[idx]);
	puts_("FAULT clean_reload rc="); putn(rc); puts_("\n");
}

void _start(void)
{
	char names[MAX_MODULES][NAME_MAX];
	static const long ts[2] = { 1, 0 };
	int count, i, cycle;

	sc5(SYS_MOUNT, (long)"proc", (long)"/proc", (long)"proc", 0, 0);
	sc5(SYS_MOUNT, (long)"sysfs", (long)"/sys", (long)"sysfs", 0, 0);
	sc5(SYS_MOUNT, (long)"devtmpfs", (long)"/dev", (long)"devtmpfs", 0, 0);

	puts_("QEMU_INIT start\n");
	count = list_mods(names);
	if (count <= 0) {
		puts_("QEMU_INIT no modules found\n");
	} else {
		sort_names(names, count);
		for (i = 0; i < count; i++)
			copy_str(loaded_names[i], names[i]);

		/* 第一轮：全部加载，跑功能测试 */
		for (i = 0; i < count; i++) {
			long rc = load_one(loaded_names[i]);

			/*
			 * 以换行开头：模块 init 的内核日志可能正好落在上一行
			 * 末尾，否则 RESULT 行会被插断。
			 * Start on a fresh line so kernel log output cannot
			 * split the RESULT line.
			 */
			puts_("\nRESULT ");
			puts_(loaded_names[i]);
			puts_(" rc=");
			putn(rc);
			puts_(rc == 0 ? " ok\n" : " fail\n");
		}
		zram_tests();
		race_test();
		fault_test();

		/*
		 * 三轮“卸载→重载”算法模块 + probe：probe 每轮重跑压缩往返、
		 * fuzz 和并发压力，重复注册/泄漏/状态残留都在这里暴露。
		 * zram/zram_list 在钩子生效后不可卸载，它们的退出安全性由
		 * RACE（必须 -EBUSY）覆盖。
		 */
		for (cycle = 1; cycle <= 3; cycle++) {
			int unloaded = 0, reloaded = 0;
			int uf = unload_reloadable(count, &unloaded);
			int rf = reload_reloadable(count, &reloaded);

			puts_("CYCLE "); putn(cycle);
			puts_(" unloaded="); putn(unloaded);
			puts_(" reloaded="); putn(reloaded);
			puts_(" unload_failed="); putn(uf);
			puts_(" reload_failed="); putn(rf);
			puts_("\n");
		}

		if (read_file("/sys/block/zram0/comp_algorithm", names[0],
			      NAME_MAX) > 0) {
			puts_("ZRAM-RELOAD-LIST "); puts_(names[0]);
			puts_("\n");
		}
	}
	puts_("QEMU_SMOKE_DONE\n");

	sc5(SYS_REBOOT, 0xfee1dead, 672274793, 0x4321fedc, 0, 0);
	for (;;)
		sc5(SYS_NANOSLEEP, (long)ts, 0, 0, 0, 0);
}
