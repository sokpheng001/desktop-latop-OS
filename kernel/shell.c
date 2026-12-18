/*
 * Project: Wyrm OS
 * Date: 2026-12-01
 * Authors: kwan, oda, sokpheng001
 *
 * Kernel shell. Input comes from the keyboard (keyboard.h) and the serial console
 * (hal_console_getc), so it works with a screen and keyboard as well as over a serial
 * line. Typed characters are echoed; Backspace erases. Programs started with "run"
 * get only the console permission and the shell waits for them to end.
 */

#include "shell.h"
#include "arch.h"
#include "console.h"
#include "exec.h"
#include "hal.h"
#include "keyboard.h"
#include "lib/kprintf.h"
#include "lib/string.h"
#include "perm.h"
#include "pmm.h"
#include "thread.h"
#include "time.h"
#include "user.h"
#include "version.h"

/* Words a command line is split into (the command and its arguments). */
#define SHELL_MAX_ARGS 4u

/* Characters from a serial terminal: Enter sends CR, Backspace often sends DEL. */
#define CH_CR  '\r'
#define CH_DEL 0x7f

/* Bytes cat reads at a time. */
#define SHELL_CAT_CHUNK 512u

static struct fat32 *shell_fs;

/* The next typed character, waiting (CPU asleep) until there is one. */
static char read_char(void)
{
	for (;;) {
		int c = keyboard_getc();

		/* The keyboard goes only to the focused window: not ours, the key is not for
		 * us (the serial terminal is not a window and always reaches the shell). */
		if (c >= 0 && !console_has_focus())
			continue;
		if (c < 0)
			c = hal_console_getc();
		if (c == CH_CR)
			return '\n';
		if (c == CH_DEL)
			return '\b';
		if (c >= 0)
			return (char)c;
		/* The timer tick (or a keyboard interrupt) wakes us up again. */
		arch_wait_for_interrupt();
	}
}

/* Read one line into line (echoing it); returns its length. */
static usize read_line(char *line)
{
	usize n = 0;

	for (;;) {
		char c = read_char();

		if (c == '\n') {
			kprintf("\n");
			line[n] = '\0';
			return n;
		}
		if (c == '\b') {
			if (n > 0) {
				n--;
				kprintf("\b \b");
			}
		} else if ((c >= ' ' && c <= '~') && n < SHELL_LINE - 1) {
			line[n++] = c;
			kprintf("%c", c);
		}
	}
}

/* Split line in place at spaces; returns the number of words put in argv. */
static u32 split(char *line, char *argv[SHELL_MAX_ARGS])
{
	u32 argc = 0;

	while (*line && argc < SHELL_MAX_ARGS) {
		while (*line == ' ')
			*line++ = '\0';
		if (!*line)
			break;
		argv[argc++] = line;
		while (*line && *line != ' ')
			line++;
	}
	return argc;
}

static bool equal(const char *a, const char *b)
{
	while (*a && *a == *b) {
		a++;
		b++;
	}
	return *a == *b;
}

/* A decimal number, or false if s is not one. */
static bool parse_u64(const char *s, u64 *out)
{
	u64 v = 0;

	if (!*s)
		return false;
	for (; *s; s++) {
		if (*s < '0' || *s > '9')
			return false;
		v = v * 10 + (u64)(*s - '0');
	}
	*out = v;
	return true;
}

static bool need_fs(void)
{
	if (!shell_fs)
		kprintf("no disk\n");
	return shell_fs != NULL;
}

static void cmd_help(void)
{
	kprintf("Commands:\n"
		"  help             this list\n"
		"  version          the OS version\n"
		"  uptime           time since boot\n"
		"  mem              free memory\n"
		"  echo TEXT        print TEXT\n"
		"  clear            empty the screen\n"
		"  desktop          show the desktop, with this console in a window\n"
		"  about            on the desktop: open the About window\n"
		"  ls               files on the disk\n"
		"  cat FILE         print a file\n"
		"  run PROGRAM [N]  run a program from the disk with argument N\n"
		"  poweroff         switch the machine off\n"
		"  reboot           restart the machine\n");
}

static void cmd_ls(void)
{
	char name[FAT32_NAME_SIZE];
	struct fat32_file f;
	u32 i = 0;
	int r;

	if (!need_fs())
		return;
	while ((r = fat32_readdir(shell_fs, i, name, &f)) == 0) {
		if (f.directory)
			kprintf("   <dir>  %s\n", name);
		else
			kprintf("%8u  %s\n", f.size, name);
		i++;
	}
	if (r < 0)
		kprintf("ls: cannot read the disk\n");
	else
		kprintf("%u file%s\n", i, i == 1 ? "" : "s");
}

static void cmd_cat(const char *name)
{
	static char buf[SHELL_CAT_CHUNK];
	struct fat32_file f;
	char last = '\n';

	if (!need_fs())
		return;
	if (fat32_find(shell_fs, name, &f) != 0 || f.directory) {
		kprintf("cat: no file %s\n", name);
		return;
	}
	for (u32 off = 0; off < f.size; off += SHELL_CAT_CHUNK) {
		long n = fat32_read(shell_fs, &f, off, buf, SHELL_CAT_CHUNK);

		if (n <= 0) {
			kprintf("\ncat: cannot read %s\n", name);
			return;
		}
		/* A file on a disk is not trusted: no terminal control bytes reach the console. */
		console_write_untrusted(buf, (usize)n);
		last = buf[n - 1];
	}
	if (last != '\n')
		kprintf("\n");
}

static void cmd_run(const char *name, u64 arg)
{
	if (!need_fs())
		return;

	/* name stays valid: the line it points into is not reused until the program ends. */
	struct user_proc *p = exec_file(shell_fs, name, arg, PERM_CONSOLE);

	if (!p) {
		kprintf("run: cannot start %s\n", name);
		return;
	}
	while (!p->exited)
		thread_yield();
	kprintf("[%s exited with code %d]\n", name, p->exit_code);
	user_release(p);
}

static void run_command(char *line)
{
	char *argv[SHELL_MAX_ARGS];
	u32 argc = split(line, argv);
	u64 arg = 0;

	if (argc == 0)
		return;
	if (equal(argv[0], "help")) {
		cmd_help();
	} else if (equal(argv[0], "version")) {
		kprintf("%s %s\n", WYRM_NAME, WYRM_VERSION);
	} else if (equal(argv[0], "uptime")) {
		u64 ms = time_uptime_ms();

		kprintf("up %lu.%03lu s\n", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000));
	} else if (equal(argv[0], "mem")) {
		usize free = pmm_free_count(), total = pmm_total_count();

		kprintf("%lu of %lu pages free (%lu of %lu MiB)\n", (unsigned long)free,
			(unsigned long)total, (unsigned long)(free * PMM_PAGE_SIZE >> 20),
			(unsigned long)(total * PMM_PAGE_SIZE >> 20));
	} else if (equal(argv[0], "echo")) {
		for (u32 i = 1; i < argc; i++)
			kprintf("%s%s", argv[i], i + 1 < argc ? " " : "");
		kprintf("\n");
	} else if (equal(argv[0], "clear") && argc == 1) {
		console_clear();
	} else if (equal(argv[0], "desktop") && argc == 1) {
		if (!console_desktop())
			kprintf("desktop: needs a screen with a back buffer\n");
	} else if (equal(argv[0], "about") && argc == 1) {
		if (!console_about())
			kprintf("about: only on the desktop\n");
	} else if (equal(argv[0], "poweroff") && argc == 1) {
		kprintf("Switching off\n");
		hal_poweroff();
		arch_irq_enable(); /* still here: the keyboard must work again */
		kprintf("poweroff: this machine cannot be switched off by the OS (yet)\n");
	} else if (equal(argv[0], "reboot") && argc == 1) {
		kprintf("Restarting\n");
		hal_reboot();
		arch_irq_enable();
		kprintf("reboot: this machine cannot be restarted by the OS (yet)\n");
	} else if (equal(argv[0], "ls")) {
		cmd_ls();
	} else if (equal(argv[0], "cat") && argc == 2) {
		cmd_cat(argv[1]);
	} else if (equal(argv[0], "run") &&
		   (argc == 2 || (argc == 3 && parse_u64(argv[2], &arg)))) {
		cmd_run(argv[1], arg);
	} else {
		kprintf("%s: unknown command or wrong arguments (try help)\n", argv[0]);
	}
}

void shell_run(struct fat32 *fs)
{
	static char line[SHELL_LINE];

	shell_fs = fs;
	kprintf("Shell:  type help for the commands\n");
	for (;;) {
		kprintf(SHELL_PROMPT);
		read_line(line);
		run_command(line);
	}
}
