<!--
  Project: OS-001
  Date: 2026-11-25
  Authors: kwan, oda, sokpheng001
-->

# `lib/`

Freestanding support library: `memset`, `memcpy`, `strlen`, `kprintf`, the Device Tree reader (memory, devices and `/chosen` properties such as the boot loader's random seed), the OS-001 bitmap font (`font.c`, our own 5x8 glyphs), CRC-32 (`crc32.c`, for GPT partition tables), SHA-3/SHAKE (`sha3.c`, FIPS 202) and ML-KEM (FIPS 203): its building blocks (`mlkem.c`: NTT, compression, encoding, sampling) ML-KEM-1024 key establishment (`mlkem1024.c`), and the ML-DSA building blocks (`mldsa.c`, FIPS 204: NTT, rounding, hints, sampling, encoding) with ML-DSA-87 key generation, signing and verification (`mldsa87.c`), and the SLH-DSA building blocks (`slhdsa.c`, FIPS 205, SLH-DSA-SHAKE-256s: addresses, SHAKE hash functions, WOTS+, XMSS trees and the hypertree, FORS, key generation, signing and verification; pure SLH-DSA with contexts), the base of the post-quantum cryptography in docs/SECURITY.md §7.
