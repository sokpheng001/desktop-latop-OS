/*
 * Project: Wyrm OS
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

/* Writes go to the image; after writes_left more writes (if it is not negative) every
 * write fails, as a power cut would stop them. */
static long writes_left = -1;
static u64 writes;

static int fake_write(void *ctx, u64 sector, const void *buf, u32 count)
{
	(void)ctx;
	if (writes_left == 0)
		return -1;
	if (writes_left > 0)
		writes_left--;
	writes++;
	memcpy(image + sector * FAT32_SECTOR_SIZE, buf, (usize)count * FAT32_SECTOR_SIZE);
	return 0;
}

static struct block_dev disk = {
    .name = "fake",
    .sector_size = FAT32_SECTOR_SIZE,
    .read_only = true,
    .read = fake_read,
    .write = fake_write,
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
	check(fat32_find(&fs, "WYRMOS", &f) != 0, "find: the volume label was found as a file");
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

/* Cluster c's entry in FAT copy k. */
static u32 entry_in(u32 k, u32 c)
{
	return get32(image + ((usize)fs.fat_start + (usize)k * fs.fat_size) * FAT32_SECTOR_SIZE +
		     (usize)c * 4u) &
	       0x0fffffffu;
}

/* Whether both FAT copies are the same. */
static bool fats_agree(void)
{
	return bytes_equal(image + (usize)fs.fat_start * FAT32_SECTOR_SIZE,
			   image + ((usize)fs.fat_start + fs.fat_size) * FAT32_SECTOR_SIZE,
			   (usize)fs.fat_size * FAT32_SECTOR_SIZE);
}

/* Follow the chain at first: its length, or -1 if it does not end properly. */
static long chain_length(u32 first)
{
	u32 c = first;

	for (long n = 1; n <= (long)fs.clusters; n++) {
		u32 v = entry_in(0, c);

		if (v >= 0x0ffffff8u)
			return n;
		if (v < 2u || v - 2u >= fs.clusters)
			return -1;
		c = v;
	}
	return -1;
}

static u32 free_clusters(void)
{
	u32 n = 0;

	for (u32 c = 2; c < fs.clusters + 2u; c++)
		n += entry_in(0, c) == 0;
	return n;
}

/* Writing, part 1: allocating and freeing cluster chains. */
static void test_alloc(void)
{
	u32 first = 0, second = 0, before;
	struct fat32_file f;

	check(fat32_alloc_chain(&fs, 3, &first) != 0, "alloc: a read-only disk is written");
	disk.read_only = false;
	check(mounts(), "alloc: remount");
	before = free_clusters();
	check(fat32_alloc_chain(&fs, 0, &first) != 0 &&
		  fat32_alloc_chain(&fs, FAT32_ALLOC_MAX + 1, &first) != 0,
	      "alloc: 0 or too many clusters accepted");
	check(fat32_alloc_chain(&fs, 3, &first) == 0 && chain_length(first) == 3,
	      "alloc: 3 clusters not linked into one ended chain");
	check(fats_agree(), "alloc: the two FAT copies differ");
	check(free_clusters() == before - 3, "alloc: not exactly 3 clusters taken");
	check(fat32_alloc_chain(&fs, 2, &second) == 0 && chain_length(second) == 2 &&
		  second != first && entry_in(0, second) != first,
	      "alloc: a second chain overlaps the first");
	check(fat32_find(&fs, "HELLO.TXT", &f) == 0, "alloc: an existing file is lost");

	/* Freeing: the clusters come back, the other chain is untouched. */
	check(fat32_free_chain(&fs, first) == 3 && free_clusters() == before - 2 &&
		  chain_length(second) == 2 && fats_agree(),
	      "free: 3 clusters not freed in both FATs");
	check(fat32_free_chain(&fs, first) == -1, "free: a free cluster freed again");
	check(fat32_free_chain(&fs, fs.root_cluster) == -1, "free: the root directory freed");
	check(fat32_free_chain(&fs, 1) == -1 && fat32_free_chain(&fs, fs.clusters + 2u) == -1,
	      "free: a cluster outside the volume accepted");

	/* A loop: freed once around, then refused. */
	u32 a = 0;

	check(fat32_alloc_chain(&fs, 2, &a) == 0, "loop: alloc");
	put32(image + (usize)fs.fat_start * FAT32_SECTOR_SIZE + (usize)entry_in(0, a) * 4u, a);
	fs.cached = FAT32_NO_SECTOR;
	check(fat32_free_chain(&fs, a) == -1, "free: a looping chain not refused");

	/* A full volume: every free cluster but two marked bad (in the FAT that is read),
	 * so three cannot be had and nothing may be written. */
	u32 *marked = malloc((unsigned long)fs.clusters * sizeof(u32));
	u32 nmarked = 0, spare = 0;

	for (u32 c = 2; marked && c < fs.clusters + 2u; c++) {
		if (entry_in(0, c) != 0)
			continue;
		if (spare < 2) {
			spare++;
			continue;
		}
		put32(image + (usize)fs.fat_start * FAT32_SECTOR_SIZE + (usize)c * 4u, FAT_BAD);
		marked[nmarked++] = c;
	}
	check(mounts(), "full: remount");
	u64 w = writes;

	check(fat32_alloc_chain(&fs, 3, &a) != 0 && writes == w,
	      "alloc: a full volume is written to");
	for (u32 i = 0; i < nmarked; i++)
		put32(image + (usize)fs.fat_start * FAT32_SECTOR_SIZE + (usize)marked[i] * 4u, 0);

	/* A write fails part-way (a power cut): every cluster taken so far lies on a
	 * properly ended chain of clusters that were free before; at most two such chains
	 * (the chain so far, and the next cluster marked as an end before it is linked).
	 * Nothing refers to them yet: lost space at most, never a shared cluster. */
	u8 *was_free = malloc(fs.clusters + 2u);

	for (long cut = 0; was_free && cut < 16; cut++) {
		u32 c = 0, taken = 0, heads[3], nheads = 0;

		check(mounts(), "cut: remount");
		for (u32 x = 2; x < fs.clusters + 2u; x++)
			was_free[x] = entry_in(0, x) == 0;
		writes_left = cut;
		int r = fat32_alloc_chain(&fs, 4, &c);

		writes_left = -1;
		for (u32 x = 2; x < fs.clusters + 2u; x++) {
			if (!was_free[x] || entry_in(0, x) == 0)
				continue;
			taken++;

			bool pointed = false;

			for (u32 y = 2; y < fs.clusters + 2u && !pointed; y++)
				pointed = was_free[y] && entry_in(0, y) == x;
			if (!pointed && nheads < 3)
				heads[nheads++] = x;
		}
		long on_chains = 0;

		for (u32 h = 0; h < nheads; h++) {
			long len = chain_length(heads[h]);
			u32 x = heads[h];

			check(len > 0, "cut: a chain taken does not end properly");
			for (long i = 0; i < len; i++, x = entry_in(0, x))
				check(was_free[x], "cut: a chain reaches a cluster in use");
			on_chains += len > 0 ? len : 0;
		}
		check(taken <= 4 && nheads <= 2 && on_chains == (long)taken,
		      "cut: the clusters taken are not on at most two ended chains");
		if (r == 0)
			check(taken == 4 && nheads == 1 && heads[0] == c,
			      "cut: a finished allocation is not one chain from *first");
		for (u32 h = 0; h < nheads; h++)
			check(fat32_free_chain(&fs, heads[h]) > 0, "cut: a chain cannot be freed");
	}
	disk.read_only = true;
	check(mounts(), "alloc: remount read-only");
}

/* Address of the root directory entry named name11 ("HELLO   TXT") in the cluster
 * chain from the root, or NULL. */
static u8 *root_entry_named(const char *name11)
{
	for (u32 c = fs.root_cluster; c >= 2u && c - 2u < fs.clusters; c = entry_in(0, c)) {
		for (u32 off = 0; off < fs.sec_per_clus * FAT32_SECTOR_SIZE; off += 32u) {
			u8 *e = cluster_data(c) + off;

			if (e[0] == 0)
				return NULL;
			if (bytes_equal(e, (const u8 *)name11, 11))
				return e;
		}
	}
	return NULL;
}

/* Whether name is in the root directory with exactly the len bytes of want. */
static bool file_is(const char *name, const u8 *want, u32 len)
{
	struct fat32_file f;

	return fat32_find(&fs, name, &f) == 0 && f.size == len && !f.directory &&
	       (len ? reads_back(&f, want, 700) : f.first_cluster == 0);
}

/* Writing, part 2: creating files in the root directory. */
static void test_create(void)
{
	static u8 data[FILE_MAX];
	struct fat32_file f;
	char name[FAT32_NAME_SIZE];

	for (u32 i = 0; i < FILE_MAX; i++)
		data[i] = (u8)(i * 7u + i / 251u);
	check(fat32_create(&fs, "NEW.TXT", data, 10, &f) != 0,
	      "create: a read-only disk is written");
	disk.read_only = false;
	check(mounts(), "create: remount");

	/* Leftovers after the end mark (free by the specification) must stay hidden once
	 * the mark moves on. */
	u8 *end = cluster_data(fs.root_cluster);

	while (end[0] != 0)
		end += 32;
	memcpy(end + 64, "GARBAGE TXT", 11);
	fs.cached = FAT32_NO_SECTOR;

	/* Free clusters hold old data, as on a used disk. */
	for (u32 c = 2; c < fs.clusters + 2u; c++)
		if (entry_in(0, c) == 0)
			memset(cluster_data(c), 0xaa, fs.sec_per_clus * FAT32_SECTOR_SIZE);

	u32 before = free_clusters();

	check(fat32_create(&fs, "NEW.TXT", data, 2568, &f) == 0 && f.size == 2568 && !f.directory &&
		  chain_length(f.first_cluster) == 6,
	      "create: a 2568-byte file is not 6 clusters");
	check(file_is("new.txt", data, 2568), "create: the new file does not read back");
	check(free_clusters() == before - 6 && fats_agree(),
	      "create: not exactly 6 clusters taken in both FATs");
	check(fat32_find(&fs, "GARBAGE.TXT", &f) != 0, "create: an entry after the end mark shows");

	/* The rest of the last cluster is zeroed: old disk data must not linger there. */
	u32 last = 0;

	if (fat32_find(&fs, "NEW.TXT", &f) == 0)
		for (last = f.first_cluster; entry_in(0, last) < 0x0ffffff8u;)
			last = entry_in(0, last);
	bool zero = last != 0;

	for (u32 i = 2568 % (fs.sec_per_clus * FAT32_SECTOR_SIZE);
	     zero && i < fs.sec_per_clus * FAT32_SECTOR_SIZE; i++)
		zero = cluster_data(last)[i] == 0;
	check(zero, "create: the end of the last cluster is not zeroed");
	check(file_is("EMPTY.TXT", NULL, 0) == false &&
		  fat32_create(&fs, "EMPTY.TXT", NULL, 0, &f) == 0 && f.first_cluster == 0 &&
		  file_is("EMPTY.TXT", NULL, 0),
	      "create: an empty file is wrong");

	/* Refused, with nothing written. */
	u64 w = writes;

	check(fat32_create(&fs, "NEW.TXT", data, 5, NULL) != 0 &&
		  fat32_create(&fs, "Hello.txt", data, 5, NULL) != 0 &&
		  fat32_create(&fs, "BAD NAME", data, 5, NULL) != 0 &&
		  fat32_create(&fs, "TOOLONGNAME.TXT", data, 5, NULL) != 0 &&
		  fat32_create(&fs, "NULL.TXT", NULL, 5, NULL) != 0 &&
		  fat32_create(&fs, "HUGE.TXT", data,
			       (FAT32_ALLOC_MAX + 1u) * fs.sec_per_clus * FAT32_SECTOR_SIZE,
			       NULL) != 0,
	      "create: a taken or bad name, missing data or a huge file accepted");
	check(writes == w && file_is("NEW.TXT", data, 2568), "create: a refused call wrote");

	/* A full root directory grows by a cluster; every file stays readable. */
	long root_len = chain_length(fs.root_cluster);

	for (u32 i = 0; i < 24; i++) {
		char n[] = "FILEnn.TXT";

		n[4] = (char)('0' + i / 10);
		n[5] = (char)('0' + i % 10);
		check(fat32_create(&fs, n, data + i, 100 + i, NULL) == 0, "grow: create failed");
	}
	check(chain_length(fs.root_cluster) > root_len && fats_agree(),
	      "grow: the root directory did not grow");
	for (u32 i = 0; i < 24; i++) {
		char n[] = "FILEnn.TXT";

		n[4] = (char)('0' + i / 10);
		n[5] = (char)('0' + i % 10);
		check(file_is(n, data + i, 100 + i), "grow: a file does not read back");
	}
	u32 listed = 0;

	while (fat32_readdir(&fs, listed, name, &f) == 0)
		listed++;
	check(listed == 3 + 2 + 24, "grow: readdir does not list every file once");
	check(file_is("HELLO.TXT", NULL, 0) == false && fat32_find(&fs, "HELLO.TXT", &f) == 0,
	      "grow: an old file is lost");

	/* A free entry (0xe5) is taken before the directory grows again. */
	u8 *e = root_entry_named("FILE03  TXT");
	long len_now = chain_length(fs.root_cluster);

	if (e) {
		e[0] = 0xe5;
		fs.cached = FAT32_NO_SECTOR;
	}
	check(e && fat32_create(&fs, "REUSE.TXT", data, 1, NULL) == 0 &&
		  root_entry_named("REUSE   TXT") == e && chain_length(fs.root_cluster) == len_now,
	      "reuse: a free entry is not taken");

	/* A power cut after any number of writes: the file is either there with all of its
	 * data, or not there at all; the other files are untouched. */
	bool finished = false;

	for (long cut = 0; cut < 40 && !finished; cut++) {
		char n[] = "CUTnn.TXT";
		int r;

		n[3] = (char)('0' + cut / 10);
		n[4] = (char)('0' + cut % 10);
		check(mounts(), "cut: remount");
		writes_left = cut;
		r = fat32_create(&fs, n, data + cut, 1500, NULL);
		writes_left = -1;
		check(mounts(), "cut: remount after");
		if (fat32_find(&fs, n, &f) == 0)
			check(file_is(n, data + cut, 1500), "cut: a file is there with wrong data");
		else
			check(r != 0, "cut: create succeeded but the file is missing");
		check(file_is("NEW.TXT", data, 2568) && file_is("FILE23.TXT", data + 23, 123),
		      "cut: another file was damaged");
		finished = r == 0;
	}
	check(finished, "cut: create never finished");
	disk.read_only = true;
	check(mounts(), "create: remount read-only");
}

/* Writing, part 2b: changing and extending files. Expected contents are kept in want. */
static void test_write(void)
{
	static u8 want[FILE_MAX], data[FILE_MAX], orig[FILE_MAX];
	struct fat32_file f;
	u32 before;

	for (u32 i = 0; i < FILE_MAX; i++) {
		orig[i] = (u8)(i * 7u + i / 251u); /* the data test_create wrote */
		want[i] = orig[i];
		data[i] = (u8)(0x5a ^ (i * 13u));
	}
	check(fat32_write(&fs, "NEW.TXT", 0, data, 1, NULL) != 0,
	      "write: a read-only disk is written");
	disk.read_only = false;
	check(mounts(), "write: remount");
	/* test_create's power cuts can leave the second FAT behind the first: bring it
	 * level, as a disk check would. */
	memcpy(image + ((usize)fs.fat_start + fs.fat_size) * FAT32_SECTOR_SIZE,
	       image + (usize)fs.fat_start * FAT32_SECTOR_SIZE,
	       (usize)fs.fat_size * FAT32_SECTOR_SIZE);
	check(file_is("NEW.TXT", want, 2568), "write: NEW.TXT not as created");
	before = free_clusters();

	/* In place, inside and across sectors: no clusters taken, size kept. */
	check(fat32_write(&fs, "NEW.TXT", 1000, data, 100, &f) == 0 && f.size == 2568,
	      "write: a change in place failed");
	memcpy(want + 1000, data, 100);
	check(fat32_write(&fs, "new.txt", 500, data + 7, 30, NULL) == 0, "write: across a sector");
	memcpy(want + 500, data + 7, 30);
	check(file_is("NEW.TXT", want, 2568) && free_clusters() == before,
	      "write: a change in place reads back wrong");

	/* Growing inside the last cluster, then over new clusters. */
	check(fat32_write(&fs, "NEW.TXT", 2568, data, 20, &f) == 0 && f.size == 2588 &&
		  chain_length(f.first_cluster) == 6 && free_clusters() == before,
	      "write: growing inside the last cluster is wrong");
	memcpy(want + 2568, data, 20);
	check(fat32_write(&fs, "NEW.TXT", 2500, data + 40, 1600, &f) == 0 && f.size == 4100 &&
		  chain_length(f.first_cluster) == 9 && free_clusters() == before - 3 &&
		  fats_agree(),
	      "write: growing over new clusters is wrong");
	memcpy(want + 2500, data + 40, 1600);
	check(file_is("NEW.TXT", want, 4100), "write: a grown file reads back wrong");

	/* An empty file gets its first chain. */
	check(fat32_write(&fs, "EMPTY.TXT", 0, data, 700, &f) == 0 && f.size == 700 &&
		  f.first_cluster != 0 && chain_length(f.first_cluster) == 2 &&
		  file_is("EMPTY.TXT", data, 700),
	      "write: an empty file does not grow");

	/* Refused, with nothing written; len 0 changes nothing. */
	u64 w = writes;

	check(fat32_write(&fs, "NEW.TXT", 4101, data, 1, NULL) != 0 &&
		  fat32_write(&fs, "NONE.TXT", 0, data, 1, NULL) != 0 &&
		  fat32_write(&fs, "NEW.TXT", 0, NULL, 1, NULL) != 0 &&
		  fat32_write(&fs, "BAD NAME", 0, data, 1, NULL) != 0 &&
		  fat32_write(&fs, "NEW.TXT", 4100, data,
			      (FAT32_ALLOC_MAX + 1u) * fs.sec_per_clus * FAT32_SECTOR_SIZE,
			      NULL) != 0 &&
		  fat32_write(&fs, "NEW.TXT", 4100, data, 0, &f) == 0 && f.size == 4100,
	      "write: a hole, a missing file, missing data, a bad name or a huge size accepted");
	check(writes == w && file_is("NEW.TXT", want, 4100), "write: a refused call wrote");

	/* Damaged entries: a directory, no size with a chain, a size without one. */
	u8 *e = root_entry_named("FILE07  TXT");

	if (e) {
		e[11] |= 0x10;
		fs.cached = FAT32_NO_SECTOR;
		check(fat32_write(&fs, "FILE07.TXT", 0, data, 1, NULL) != 0,
		      "write: a directory written");
		e[11] &= (u8)~0x10u;
		u8 saved[4];

		memcpy(saved, e + 28, 4);
		memset(e + 28, 0, 4);
		fs.cached = FAT32_NO_SECTOR;
		check(fat32_write(&fs, "FILE07.TXT", 0, data, 1, NULL) != 0,
		      "write: an empty file with a chain written");
		memcpy(e + 28, saved, 4);
		e[20] = e[21] = e[26] = e[27] = 0;
		fs.cached = FAT32_NO_SECTOR;
		check(fat32_write(&fs, "FILE07.TXT", 0, data, 1, NULL) != 0,
		      "write: a file with a size but no chain written");
	}
	check(e != NULL, "write: FILE07.TXT not found");

	/* A power cut while growing: the file is the old one or the new one, nothing else,
	 * and the other files are untouched. */
	bool finished = false;
	u32 size = 4100;

	for (long cut = 0; cut < 40 && !finished; cut++) {
		check(mounts(), "cut: remount");
		writes_left = cut;
		int r = fat32_write(&fs, "NEW.TXT", size, data + cut, 1100, NULL);

		writes_left = -1;
		check(mounts(), "cut: remount after");
		if (fat32_find(&fs, "NEW.TXT", &f) == 0 && f.size == size + 1100) {
			memcpy(want + size, data + cut, 1100);
			check(file_is("NEW.TXT", want, f.size),
			      "cut: a grown file reads back wrong");
			size = f.size;
		} else {
			check(r != 0 && file_is("NEW.TXT", want, size),
			      "cut: the file is neither old nor new");
		}
		check(file_is("FILE23.TXT", orig + 23, 123), "cut: another file damaged");
		finished = r == 0;
	}
	check(finished, "cut: write never finished");
	disk.read_only = true;
	check(mounts(), "write: remount read-only");
}

/* Writing, part 3a: deleting files. */
static void test_delete(void)
{
	static u8 data[FILE_MAX];
	struct fat32_file f;
	u32 before;

	for (u32 i = 0; i < FILE_MAX; i++)
		data[i] = (u8)(i * 29u + 3u);
	check(fat32_delete(&fs, "NEW.TXT") != 0, "delete: a read-only disk is written");
	disk.read_only = false;
	check(mounts(), "delete: remount");
	/* Earlier power-cut tests can leave the second FAT behind: bring it level. */
	memcpy(image + ((usize)fs.fat_start + fs.fat_size) * FAT32_SECTOR_SIZE,
	       image + (usize)fs.fat_start * FAT32_SECTOR_SIZE,
	       (usize)fs.fat_size * FAT32_SECTOR_SIZE);

	/* A file with clusters: gone, its clusters free in both FATs, the others kept. */
	before = free_clusters();
	check(fat32_create(&fs, "DEL.TXT", data, 1500, &f) == 0 && free_clusters() == before - 3,
	      "delete: setup");
	u32 first = f.first_cluster;

	check(fat32_delete(&fs, "del.txt") == 0 && fat32_find(&fs, "DEL.TXT", &f) != 0 &&
		  free_clusters() == before && entry_in(0, first) == 0 && fats_agree(),
	      "delete: a file or its clusters remain");
	check(fat32_find(&fs, "FILE23.TXT", &f) == 0 && fat32_find(&fs, "HELLO.TXT", &f) == 0,
	      "delete: another file is lost");
	check(fat32_create(&fs, "DEL.TXT", data, 10, NULL) == 0 && file_is("DEL.TXT", data, 10),
	      "delete: the name cannot be used again");

	/* An empty file (no chain). */
	check(fat32_create(&fs, "ZERO.TXT", NULL, 0, NULL) == 0 &&
		  fat32_delete(&fs, "ZERO.TXT") == 0 && fat32_find(&fs, "ZERO.TXT", &f) != 0,
	      "delete: an empty file remains");

	/* Long-name parts just before the entry go with it. */
	check(fat32_create(&fs, "LONG.TXT", data, 5, NULL) == 0, "lfn: setup");
	u8 *e = root_entry_named("LONG    TXT");
	bool room =
	    e && (usize)(e - image) % FAT32_SECTOR_SIZE <= FAT32_SECTOR_SIZE - 64 && e[32] == 0;

	if (room) {
		memcpy(e + 32, e, 32); /* the short entry moves on; a long-name part before it */
		memset(e, 0, 32);
		e[0] = 0x41; /* part 1, the last part */
		e[11] = 0x0f;
		fs.cached = FAT32_NO_SECTOR;
		check(file_is("LONG.TXT", data, 5) && fat32_delete(&fs, "LONG.TXT") == 0 &&
			  e[32] == 0xe5 && e[0] == 0xe5,
		      "lfn: a long-name part is left behind");
	}
	check(room, "lfn: no room to set up the long-name part");

	/* Refused, with nothing written: a missing file, a bad name, a directory, and an
	 * entry whose chain is the root directory's. */
	u64 w = writes;

	check(fat32_delete(&fs, "NONE.TXT") != 0 && fat32_delete(&fs, "BAD NAME") != 0,
	      "delete: a missing file or a bad name accepted");
	e = root_entry_named("FILE09  TXT");
	if (e) {
		u8 saved[32];

		memcpy(saved, e, sizeof(saved));
		e[11] |= 0x10;
		fs.cached = FAT32_NO_SECTOR;
		check(fat32_delete(&fs, "FILE09.TXT") != 0, "delete: a directory deleted");
		memcpy(e, saved, sizeof(saved));
		e[20] = (u8)(fs.root_cluster >> 16);
		e[21] = (u8)(fs.root_cluster >> 24);
		e[26] = (u8)fs.root_cluster;
		e[27] = (u8)(fs.root_cluster >> 8);
		fs.cached = FAT32_NO_SECTOR;
		check(fat32_delete(&fs, "FILE09.TXT") != 0,
		      "delete: the root directory's chain freed");
		memcpy(e, saved, sizeof(saved));
		fs.cached = FAT32_NO_SECTOR;
	}
	check(e && writes == w && fat32_find(&fs, "FILE09.TXT", &f) == 0,
	      "delete: a refused call wrote");

	/* A power cut: the file is whole (its chain untouched) or gone; clusters not freed
	 * are lost space, and the other files are untouched. */
	bool finished = false;

	for (long cut = 0; cut < 20 && !finished; cut++) {
		char n[] = "PCnn.TXT";

		n[2] = (char)('0' + cut / 10);
		n[3] = (char)('0' + cut % 10);
		check(mounts(), "cut: remount");
		check(fat32_create(&fs, n, data + cut, 1500, &f) == 0, "cut: setup");
		u32 c0 = f.first_cluster;

		writes_left = cut;
		int r = fat32_delete(&fs, n);

		writes_left = -1;
		check(mounts(), "cut: remount after");
		if (fat32_find(&fs, n, &f) == 0)
			check(r != 0 && file_is(n, data + cut, 1500) && chain_length(c0) == 3,
			      "cut: a file still there is damaged");
		check(fat32_find(&fs, "FILE23.TXT", &f) == 0 && chain_length(f.first_cluster) == 1,
		      "cut: another file damaged");
		finished = r == 0;
	}
	check(finished, "cut: delete never finished");
	disk.read_only = true;
	check(mounts(), "delete: remount read-only");
}

/* Whether the directory cluster c holds "." (pointing at c) and ".." and nothing else. */
static bool dir_is_fresh(u32 c)
{
	const u8 *d = cluster_data(c);

	return c >= 2u && c - 2u < fs.clusters && chain_length(c) == 1 &&
	       bytes_equal(d, (const u8 *)".          ", 11) && (get32(d + 26) & 0xffffu) == c &&
	       bytes_equal(d + 32, (const u8 *)"..         ", 11) && d[64] == 0;
}

/* Writing, part 3b: creating and removing directories. */
static void test_dirs(void)
{
	static u8 data[64];
	struct fat32_file f, g;
	char name[FAT32_NAME_SIZE];
	u32 before;

	check(fat32_mkdir(&fs, "DOCS", &f) != 0, "mkdir: a read-only disk is written");
	disk.read_only = false;
	check(mounts(), "mkdir: remount");
	memcpy(image + ((usize)fs.fat_start + fs.fat_size) * FAT32_SECTOR_SIZE,
	       image + (usize)fs.fat_start * FAT32_SECTOR_SIZE,
	       (usize)fs.fat_size * FAT32_SECTOR_SIZE);
	before = free_clusters();

	/* A new directory: one cluster holding "." and "..", listed and found as one. */
	check(fat32_mkdir(&fs, "docs", &f) == 0 && f.directory && f.size == 0 &&
		  chain_length(f.first_cluster) == 1 && free_clusters() == before - 1 &&
		  fats_agree(),
	      "mkdir: the directory is wrong");
	u8 *d = cluster_data(f.first_cluster);

	check(bytes_equal(d, (const u8 *)".          ", 11) && d[11] == 0x10 &&
		  (get32(d + 26) & 0xffffu) == f.first_cluster && get32(d + 20) % 65536u == 0 &&
		  bytes_equal(d + 32, (const u8 *)"..         ", 11) && d[43] == 0x10 &&
		  (get32(d + 52) >> 16) == 0 && d[64] == 0,
	      "mkdir: \".\" or \"..\" is wrong");
	bool listed = false;

	for (u32 i = 0; fat32_readdir(&fs, i, name, &g) == 0; i++)
		listed |=
		    str_equal(name, "DOCS") && g.directory && g.first_cluster == f.first_cluster;
	check(listed, "mkdir: the directory is not listed");

	/* The name is taken, and file calls refuse a directory; nothing written. */
	u64 w = writes;

	check(fat32_mkdir(&fs, "DOCS", NULL) != 0 && fat32_mkdir(&fs, "HELLO.TXT", NULL) != 0 &&
		  fat32_mkdir(&fs, "BAD NAME", NULL) != 0 &&
		  fat32_create(&fs, "DOCS", data, 1, NULL) != 0 &&
		  fat32_write(&fs, "DOCS", 0, data, 1, NULL) != 0 &&
		  fat32_delete(&fs, "DOCS") != 0 && fat32_rmdir(&fs, "HELLO.TXT") != 0 &&
		  fat32_rmdir(&fs, "NONE") != 0,
	      "dirs: a taken name or the wrong kind of entry accepted");

	/* Not empty: a file in it (by hand, as there is no subdirectory writing yet). A
	 * deleted entry or a long-name part alone does not count. */
	memcpy(d + 64, "INNER   TXT", 11);
	d[75] = 0x20;
	fs.cached = FAT32_NO_SECTOR;
	check(fat32_rmdir(&fs, "DOCS") != 0 && writes == w,
	      "rmdir: a directory with a file removed");
	d[64] = 0xe5;
	memset(d + 96, 0, 32);
	d[96] = 0x41;
	d[107] = 0x0f;
	fs.cached = FAT32_NO_SECTOR;
	u32 c = f.first_cluster;

	check(fat32_rmdir(&fs, "DOCS") == 0 && fat32_find(&fs, "DOCS", &g) != 0 &&
		  entry_in(0, c) == 0 && free_clusters() == before && fats_agree(),
	      "rmdir: an empty directory or its cluster remains");

	/* A directory spanning two clusters with a file in the second is not empty. */
	check(fat32_mkdir(&fs, "TWO", &f) == 0, "two: mkdir");
	u32 more = 0;

	check(fat32_alloc_chain(&fs, 1, &more) == 0, "two: alloc");
	memset(cluster_data(more), 0, fs.sec_per_clus * FAT32_SECTOR_SIZE);
	memset(cluster_data(f.first_cluster) + 64, 0xe5, 1); /* the first: free entries only */
	for (u32 off = 64; off < fs.sec_per_clus * FAT32_SECTOR_SIZE; off += 32)
		cluster_data(f.first_cluster)[off] = 0xe5;
	memcpy(cluster_data(more), "DEEP    TXT", 11);
	put32(fat_entry(f.first_cluster), more);
	fs.cached = FAT32_NO_SECTOR;
	check(fat32_rmdir(&fs, "TWO") != 0, "two: a file in a second cluster missed");
	cluster_data(more)[0] = 0;
	fs.cached = FAT32_NO_SECTOR;
	check(fat32_rmdir(&fs, "TWO") == 0 && entry_in(0, more) == 0 &&
		  entry_in(0, f.first_cluster) == 0,
	      "two: an empty two-cluster directory not removed");

	/* Power cuts: the directory is whole or absent, the other files untouched. */
	bool made = false, removed = false;

	for (long cut = 0; cut < 20 && !made; cut++) {
		check(mounts(), "cut: remount");
		writes_left = cut;
		int r = fat32_mkdir(&fs, "CUTDIR", NULL);

		writes_left = -1;
		check(mounts(), "cut: remount after");
		if (fat32_find(&fs, "CUTDIR", &f) == 0)
			check(f.directory && dir_is_fresh(f.first_cluster),
			      "cut: a half-made directory");
		else
			check(r != 0, "cut: mkdir succeeded but the directory is missing");
		check(fat32_find(&fs, "FILE23.TXT", &g) == 0 && chain_length(g.first_cluster) == 1,
		      "cut: another file damaged");
		made = r == 0;
		if (!made && fat32_find(&fs, "CUTDIR", &f) == 0)
			check(fat32_rmdir(&fs, "CUTDIR") == 0,
			      "cut: a directory cannot be removed");
	}
	check(made, "cut: mkdir never finished");
	for (long cut = 0; cut < 20 && !removed; cut++) {
		check(mounts(), "cut: remount");
		check(fat32_find(&fs, "CUTDIR", &f) == 0 || fat32_mkdir(&fs, "CUTDIR", NULL) == 0,
		      "cut: setup");
		writes_left = cut;
		int r = fat32_rmdir(&fs, "CUTDIR");

		writes_left = -1;
		check(mounts(), "cut: remount after");
		if (fat32_find(&fs, "CUTDIR", &f) == 0)
			check(r != 0 && dir_is_fresh(f.first_cluster),
			      "cut: a half-removed directory");
		removed = r == 0;
	}
	check(removed, "cut: rmdir never finished");
	disk.read_only = true;
	check(mounts(), "dirs: remount read-only");
}

/* Writing, part 3c: the FSInfo hints. */
static u8 *fsinfo_sector(void)
{
	return image + 1u * FAT32_SECTOR_SIZE; /* BPB_FSInfo is 1 in images from mkfat32 */
}

/* Whether the disk's count is unknown or exactly right. */
static bool count_honest(void)
{
	u32 c = get32(fsinfo_sector() + 488);

	return c == 0xffffffffu || c == free_clusters();
}

static void test_fsinfo(void)
{
	static u8 data[2048];
	u8 *fi = fsinfo_sector(), saved[FAT32_SECTOR_SIZE];
	struct fat32_file f;

	for (u32 i = 0; i < sizeof(data); i++)
		data[i] = (u8)(i ^ 0x33u);
	check(get32(image + 48) % 65536u == 1 && get32(fi) == 0x41615252u,
	      "fsinfo: no FSInfo sector");
	disk.read_only = false;
	check(mounts(), "fsinfo: remount");
	memcpy(image + ((usize)fs.fat_start + fs.fat_size) * FAT32_SECTOR_SIZE,
	       image + (usize)fs.fat_start * FAT32_SECTOR_SIZE,
	       (usize)fs.fat_size * FAT32_SECTOR_SIZE);

	/* Hints in range are taken. */
	put32(fi + 488, free_clusters());
	put32(fi + 492, 100);
	check(mounts() && fs.fsinfo == 1 && fs.free_count == free_clusters() && fs.next_free == 100,
	      "fsinfo: valid hints not taken");

	/* Each call leaves the right count and the next-free hint on the disk. */
	check(fat32_create(&fs, "INFO.TXT", data, 1500, &f) == 0 && !fs.fsinfo_dirty &&
		  get32(fi + 488) == free_clusters() && get32(fi + 492) == fs.next_free,
	      "fsinfo: create leaves a wrong count");
	check(fat32_write(&fs, "INFO.TXT", 1500, data, 2000, NULL) == 0 &&
		  get32(fi + 488) == free_clusters(),
	      "fsinfo: write leaves a wrong count");
	check(fat32_mkdir(&fs, "INFODIR", NULL) == 0 && get32(fi + 488) == free_clusters() &&
		  fat32_rmdir(&fs, "INFODIR") == 0 && get32(fi + 488) == free_clusters(),
	      "fsinfo: mkdir or rmdir leaves a wrong count");
	check(fat32_delete(&fs, "INFO.TXT") == 0 && get32(fi + 488) == free_clusters() &&
		  fs.free_count == free_clusters(),
	      "fsinfo: delete leaves a wrong count");
	check(get32(fi) == 0x41615252u && get32(fi + 484) == 0x61417272u &&
		  get32(fi + 508) == 0xaa550000u,
	      "fsinfo: signatures damaged");

	/* Chains alone: unknown on the disk until fat32_sync. */
	u32 c = 0;

	check(fat32_alloc_chain(&fs, 2, &c) == 0 && fs.fsinfo_dirty &&
		  get32(fi + 488) == 0xffffffffu && fat32_sync(&fs) == 0 &&
		  get32(fi + 488) == free_clusters() && fat32_free_chain(&fs, c) == 2 &&
		  fat32_sync(&fs) == 0 && get32(fi + 488) == free_clusters(),
	      "fsinfo: alloc, free and sync leave a wrong count");

	/* Power cuts: the disk's count is unknown or right, never wrong. */
	bool finished = false;

	for (long cut = 0; cut < 30 && !finished; cut++) {
		char n[] = "FInn.TXT";

		n[2] = (char)('0' + cut / 10);
		n[3] = (char)('0' + cut % 10);
		check(mounts(), "cut: remount");
		writes_left = cut;
		int r = fat32_create(&fs, n, data, 1500, NULL);

		writes_left = -1;
		check(count_honest(), "cut: the disk's free count is wrong");
		finished = r == 0;
	}
	check(finished, "cut: create never finished");

	/* Hints out of range, or a damaged FSInfo sector, are not used. */
	memcpy(saved, fi, sizeof(saved));
	put32(fi + 488, fs.clusters + 1u);
	put32(fi + 492, fs.clusters + 2u);
	check(mounts() && fs.fsinfo == 1 && fs.free_count == FAT32_FREE_UNKNOWN &&
		  fs.next_free == 2,
	      "fsinfo: out-of-range hints taken");
	memcpy(fi, saved, sizeof(saved));
	put32(fi, 0x41615253u);
	check(mounts() && fs.fsinfo == 0 && fs.free_count == FAT32_FREE_UNKNOWN,
	      "fsinfo: a bad signature accepted");
	check(fat32_create(&fs, "NOINFO.TXT", data, 10, NULL) == 0 && get32(fi) == 0x41615253u &&
		  bytes_equal(fi + 4, saved + 4, FAT32_SECTOR_SIZE - 4),
	      "fsinfo: a damaged FSInfo sector was written");
	memcpy(fi, saved, sizeof(saved));
	for (u32 off = 484; off <= 508; off += 24) {
		fi[off] ^= 1u;
		check(mounts() && fs.fsinfo == 0,
		      "fsinfo: a bad middle or trailing signature accepted");
		fi[off] ^= 1u;
	}

	/* A valid-looking FSInfo sector past the reserved area (in a free data cluster). */
	u32 spare = 2;

	while (spare < fs.clusters + 2u && entry_in(0, spare) != 0)
		spare++;
	u32 sector = fs.data_start + (spare - 2u) * fs.sec_per_clus;
	u8 b48 = image[48], b49 = image[49];

	check(sector < 65536u, "fsinfo: no free cluster in reach");
	memcpy(cluster_data(spare), saved, FAT32_SECTOR_SIZE);
	image[48] = (u8)sector;
	image[49] = (u8)(sector >> 8);
	check(mounts() && fs.fsinfo == 0,
	      "fsinfo: an FSInfo sector outside the reserved area used");
	image[48] = b48;
	image[49] = b49;
	memset(cluster_data(spare), 0, FAT32_SECTOR_SIZE);

	/* A read-only mount writes nothing. */
	disk.read_only = true;
	u64 w = writes;

	check(mounts() && writes == w, "fsinfo: a read-only mount wrote");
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
		  bytes_equal((const u8 *)fs.label, (const u8 *)"WYRMOS TEST", 11),
	      "mount: wrong volume label");
	test_files(argv[2]);
	test_readdir();
	test_names();
	test_chains();
	test_boot_sector();
	test_alloc();
	test_create();
	test_write();
	test_delete();
	test_dirs();
	test_fsinfo();

	if (failures) {
		printf("fat32_test: %d failure(s)\n", failures);
		return 1;
	}
	puts("fat32_test: all passed");
	return 0;
}
