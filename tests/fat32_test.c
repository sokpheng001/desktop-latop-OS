/*
 * Project: OS-001
 * Date: 2026-11-30
 * Authors: kwan, oda, sokpheng001
 *
 * Host unit tests for the FAT32 reader (fs/fat32.c) on a volume made by tests/mkfat32.c,
 * held in memory behind a fake block device. Checks every file and name lookup against
 * the files in tests/disk/, then damages the boot sector, the FAT and the directory one
 * way at a time: each damaged volume must be refused or make the call fail, never read
 * outside the volume or loop. The image has spare sectors after the volume, so a read
 * outside the volume is caught here and not only by the block layer's range check. Run by
 * tests/fat32_test.sh: fat32_test IMAGE DIR.
 */

#include "compiler.h"
#include "fs/fat32.h"
#include "lib/string.h"

/* The few host libc/POSIX functions used, declared by hand so no host headers clash with ours. */
int puts(const char *s);
int printf(const char *fmt, ...);
void *malloc(unsigned long n);
int open(const char *path, int flags, ...);
long read(int fd, void *buf, unsigned long n);
int close(int fd);

#define HOST_O_RDONLY  0
#define FILE_MAX       8192u
#define IMAGE_MAX      (40u * 1024u * 1024u)
#define BPB_TOT_SEC32  32u
#define BPB_ROOT_CLUS  44u
#define FAT_EOC	       0x0fffffffu
#define FAT_BAD	       0x0ffffff7u
#define DIR_ENTRY_SIZE 32u

static int failures;

static void check(bool ok, const char *what)
{
	if (!ok) {
		puts(what);
		failures++;
	}
}

/* The fake disk: the image in memory; reads fail while fail_reads is set. */
static u8 *image;
static u64 image_sectors;
static bool fail_reads;
static u64 reads;

static int fake_read(void *ctx, u64 sector, void *buf, u32 count)
{
	(void)ctx;
	reads++;
	if (fail_reads)
		return -1;
	memcpy(buf, image + sector * FAT32_SECTOR_SIZE, (usize)count * FAT32_SECTOR_SIZE);
	return 0;
}

static struct block_dev disk = {
    .name = "fake",
    .sector_size = FAT32_SECTOR_SIZE,
    .read_only = true,
    .read = fake_read,
};

static long load_file(const char *path, u8 *buf, unsigned long max)
{
	int fd = open(path, HOST_O_RDONLY);
	long n = 0, got;

	if (fd < 0)
		return -1;
	while ((got = read(fd, buf + n, max - (unsigned long)n)) > 0)
		n += got;
	close(fd);
	return n;
}

static u32 get32(const u8 *p)
{
	return (u32)p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}

static void put32(u8 *p, u32 v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (u8)(v >> (8 * i));
}

static bool bytes_equal(const u8 *a, const u8 *b, usize n)
{
	for (usize i = 0; i < n; i++)
		if (a[i] != b[i])
			return false;
	return true;
}

static bool str_equal(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

static struct fat32 fs;

static bool mounts(void)
{
	return fat32_mount(&fs, &disk) == 0;
}

/* Address of cluster c's entry in the first FAT, and of its data. */
static u8 *fat_entry(u32 c)
{
	return image + (usize)fs.fat_start * FAT32_SECTOR_SIZE + (usize)c * 4u;
}

static u8 *cluster_data(u32 c)
{
	return image +
	       ((usize)fs.data_start + (usize)(c - 2u) * fs.sec_per_clus) * FAT32_SECTOR_SIZE;
}

/* Read the whole of f in pieces of chunk bytes and compare with want. */
static bool reads_back(const struct fat32_file *f, const u8 *want, u32 chunk)
{
	static u8 got[FILE_MAX];

	for (u32 off = 0; off < f->size; off += chunk) {
		u32 n = f->size - off < chunk ? f->size - off : chunk;

		if (fat32_read(&fs, f, off, got, chunk) != (long)n ||
		    !bytes_equal(got, want + off, n))
			return false;
	}
	return fat32_read(&fs, f, f->size, got, chunk) == 0;
}

static void test_boot_sector(void)
{
	/* Byte offset, value written, what it breaks: each alone makes the mount fail. */
	static const struct {
		u32 off;
		u8 value;
		const char *what;
	} damage[] = {
	    {510, 0x00, "mount: missing 0x55 0xaa signature accepted"},
	    {12, 0x04, "mount: 1024-byte sectors accepted"},
	    {13, 0x03, "mount: 3 sectors per cluster (not a power of two) accepted"},
	    {13, 0x00, "mount: 0 sectors per cluster accepted"},
	    {14, 0x00, "mount: no reserved sectors accepted"},
	    {16, 0x00, "mount: no FATs accepted"},
	    {17, 0x02, "mount: a fixed root directory (FAT12/16) accepted"},
	    {22, 0x01, "mount: a 16-bit FAT size (FAT12/16) accepted"},
	};
	u8 saved[FAT32_SECTOR_SIZE];

	memcpy(saved, image, FAT32_SECTOR_SIZE);
	for (usize i = 0; i < sizeof(damage) / sizeof(damage[0]); i++) {
		image[damage[i].off] = damage[i].value;
		check(!mounts(), damage[i].what);
		memcpy(image, saved, FAT32_SECTOR_SIZE);
	}

	put32(image + BPB_TOT_SEC32, (u32)image_sectors + 1u);
	check(!mounts(), "mount: volume larger than the disk accepted");
	put32(image + BPB_TOT_SEC32, 40000u);
	check(!mounts(), "mount: too few clusters for FAT32 accepted");
	memcpy(image, saved, FAT32_SECTOR_SIZE);
	put32(image + 36u, 1u);
	check(!mounts(), "mount: FAT too small for the clusters accepted");
	memcpy(image, saved, FAT32_SECTOR_SIZE);
	put32(image + BPB_ROOT_CLUS, 1u);
	check(!mounts(), "mount: root directory in reserved cluster 1 accepted");
	put32(image + BPB_ROOT_CLUS, 0x0ffffff0u);
	check(!mounts(), "mount: root directory outside the volume accepted");
	memcpy(image, saved, FAT32_SECTOR_SIZE);

	disk.sector_size = 4096;
	check(!mounts(), "mount: a disk with 4096-byte sectors accepted");
	disk.sector_size = FAT32_SECTOR_SIZE;
	fail_reads = true;
	check(!mounts(), "mount: succeeded although the disk cannot be read");
	fail_reads = false;
	check(mounts(), "mount: the undamaged volume is refused after the tests");
}

static void test_readdir(void)
{
	static const char *const want[] = {"CONTROL.TXT", "HELLO.TXT", "NOTES.TXT"};
	char name[FAT32_NAME_SIZE];
	struct fat32_file f, g;
	u32 n = 0;

	while (fat32_readdir(&fs, n, name, &f) == 0) {
		check(n < ARRAY_SIZE(want) && str_equal(name, want[n]),
		      "readdir: wrong name or order");
		check(n >= ARRAY_SIZE(want) ||
			  (fat32_find(&fs, name, &g) == 0 && g.first_cluster == f.first_cluster &&
			   g.size == f.size),
		      "readdir: entry differs from what find gives");
		n++;
	}
	check(n == ARRAY_SIZE(want), "readdir: wrong number of entries");
	check(fat32_readdir(&fs, n, name, &f) == 1, "readdir: no clean end after the last entry");

	/* A name holding terminal control bytes (ESC, BEL) must come out with '?' instead
	 * (HELLO.TXT, entry 1). */
	u8 *e = cluster_data(get32(image + BPB_ROOT_CLUS));

	while (!bytes_equal(e, (const u8 *)"HELLO   TXT", 11))
		e += 32;
	e[1] = 0x1b;
	e[2] = 0x07;
	fs.cached = FAT32_NO_SECTOR;
	check(fat32_readdir(&fs, 1, name, &f) == 0 && str_equal(name, "H??LO.TXT"),
	      "readdir: control bytes in a name were passed on");
	e[1] = 'E';
	e[2] = 'L';
	fs.cached = FAT32_NO_SECTOR;
	fail_reads = true;
	fs.cached = FAT32_NO_SECTOR;
	check(fat32_readdir(&fs, 0, name, &f) < 0, "readdir: succeeded although the disk failed");
	fail_reads = false;
}

static void test_names(void)
{
	static const char *const bad[] = {"",		".TXT",		 "HELLO.",    "A.B.C",
					  "HELLO.TEXT", "NINECHARS.TXT", "HE LO.TXT", "HELLO.T*T"};
	struct fat32_file f;

	for (usize i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
		check(fat32_find(&fs, bad[i], &f) != 0, "find: an invalid 8.3 name was accepted");
	check(fat32_find(&fs, "MISSING.TXT", &f) != 0, "find: a missing file was found");
	check(fat32_find(&fs, "OS-001", &f) != 0, "find: the volume label was found as a file");
	fail_reads = true;
	fs.cached = FAT32_NO_SECTOR;
	check(fat32_find(&fs, "HELLO.TXT", &f) != 0, "find: succeeded although the disk failed");
	fail_reads = false;
}

static void test_files(const char *dir_path)
{
	static const char *const names[] = {"HELLO.TXT", "hello.txt", "NOTES.TXT", "Notes.Txt"};
	static u8 want[FILE_MAX];
	char path[256];

	for (usize i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		struct fat32_file f;
		usize n = strlen(dir_path);
		const char *upper = i < 2 ? "HELLO.TXT" : "NOTES.TXT";

		memcpy(path, dir_path, n);
		path[n] = '/';
		memcpy(path + n + 1, upper, strlen(upper) + 1);

		long size = load_file(path, want, FILE_MAX);

		check(size > 0, "cannot read a file from tests/disk");
		check(fat32_find(&fs, names[i], &f) == 0 && !f.directory && (long)f.size == size,
		      "find: a file is missing or has the wrong size");
		if (failures)
			return;
		/* Pieces of every length up to beyond a cluster, so reads start and end at
		 * every position in a sector and cross cluster boundaries. */
		for (u32 chunk = 1; chunk <= 2 * FAT32_SECTOR_SIZE + 1; chunk++)
			if (!reads_back(&f, want, chunk)) {
				printf("read: wrong data for %s in %u-byte pieces\n", names[i],
				       chunk);
				failures++;
				return;
			}
	}
}

static void test_chains(void)
{
	struct fat32_file notes, f;
	static u8 got[FILE_MAX];

	check(fat32_find(&fs, "NOTES.TXT", &notes) == 0 && notes.size > 3 * FAT32_SECTOR_SIZE,
	      "chains: NOTES.TXT must span more than three clusters");
	if (failures)
		return;

	u32 first = notes.first_cluster;
	u32 second = get32(fat_entry(first));

	/* The second cluster's link: end the chain early, or point it at cluster 1, at a
	 * bad cluster or past the volume. */
	const u32 bad_links[] = {FAT_EOC, 0u, 1u, FAT_BAD, fs.clusters + 2u};
	u32 saved = get32(fat_entry(second));

	for (usize i = 0; i < sizeof(bad_links) / sizeof(bad_links[0]); i++) {
		put32(fat_entry(second), bad_links[i]);
		fs.cached = FAT32_NO_SECTOR;
		check(fat32_read(&fs, &notes, 0, got, notes.size) < 0 &&
			  fat32_read(&fs, &notes, 0, got, 3 * FAT32_SECTOR_SIZE) < 0,
		      "chains: a file read past a broken link in its chain");
		check(fat32_read(&fs, &notes, 0, got, 2 * FAT32_SECTOR_SIZE) ==
			  2 * FAT32_SECTOR_SIZE,
		      "chains: the clusters before a broken link could not be read");
	}
	put32(fat_entry(second), saved);
	fs.cached = FAT32_NO_SECTOR;

	f = notes;
	f.first_cluster = 0;
	check(fat32_read(&fs, &f, 0, got, 1) < 0,
	      "chains: a file with data but no cluster was read");
	f.first_cluster = fs.clusters + 2u;
	check(fat32_read(&fs, &f, 0, got, 1) < 0,
	      "chains: a file starting outside the volume was read");
	f.size = 0;
	check(fat32_read(&fs, &f, 0, got, 1) == 0, "chains: an empty file did not read as empty");

	/* A root directory whose chain loops back to itself and never ends: fill it with
	 * deleted entries so the walk cannot stop at an end marker. */
	u8 *root = cluster_data(fs.root_cluster);
	static u8 root_saved[FAT32_SECTOR_SIZE];
	u32 root_link = get32(fat_entry(fs.root_cluster));

	memcpy(root_saved, root, FAT32_SECTOR_SIZE);
	for (u32 off = 0; off < fs.sec_per_clus * FAT32_SECTOR_SIZE; off += DIR_ENTRY_SIZE)
		root[off] = 0xe5;
	put32(fat_entry(fs.root_cluster), fs.root_cluster);
	fs.cached = FAT32_NO_SECTOR;
	reads = 0;
	check(fat32_find(&fs, "MISSING.TXT", &f) != 0, "chains: lookup in a looping directory");
	/* One directory and one FAT sector per step, for at most as many steps as there are
	 * clusters. */
	check(reads <= 2u * (u64)fs.clusters * fs.sec_per_clus + 2u,
	      "chains: a looping directory was walked more often than the volume has clusters");
	{
		char name[FAT32_NAME_SIZE];

		check(fat32_readdir(&fs, 0, name, &f) < 0,
		      "chains: listing a looping directory did not fail");
	}
	memcpy(root, root_saved, FAT32_SECTOR_SIZE);
	put32(fat_entry(fs.root_cluster), root_link);
	fs.cached = FAT32_NO_SECTOR;
	check(fat32_find(&fs, "HELLO.TXT", &f) == 0, "chains: the repaired directory fails");
}

int main(int argc, char **argv)
{
	if (argc != 3) {
		puts("usage: fat32_test IMAGE DIR");
		return 2;
	}
	image = malloc(IMAGE_MAX);

	long size = image ? load_file(argv[1], image, IMAGE_MAX) : -1;

	if (size <= 0 || size % FAT32_SECTOR_SIZE != 0) {
		puts("fat32_test: cannot load the image");
		return 1;
	}
	image_sectors = (u64)size / FAT32_SECTOR_SIZE;
	disk.sectors = image_sectors;

	check(mounts(), "mount: the volume made by mkfat32 is refused");
	if (failures)
		return 1;
	check(strlen(fs.label) == 11 &&
		  bytes_equal((const u8 *)fs.label, (const u8 *)"OS-001 TEST", 11),
	      "mount: wrong volume label");
	test_files(argv[2]);
	test_readdir();
	test_names();
	test_chains();
	test_boot_sector();

	if (failures) {
		printf("fat32_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("fat32_test: all passed");
	return 0;
}
