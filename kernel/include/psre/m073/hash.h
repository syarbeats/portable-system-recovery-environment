#ifndef PSRE_M073_HASH_H
#define PSRE_M073_HASH_H
/* M073 - MD5, SHA-1 and SHA-256 (streaming), used to match files against hash signatures. */
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t state[4];
    uint64_t length;
    uint8_t block[64];
    uint32_t used;
} psre_md5_t;

typedef struct {
    uint32_t state[5];
    uint64_t length;
    uint8_t block[64];
    uint32_t used;
} psre_sha1_t;

typedef struct {
    uint32_t state[8];
    uint64_t length;
    uint8_t block[64];
    uint32_t used;
} psre_sha256_t;

void psre_md5_init(psre_md5_t *c);
void psre_md5_update(psre_md5_t *c, const void *data, uint64_t length);
void psre_md5_final(psre_md5_t *c, uint8_t out[16]);

void psre_sha1_init(psre_sha1_t *c);
void psre_sha1_update(psre_sha1_t *c, const void *data, uint64_t length);
void psre_sha1_final(psre_sha1_t *c, uint8_t out[20]);

void psre_sha256_init(psre_sha256_t *c);
void psre_sha256_update(psre_sha256_t *c, const void *data, uint64_t length);
void psre_sha256_final(psre_sha256_t *c, uint8_t out[32]);

/* Lower-case hex of bytes[0..n) into out (2n + 1 bytes). */
void psre_hash_hex(const uint8_t *bytes, uint32_t n, char *out);
/* Parses 2n hex digits (either case) into out; false on any other character or length. */
bool psre_hash_parse_hex(const char *text, uint32_t text_length, uint8_t *out, uint32_t n);
#endif
