/*
 * Project: Wyrm OS
 * Date: 2026-12-09
 * Authors: kwan, oda, sokpheng001
 *
 * Host tool: SLH-DSA-SHAKE-256s keys and signatures for the boot chain (FIPS 205, through
 * lib/slhdsa.c, the same code the loader will verify with).
 *
 * Usage:
 *   slhsign keygen PUBLIC SECRET        new key pair from the host's random source
 *                                       (/dev/urandom); never overwrites a key, and the
 *                                       secret key file is readable by its owner only
 *   slhsign sign SECRET FILE SIG        sign FILE (pure SLH-DSA, context "Wyrm OS kernel")
 *   slhsign verify PUBLIC FILE SIG      exit 0 if SIG is a valid signature of FILE
 *   slhsign pubkey-c PUBLIC OUT         write the public key as C source (the array
 *                                       kernel_sig_pubkey of include/kernel_sig.h), built
 *                                       into the loader
 *
 * Signing is deterministic (FIPS 205 allows it): the same file and key always give the
 * same signature, so builds stay reproducible. Secret material is wiped before exit.
 */

/* Our freestanding types first; the host headers then bring their own NULL. */
#include "kernel_sig.h"
#undef NULL

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char CONTEXT[] = KERNEL_SIG_CONTEXT;
#define FILE_MAX (64u * 1024 * 1024)

static void wipe(void *p, size_t n)
{
	volatile unsigned char *b = p;

	while (n--)
		*b++ = 0;
}

/* Whole file into a new buffer; exactly want bytes if want is not 0. */
static unsigned char *read_file(const char *path, size_t *len, size_t want)
{
	FILE *f = fopen(path, "rb");
	unsigned char *buf = NULL;
	size_t n = 0, cap = 0;

	if (!f) {
		perror(path);
		return NULL;
	}
	for (;;) {
		if (n == cap) {
			if (cap > FILE_MAX)
				break; /* too large: reported below */
			cap = cap ? cap * 2 : 65536;
			if (cap > FILE_MAX + 1u)
				cap = FILE_MAX + 1u;
			unsigned char *more = realloc(buf, cap);

			if (!more) {
				free(buf);
				fclose(f);
				fprintf(stderr, "slhsign: %s: out of memory\n", path);
				return NULL;
			}
			buf = more;
		}
		size_t got = fread(buf + n, 1, cap - n, f);

		if (got == 0)
			break;
		n += got;
	}
	if (ferror(f) || n > FILE_MAX || (want && n != want)) {
		fprintf(stderr, "slhsign: %s: %s\n", path,
			want && n != want ? "wrong size" : "cannot read it");
		fclose(f);
		free(buf);
		return NULL;
	}
	fclose(f);
	*len = n;
	return buf;
}

/* A new file (never an existing one), with the given permissions. */
static int write_new(const char *path, const void *data, size_t len, mode_t mode)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, mode);

	if (fd < 0) {
		perror(path);
		return -1;
	}
	if (write(fd, data, len) != (ssize_t)len || close(fd) != 0) {
		perror(path);
		return -1;
	}
	return 0;
}

static int keygen(const char *pub, const char *sec)
{
	unsigned char seeds[3 * SLHDSA_N], pk[SLHDSA_PK_BYTES], sk[SLHDSA_SK_BYTES];
	FILE *r = fopen("/dev/urandom", "rb");
	int rc = 1;

	if (!r || fread(seeds, 1, sizeof(seeds), r) != sizeof(seeds)) {
		fprintf(stderr, "slhsign: cannot read the random source\n");
		if (r)
			fclose(r);
		return 1;
	}
	fclose(r);
	slhdsa_keygen_internal(pk, sk, seeds, seeds + SLHDSA_N, seeds + 2 * SLHDSA_N);
	if (write_new(sec, sk, sizeof(sk), 0600) == 0 && write_new(pub, pk, sizeof(pk), 0644) == 0)
		rc = 0;
	wipe(seeds, sizeof(seeds));
	wipe(sk, sizeof(sk));
	return rc;
}

static int sign(const char *sec, const char *file, const char *out)
{
	size_t sk_len, len;
	unsigned char *sk = read_file(sec, &sk_len, SLHDSA_SK_BYTES);
	unsigned char *msg = sk ? read_file(file, &len, 0) : NULL;
	static unsigned char sig[SLHDSA_SIG_BYTES];
	int rc = 1;

	if (msg && slhdsa_sign(sig, msg, len, (const unsigned char *)CONTEXT, strlen(CONTEXT), sk,
			       NULL) == 0) {
		/* The signature replaces an older one: it is public, unlike the key. */
		unlink(out);
		rc = write_new(out, sig, sizeof(sig), 0644) == 0 ? 0 : 1;
	}
	if (sk)
		wipe(sk, SLHDSA_SK_BYTES);
	free(sk);
	free(msg);
	return rc;
}

static int verify(const char *pub, const char *file, const char *sigfile)
{
	size_t pk_len, len, sig_len;
	unsigned char *pk = read_file(pub, &pk_len, SLHDSA_PK_BYTES);
	unsigned char *msg = pk ? read_file(file, &len, 0) : NULL;
	unsigned char *sig = msg ? read_file(sigfile, &sig_len, 0) : NULL;
	bool ok = sig && slhdsa_verify(msg, len, sig, sig_len, (const unsigned char *)CONTEXT,
				       strlen(CONTEXT), pk);

	free(pk);
	free(msg);
	free(sig);
	if (!ok)
		fprintf(stderr, "slhsign: %s: not a valid signature of %s\n", sigfile, file);
	return ok ? 0 : 1;
}

static int pubkey_c(const char *pub, const char *out)
{
	size_t len;
	unsigned char *pk = read_file(pub, &len, SLHDSA_PK_BYTES);
	FILE *f;
	int rc = 1;

	if (!pk)
		return 1;
	f = fopen(out, "w");
	if (f) {
		fprintf(f,
			"/* Made by slhsign pubkey-c from %s; do not edit. */\n"
			"#include \"kernel_sig.h\"\n\n"
			"const u8 kernel_sig_pubkey[SLHDSA_PK_BYTES] = {",
			pub);
		for (size_t i = 0; i < SLHDSA_PK_BYTES; i++)
			fprintf(f, "%s0x%02x,", i % 8 ? " " : "\n\t", pk[i]);
		fprintf(f, "\n};\n");
		rc = fclose(f) == 0 ? 0 : 1;
	}
	if (rc)
		fprintf(stderr, "slhsign: cannot write %s\n", out);
	free(pk);
	return rc;
}

int main(int argc, char **argv)
{
	if (argc == 4 && strcmp(argv[1], "keygen") == 0)
		return keygen(argv[2], argv[3]);
	if (argc == 5 && strcmp(argv[1], "sign") == 0)
		return sign(argv[2], argv[3], argv[4]);
	if (argc == 5 && strcmp(argv[1], "verify") == 0)
		return verify(argv[2], argv[3], argv[4]);
	if (argc == 4 && strcmp(argv[1], "pubkey-c") == 0)
		return pubkey_c(argv[2], argv[3]);
	fprintf(stderr, "usage: slhsign keygen PUBLIC SECRET\n"
			"       slhsign sign SECRET FILE SIG\n"
			"       slhsign verify PUBLIC FILE SIG\n"
			"       slhsign pubkey-c PUBLIC OUT\n");
	return 2;
}
