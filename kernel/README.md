<!--
  Project: OS-001
  Date: 2026-11-25
  Authors: kwan, oda, sokpheng001
-->

# `kernel/`

Architecture-independent kernel code (`kernel_main`, scheduler, memory management). No direct hardware access here: use the HAL (`include/hal.h`).

After boot, the normal kernel runs `HELLO.BIN` from the disk and then the shell (`shell.c`) on its main thread: type `help` at the `os-001> ` prompt, on the screen with the keyboard or over the serial console.
