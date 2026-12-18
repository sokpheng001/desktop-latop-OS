<!--
  Project: Wyrm OS
  Date: 2026-11-25
  Authors: kwan, oda, sokpheng001
-->

# `lib/`

Freestanding support library: `memset`, `memcpy`, `strlen`, `kprintf`, the Device Tree reader (memory, devices and `/chosen` properties such as the boot loader's random seed), the Wyrm OS bitmap font (`font.c`, our own 5x8 glyphs), CRC-32 (`crc32.c`, for GPT partition tables), SHA-3/SHAKE (`sha3.c`, FIPS 202) and ML-KEM (FIPS 203): its building blocks (`mlkem.c`: NTT, compression, encoding, sampling) ML-KEM-1024 key establishment (`mlkem1024.c`), and the ML-DSA building blocks (`mldsa.c`, FIPS 204: NTT, rounding, hints, sampling, encoding) with ML-DSA-87 key generation, signing and verification (`mldsa87.c`), and the SLH-DSA building blocks (`slhdsa.c`, FIPS 205, SLH-DSA-SHAKE-256s: addresses, SHAKE hash functions, WOTS+, XMSS trees and the hypertree, FORS, key generation, signing and verification; pure SLH-DSA with contexts), and ChaCha20-Poly1305 authenticated encryption (`chacha20poly1305.c`, RFC 8439: ChaCha20, Poly1305 and the AEAD, constant time; a message is decrypted only after its tag checks out), the base of the post-quantum cryptography in docs/SECURITY.md §7. `acpi.c` finds and checks ACPI tables for every architecture (the root pointer, the XSDT or RSDT, and each table's length and checksum before any field is used), and reads the serial port from the SPCR, the GIC from the MADT and the timers' interrupts from the GTDT for 64-bit ARM machines; it also finds the DSDT through the FADT. `aml.c` reads two things from ACPI Machine Language without interpreting it: the `\_S5` sleep type values, and simple memory-mapped devices (a string `_HID` and the registers and interrupt in their `_CRS`).
