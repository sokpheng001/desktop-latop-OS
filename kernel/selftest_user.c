/*
 * Project: Wyrm OS
 * Date: 2026-12-03
 * Authors: kwan, oda, sokpheng001
 *
 * The user-mode self-test (make KERNEL_TEST=user), shared by every architecture. The
 * programs come from arch/<arch>/user_selftest.S: each architecture writes the same
 * programs with its own instructions and system call convention.
 */

#include "file.h"
#include "heap.h"
#include "lib/kprintf.h"
#include "perm.h"
#include "keys.h"
#include "pmm.h"
#include "selftest.h"
#include "thread.h"
#include "user.h"

#if defined(KERNEL_TEST_USER)
extern const char user_hello_start[], user_hello_end[];
extern const char user_bad_start[], user_bad_end[];
extern const char user_peek_start[], user_peek_end[];
extern const char user_priv_start[], user_priv_end[];
extern const char user_twin_start[], user_twin_end[];
extern const char user_perm_start[], user_perm_end[];
extern const char user_server_start[], user_server_end[];
extern const char user_client_start[], user_client_end[];
extern const char user_quitter_start[], user_quitter_end[];
extern const char user_lonely_start[], user_lonely_end[];
extern const char user_vault_start[], user_vault_end[];
extern const char user_files_start[], user_files_end[];
extern const char user_peek_addr_offset[]; /* an offset, not an address */
extern char kernel_start[];

#define SELFTEST_USER_EXIT	 7
#define SELFTEST_TWIN_A		 11u
#define SELFTEST_TWIN_B		 22u
#define SELFTEST_PERM_EXIT	 9
#define SELFTEST_CLIENTS	 2u
#define SELFTEST_CLIENT_REQUESTS 3u
#define SELFTEST_CLIENT_EXIT	 5
#define SELFTEST_LONELY_EXIT	 6
#define SELFTEST_VAULT_EXIT	 8
/* A bit outside PERM_ALL: user_spawn must ignore it. */
#define SELFTEST_PERM_BOGUS	 (1u << 31)

/* HELLO.TXT's size as the kernel reads it through a table of its own, or -1. */
static long selftest_hello_size(void)
{
	struct file_slot table[FILE_MAX_OPEN] = {0};
	u8 buf[64];
	long fd = file_open(table, "HELLO.TXT"), total = 0, n;

	if (fd < 0)
		return -1;
	while ((n = file_read(table, (u64)fd, buf, sizeof(buf))) > 0)
		total += n;
	file_close(table, (u64)fd);
	return n < 0 ? -1 : total;
}

/* Run the programs to the end; true if each ended the way it must. */
static bool user_round(void)
{
	/* The peek program reads the u64 at its offset as the address to load from. */
	usize peek_size = (usize)(user_peek_end - user_peek_start);
	u8 *peek = kmalloc(peek_size);

	if (!peek)
		return false;
	for (usize i = 0; i < peek_size; i++)
		peek[i] = (u8)user_peek_start[i];
	*(u64 *)(peek + (uptr)user_peek_addr_offset) = (u64)(uptr)kernel_start;

	usize twin_size = (usize)(user_twin_end - user_twin_start);
	struct user_proc *hello = user_spawn(
	    "hello", user_hello_start, (usize)(user_hello_end - user_hello_start), 0, PERM_CONSOLE);
	struct user_proc *bad = user_spawn("bad", user_bad_start,
					   (usize)(user_bad_end - user_bad_start), 0, PERM_CONSOLE);
	struct user_proc *snoop = user_spawn("peek", peek, peek_size, 0, PERM_CONSOLE);
	struct user_proc *priv = user_spawn(
	    "priv", user_priv_start, (usize)(user_priv_end - user_priv_start), 0, PERM_CONSOLE);
	struct user_proc *twin_a =
	    user_spawn("twin-a", user_twin_start, twin_size, SELFTEST_TWIN_A, PERM_CONSOLE);
	struct user_proc *twin_b =
	    user_spawn("twin-b", user_twin_start, twin_size, SELFTEST_TWIN_B, PERM_CONSOLE);
	struct user_proc *perm =
	    user_spawn("perm", user_perm_start, (usize)(user_perm_end - user_perm_start), 0,
		       PERM_CONSOLE | SELFTEST_PERM_BOGUS);
	bool ok = hello && bad && snoop && priv && twin_a && twin_b && perm;

	/* Message passing: a server with two clients, and a send to a program that quits. */
	struct user_proc *server =
	    user_spawn("server", user_server_start, (usize)(user_server_end - user_server_start),
		       SELFTEST_CLIENTS * SELFTEST_CLIENT_REQUESTS, PERM_CONSOLE);
	struct user_proc *client[SELFTEST_CLIENTS] = {NULL};
	usize client_size = (usize)(user_client_end - user_client_start);

	for (u32 i = 0; server && i < SELFTEST_CLIENTS; i++)
		client[i] =
		    user_spawn("client", user_client_start, client_size, server->pid, PERM_CONSOLE);
	struct user_proc *quitter =
	    user_spawn("quitter", user_quitter_start,
		       (usize)(user_quitter_end - user_quitter_start), 0, PERM_CONSOLE);
	struct user_proc *lonely = quitter
				       ? user_spawn("lonely", user_lonely_start,
						    (usize)(user_lonely_end - user_lonely_start),
						    quitter->pid, PERM_CONSOLE)
				       : NULL;

	/* The key store: the program ends still holding keys, which must be wiped. */
	struct user_proc *vault = user_spawn(
	    "vault", user_vault_start, (usize)(user_vault_end - user_vault_start), 0, PERM_CONSOLE);

	/* Files: it ends with the number of bytes of HELLO.TXT it read. */
	struct user_proc *files =
	    user_spawn("files", user_files_start, (usize)(user_files_end - user_files_start), 0,
		       PERM_CONSOLE | PERM_FILES);
	long hello_size = selftest_hello_size();

	ok = ok && server && quitter && lonely && vault && files && hello_size > 0;
	for (u32 i = 0; i < SELFTEST_CLIENTS; i++)
		ok = ok && client[i];

	for (u32 spins = 0; ok && thread_count() > 1 && spins < 1000; spins++)
		thread_yield();
	ok = ok && thread_count() == 1 && hello->exited && hello->exit_code == SELFTEST_USER_EXIT &&
	     bad->exited && bad->exit_code == USER_EXIT_KILLED && snoop->exited &&
	     snoop->exit_code == USER_EXIT_KILLED && priv->exited &&
	     priv->exit_code == USER_EXIT_KILLED && twin_a->exited &&
	     twin_a->exit_code == SELFTEST_TWIN_A && twin_b->exited &&
	     twin_b->exit_code == SELFTEST_TWIN_B && perm->exited &&
	     perm->exit_code == SELFTEST_PERM_EXIT && server->exited &&
	     server->exit_code == (int)(SELFTEST_CLIENTS * SELFTEST_CLIENT_REQUESTS) &&
	     quitter->exited && quitter->exit_code == 0 && lonely->exited &&
	     lonely->exit_code == SELFTEST_LONELY_EXIT && vault->exited &&
	     vault->exit_code == SELFTEST_VAULT_EXIT && keys_count() == 0 && files->exited &&
	     files->exit_code == (int)hello_size;
	if (files && files->exited && files->exit_code != (int)hello_size)
		kprintf("Self-test: files program ended with %d, HELLO.TXT has %ld bytes\n",
			files->exit_code, hello_size);
	for (u32 i = 0; ok && i < SELFTEST_CLIENTS; i++)
		ok = client[i]->exited && client[i]->exit_code == SELFTEST_CLIENT_EXIT;
	if (hello)
		user_release(hello);
	if (bad)
		user_release(bad);
	if (snoop)
		user_release(snoop);
	if (priv)
		user_release(priv);
	if (twin_a)
		user_release(twin_a);
	if (twin_b)
		user_release(twin_b);
	if (perm)
		user_release(perm);
	if (server)
		user_release(server);
	for (u32 i = 0; i < SELFTEST_CLIENTS; i++)
		if (client[i])
			user_release(client[i]);
	if (quitter)
		user_release(quitter);
	if (lonely)
		user_release(lonely);
	if (vault)
		user_release(vault);
	if (files)
		user_release(files);
	kfree(peek);
	return ok;
}

/*
 * Free pages plus the pages the heap keeps for its size classes: every program page
 * and page table returns to the first, so this must not change across a round.
 */
static usize pages_not_lost(void)
{
	return pmm_free_count() + heap_page_count();
}

/* Two rounds, each of which must leave memory exactly as it was before the first. */
void selftest_user(void)
{
	usize live0 = heap_live_count();
	usize free0 = pages_not_lost();
	bool ok = user_round() && pages_not_lost() == free0;

	ok = ok && user_round();
	ok = ok && pages_not_lost() == free0 && heap_live_count() == live0;
	if (ok)
		kprintf("Self-test: user mode OK (exit code %d, three programs killed, twins kept "
			"separate memory, permissions enforced, messages delivered, keys of ended "
			"programs wiped, no leaks)\n",
			SELFTEST_USER_EXIT);
	else
		kprintf("Self-test: user mode FAILED (free %lu -> %lu, alive=%lu)\n",
			(unsigned long)free0, (unsigned long)pages_not_lost(),
			(unsigned long)thread_count());
}
#endif
