/*
 * Project: Wyrm OS
 * Date: 2026-12-10
 * Authors: kwan, oda, sokpheng001
 *
 * ChaCha20-Poly1305 (lib/chacha20poly1305.c) against RFC 8439's test vectors
 * (tests/vectors/rfc8439.txt): keystream blocks, encryption, Poly1305 tags (at once and
 * fed in pieces split at every point), Poly1305 key generation and the AEAD both ways.
 * Also: a changed ciphertext, tag, additional data, nonce or key is rejected and leaves
 * the output untouched; encryption in place; the block counter limit.
 *
 * With "aead" instead of a file, it reads lines "key nonce aad plaintext" (hex, "-" for
 * empty) and prints "ciphertext tag" for each, for tests/chacha20poly1305_test.sh to
 * compare with another implementation.
 */

/* Our freestanding types first; the host headers then bring their own NULL. */
#include "lib/chacha20poly1305.h"
#undef NULL

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIELD_MAX 512

static int failures, cases;

static void check(bool ok, const char *name, const char *what)
{
	if (!ok) {
		printf("chacha20poly1305_test: FAILED: %s: %s\n", name, what);
		failures++;
	}
}

struct vec {
	char name[32];
	u8 key[32], nonce[12], keystream[64], otk[32], tag[16];
	u8 plaintext[FIELD_MAX], ciphertext[FIELD_MAX], text[FIELD_MAX], aad[FIELD_MAX];
	long plaintext_len, ciphertext_len, text_len, aad_len, key_len, nonce_len;
	long keystream_len, otk_len, tag_len;
	long counter;
};

static int hexval(int c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

/* Hex digits into out; the number of bytes, or -1 if malformed or too long. */
static long unhex(const char *s, u8 *out, long max)
{
	long n = 0;

	if (s[0] == '-' && (s[1] == '\0' || s[1] == '\n' || s[1] == ' '))
		return 0;
	while (s[0] && s[0] != '\n' && s[0] != ' ') {
		int hi = hexval(s[0]), lo = s[1] ? hexval(s[1]) : -1;

		if (hi < 0 || lo < 0 || n == max)
			return -1;
		out[n++] = (u8)(hi << 4 | lo);
		s += 2;
	}
	return n;
}

static void put_hex(const u8 *b, long n)
{
	if (n == 0)
		putchar('-');
	for (long i = 0; i < n; i++)
		printf("%02x", b[i]);
}

static void set_field(struct vec *v, const char *k, const char *val)
{
	static const struct {
		const char *name;
		size_t off, len_off;
		long max;
	} fields[] = {
#define F(n, m) {#n, offsetof(struct vec, n), offsetof(struct vec, n##_len), m}
	    F(key, 32),
	    F(nonce, 12),
	    F(keystream, 64),
	    F(otk, 32),
	    F(tag, 16),
	    F(plaintext, FIELD_MAX),
	    F(ciphertext, FIELD_MAX),
	    F(text, FIELD_MAX),
	    F(aad, FIELD_MAX),
#undef F
	};

	if (strcmp(k, "counter") == 0) {
		v->counter = strtol(val, NULL, 10);
		return;
	}
	for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
		if (strcmp(k, fields[i].name) != 0)
			continue;
		long *len = (long *)((char *)v + fields[i].len_off);

		*len = unhex(val, (u8 *)v + fields[i].off, fields[i].max);
		check(*len >= 0, v->name, "malformed field in the vector file");
		return;
	}
	check(false, v->name, "unknown field in the vector file");
}

/* Poly1305 over text, fed in two pieces split at every point, then in single bytes. */
static void check_poly1305(const struct vec *v)
{
	u8 tag[16];
	struct poly1305 p;

	poly1305_mac(tag, v->text, (usize)v->text_len, v->key);
	check(memcmp(tag, v->tag, 16) == 0, v->name, "Poly1305 tag");
	for (long cut = 0; cut <= v->text_len; cut++) {
		poly1305_init(&p, v->key);
		poly1305_update(&p, v->text, (usize)cut);
		poly1305_update(&p, v->text + cut, (usize)(v->text_len - cut));
		poly1305_final(&p, tag);
		if (memcmp(tag, v->tag, 16) != 0) {
			check(false, v->name, "Poly1305 tag fed in two pieces");
			break;
		}
	}
	poly1305_init(&p, v->key);
	for (long i = 0; i < v->text_len; i++)
		poly1305_update(&p, v->text + i, 1);
	poly1305_final(&p, tag);
	check(memcmp(tag, v->tag, 16) == 0, v->name, "Poly1305 tag fed byte by byte");
	check(poly1305_tag_equal(tag, v->tag), v->name, "tag comparison of equal tags");
	tag[15] ^= 0x80;
	check(!poly1305_tag_equal(tag, v->tag), v->name, "tag comparison of different tags");
}

/* The AEAD both ways, and every kind of tampering rejected with the output untouched. */
static void check_aead(const struct vec *v)
{
	static u8 out[FIELD_MAX], buf[FIELD_MAX];
	u8 tag[16], key[32], nonce[12], aad[FIELD_MAX];
	usize n = (usize)v->ciphertext_len;

	/* Every AEAD vector has a message and additional data (RFC 8439, 2.8.2 and A.5). */
	if (v->ciphertext_len < 1 || v->aad_len < 1) {
		check(false, v->name, "AEAD vector without a message or additional data");
		return;
	}

	if (v->plaintext_len >= 0 && v->plaintext_len == v->ciphertext_len) {
		check(chacha20poly1305_seal(out, tag, v->plaintext, n, v->aad, (usize)v->aad_len,
					    v->key, v->nonce) == 0,
		      v->name, "seal refused");
		check(memcmp(out, v->ciphertext, n) == 0, v->name, "AEAD ciphertext");
		check(memcmp(tag, v->tag, 16) == 0, v->name, "AEAD tag");
		memcpy(buf, v->plaintext, n);
		chacha20poly1305_seal(buf, tag, buf, n, v->aad, (usize)v->aad_len, v->key,
				      v->nonce);
		check(memcmp(buf, v->ciphertext, n) == 0 && memcmp(tag, v->tag, 16) == 0, v->name,
		      "AEAD sealed in place");
	}
	memset(out, 0xa5, sizeof(out));
	check(chacha20poly1305_open(out, v->ciphertext, n, v->tag, v->aad, (usize)v->aad_len,
				    v->key, v->nonce) == 0,
	      v->name, "a valid message was rejected");
	check(memcmp(out, v->plaintext, n) == 0, v->name, "AEAD plaintext");
	memcpy(buf, v->ciphertext, n);
	check(chacha20poly1305_open(buf, buf, n, v->tag, v->aad, (usize)v->aad_len, v->key,
				    v->nonce) == 0 &&
		  memcmp(buf, v->plaintext, n) == 0,
	      v->name, "AEAD opened in place");

	/* Each change must be refused, with out left as it was. */
	for (int t = 0; t < 6; t++) {
		memcpy(buf, v->ciphertext, n);
		memcpy(tag, v->tag, 16);
		memcpy(key, v->key, 32);
		memcpy(nonce, v->nonce, 12);
		memcpy(aad, v->aad, (size_t)v->aad_len);
		usize len = n, aad_len = (usize)v->aad_len;
		const char *what[] = {"a changed ciphertext byte",
				      "a changed tag bit",
				      "changed additional data",
				      "another nonce",
				      "another key",
				      "a message one byte shorter"};

		switch (t) {
		case 0:
			buf[n / 2] ^= 1;
			break;
		case 1:
			tag[0] ^= 0x01;
			break;
		case 2:
			aad[aad_len - 1] ^= 0x40;
			break;
		case 3:
			nonce[11] ^= 1;
			break;
		case 4:
			key[31] ^= 0x80;
			break;
		case 5:
			len--;
			break;
		}
		memset(out, 0xa5, sizeof(out));
		bool refused =
		    chacha20poly1305_open(out, buf, len, tag, aad, aad_len, key, nonce) != 0;
		bool untouched = true;

		for (usize i = 0; i < n; i++)
			untouched = untouched && out[i] == 0xa5;
		check(refused, v->name, what[t]);
		check(untouched, v->name, "output written for a refused message");
	}
}

static void run_vector(struct vec *v)
{
	u8 out[FIELD_MAX];

	cases++;
	if (v->keystream_len > 0) {
		chacha20_block(out, v->key, (u32)v->counter, v->nonce);
		check(memcmp(out, v->keystream, 64) == 0, v->name, "keystream block");
	} else if (v->text_len >= 0 && v->tag_len > 0) {
		check_poly1305(v);
	} else if (v->otk_len > 0 && v->ciphertext_len < 0) {
		chacha20_block(out, v->key, 0, v->nonce);
		check(memcmp(out, v->otk, 32) == 0, v->name, "Poly1305 key from block 0");
	} else if (v->aad_len >= 0) {
		chacha20_block(out, v->key, 0, v->nonce);
		check(memcmp(out, v->otk, 32) == 0, v->name, "Poly1305 key from block 0");
		check_aead(v);
	} else if (v->ciphertext_len >= 0) {
		usize n = (usize)v->plaintext_len;

		check(chacha20_xor(out, v->plaintext, n, v->key, (u32)v->counter, v->nonce) == 0 &&
			  memcmp(out, v->ciphertext, n) == 0,
		      v->name, "ChaCha20 encryption");
		check(chacha20_xor(out, out, n, v->key, (u32)v->counter, v->nonce) == 0 &&
			  memcmp(out, v->plaintext, n) == 0,
		      v->name, "ChaCha20 decryption in place");
	} else {
		check(false, v->name, "vector of no known kind");
	}
}

static void new_vec(struct vec *v, const char *name)
{
	memset(v, 0, sizeof(*v));
	v->plaintext_len = v->ciphertext_len = v->text_len = v->aad_len = -1;
	v->key_len = v->nonce_len = v->keystream_len = v->otk_len = v->tag_len = -1;
	/* At most sizeof(name) - 1 characters, always terminated (longer names are cut). */
	for (size_t i = 0; i + 1 < sizeof(v->name) && name[i]; i++)
		v->name[i] = name[i];
}

/* The 32-bit block counter must never wrap: the keystream would repeat. */
static void check_limits(void)
{
	static const u8 key[32], nonce[12];
	u8 in[129] = {0}, out[129], tag[16];

	memset(out, 0x5a, sizeof(out));
	check(chacha20_xor(out, in, 64, key, 0xffffffffu, nonce) == 0, "limits",
	      "the last block of the counter refused");
	check(chacha20_xor(out, in, 65, key, 0xffffffffu, nonce) != 0, "limits",
	      "a counter wrap accepted");
	check(chacha20_xor(out, in, 129, key, 0xfffffffeu, nonce) != 0, "limits",
	      "a counter wrap two blocks on accepted");
	check(chacha20_xor(out, in, 0, key, 0xffffffffu, nonce) == 0, "limits",
	      "an empty message refused");
	if (sizeof(usize) > 4) {
		u64 too_big = CHACHA20POLY1305_MAX_BYTES + 1;

		check(chacha20poly1305_seal(out, tag, in, (usize)too_big, NULL, 0, key, nonce) != 0,
		      "limits", "a message over 2^32 - 1 blocks sealed");
		check(chacha20poly1305_open(out, in, (usize)too_big, tag, NULL, 0, key, nonce) != 0,
		      "limits", "a message over 2^32 - 1 blocks opened");
		check(chacha20_xor(out, in, (usize) ~(u64)0, key, 0, nonce) != 0, "limits",
		      "a length near 2^64 accepted");
	}
	/* Empty messages and empty additional data are valid. */
	check(chacha20poly1305_seal(out, tag, in, 0, NULL, 0, key, nonce) == 0 &&
		  chacha20poly1305_open(out, in, 0, tag, NULL, 0, key, nonce) == 0,
	      "limits", "an empty message");
}

/* Lines "key nonce aad plaintext" on stdin; "ciphertext tag" on stdout. */
static int aead_filter(void)
{
	static char line[8192];
	static u8 key[32], nonce[12], aad[2048], pt[2048], ct[2048];
	u8 tag[16];

	while (fgets(line, sizeof(line), stdin)) {
		char *f[4], *s = line;

		for (int i = 0; i < 4; i++) {
			f[i] = s;
			s = strchr(s, ' ');
			if (i < 3 && !s)
				return 2;
			if (s)
				*s++ = '\0';
		}
		long kl = unhex(f[0], key, 32), nl = unhex(f[1], nonce, 12);
		long al = unhex(f[2], aad, sizeof(aad)), pl = unhex(f[3], pt, sizeof(pt));

		if (kl != 32 || nl != 12 || al < 0 || pl < 0 ||
		    chacha20poly1305_seal(ct, tag, pt, (usize)pl, aad, (usize)al, key, nonce) != 0)
			return 2;
		put_hex(ct, pl);
		putchar(' ');
		put_hex(tag, 16);
		putchar('\n');
	}
	return 0;
}

int main(int argc, char **argv)
{
	static char line[4096];
	static struct vec v;
	FILE *f;
	bool have = false;

	if (argc == 2 && strcmp(argv[1], "aead") == 0)
		return aead_filter();
	if (argc != 2 || !(f = fopen(argv[1], "r"))) {
		printf("usage: chacha20poly1305_test VECTORS | aead\n");
		return 2;
	}
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = '\0';
		if (line[0] == '#' || line[0] == '\0')
			continue;
		if (line[0] == '[') {
			if (have)
				run_vector(&v);
			line[strcspn(line, "]")] = '\0';
			new_vec(&v, line + 1);
			have = true;
			continue;
		}
		char *eq = strstr(line, " = ");

		if (!have || !eq) {
			check(false, "file", "line outside a vector");
			continue;
		}
		*eq = '\0';
		set_field(&v, line, eq + 3);
	}
	if (have)
		run_vector(&v);
	fclose(f);
	check_limits();
	if (failures || cases != 24) {
		printf("chacha20poly1305_test: %d failures in %d vectors (24 expected)\n", failures,
		       cases);
		return 1;
	}
	printf("  PASS    chacha20poly1305: %d RFC 8439 vectors, tampering refused, counter "
	       "limits\n",
	       cases);
	return 0;
}
