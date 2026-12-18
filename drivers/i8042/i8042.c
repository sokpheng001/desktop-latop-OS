/*
 * Project: Wyrm OS
 * Date: 2026-12-02
 * Authors: kwan, oda, sokpheng001
 *
 * i8042 PS/2 keyboard controller, from IBM's PC/AT Technical Reference (keyboard
 * controller commands, status and configuration byte). The controller translates the
 * keyboard's scancodes to set 1, whose make codes for the main keys (0x01-0x58) are the
 * key numbers of the keyboard layer (include/keyboard.h); a release is the make code
 * with bit 7 set, and 0xe0 starts a two-byte code for the extra keys. Every wait on the
 * controller is bounded, so a PC without one (some newer laptops) is detected rather
 * than hanging the boot.
 */

#include "arch/x86_64/io.h"
#include "drivers/i8042.h"
#include "keyboard.h"

#define I8042_DATA   0x60
#define I8042_STATUS 0x64 /* read */
#define I8042_CMD    0x64 /* write */

#define STATUS_OUT_FULL (1u << 0) /* a byte waits at the data port */
#define STATUS_IN_FULL	(1u << 1) /* the controller has not taken the last byte yet */
#define STATUS_AUX_DATA (1u << 5) /* the waiting byte is from the second (mouse) port */

#define CMD_READ_CONFIG	  0x20
#define CMD_WRITE_CONFIG  0x60
#define CMD_DISABLE_AUX	  0xa7
#define CMD_SELF_TEST	  0xaa
#define CMD_TEST_PORT1	  0xab
#define CMD_DISABLE_PORT1 0xad
#define RESET_POLLS	  100000u
#define CMD_PULSE_RESET	  0xfe /* pulse output port bit 0, the CPU reset line */
#define CMD_ENABLE_PORT1  0xae

#define SELF_TEST_OK 0x55
#define PORT_TEST_OK 0x00
#define KBD_ENABLE   0xf4 /* start sending scancodes */
#define KBD_ACK	     0xfa

#define CONFIG_PORT1_IRQ   (1u << 0)
#define CONFIG_PORT2_IRQ   (1u << 1)
#define CONFIG_PORT1_CLOCK (1u << 4) /* 1: port 1 disabled */
#define CONFIG_TRANSLATE   (1u << 6)

#define SC_EXTENDED  0xe0
#define SC_RELEASE   0x80
#define SC_LAST_MAIN 0x58
#define SC_E0_CTRL   0x1d /* 0xe0 0x1d: right Ctrl */

/* Polls before a wait gives up: far longer than any working controller needs. */
#define WAIT_POLLS 100000u

static bool extended;

static bool wait_write(void)
{
	for (u32 i = 0; i < WAIT_POLLS; i++)
		if (!(inb(I8042_STATUS) & STATUS_IN_FULL))
			return true;
	return false;
}

static int read_byte(void)
{
	for (u32 i = 0; i < WAIT_POLLS; i++)
		if (inb(I8042_STATUS) & STATUS_OUT_FULL)
			return inb(I8042_DATA);
	return -1;
}

static bool command(u8 cmd)
{
	if (!wait_write())
		return false;
	outb(I8042_CMD, cmd);
	return true;
}

static bool write_data(u8 v)
{
	if (!wait_write())
		return false;
	outb(I8042_DATA, v);
	return true;
}

static void flush(void)
{
	for (u32 i = 0; i < 64 && (inb(I8042_STATUS) & STATUS_OUT_FULL); i++)
		(void)inb(I8042_DATA);
}

bool i8042_init(void)
{
	/* No controller: the bus floats and every bit reads 1. */
	if (inb(I8042_STATUS) == 0xff)
		return false;
	if (!command(CMD_DISABLE_PORT1) || !command(CMD_DISABLE_AUX))
		return false;
	flush();

	if (!command(CMD_READ_CONFIG))
		return false;
	int config = read_byte();

	if (config < 0)
		return false;
	/* Interrupts off while testing; translation on (set 1 codes). */
	config = (config & ~(CONFIG_PORT1_IRQ | CONFIG_PORT2_IRQ)) | CONFIG_TRANSLATE;
	if (!command(CMD_WRITE_CONFIG) || !write_data((u8)config))
		return false;
	if (!command(CMD_SELF_TEST) || read_byte() != SELF_TEST_OK)
		return false;
	/* The self-test may reset the controller: write the configuration again. */
	if (!command(CMD_WRITE_CONFIG) || !write_data((u8)config))
		return false;
	if (!command(CMD_TEST_PORT1) || read_byte() != PORT_TEST_OK)
		return false;

	if (!command(CMD_ENABLE_PORT1) || !write_data(KBD_ENABLE) || read_byte() != KBD_ACK)
		return false;
	config = (config | CONFIG_PORT1_IRQ) & ~CONFIG_PORT1_CLOCK;
	if (!command(CMD_WRITE_CONFIG) || !write_data((u8)config))
		return false;
	flush();
	extended = false;
	return true;
}

static void scancode(u8 sc)
{
	if (sc == SC_EXTENDED) {
		extended = true;
		return;
	}
	bool pressed = !(sc & SC_RELEASE);
	u8 code = sc & (u8)~SC_RELEASE;

	if (extended) {
		extended = false;
		/* Of the extra keys only right Ctrl matters to the keyboard layer so far. */
		if (code == SC_E0_CTRL)
			keyboard_event(KEY_RIGHTCTRL, pressed);
		return;
	}
	if (code >= 1 && code <= SC_LAST_MAIN)
		keyboard_event(code, pressed);
}

void i8042_irq(void)
{
	u8 status;

	while ((status = inb(I8042_STATUS)) & STATUS_OUT_FULL) {
		u8 b = inb(I8042_DATA);

		if (!(status & STATUS_AUX_DATA))
			scancode(b);
	}
}

void i8042_reset_cpu(void)
{
	/* Wait (bounded) until the controller can take a command; no controller reads 0xff. */
	for (u32 i = 0; i < RESET_POLLS && (inb(I8042_STATUS) & STATUS_IN_FULL); i++)
		;
	outb(I8042_CMD, CMD_PULSE_RESET);
}
