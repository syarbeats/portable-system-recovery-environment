/*
 * M073 - MD5 (RFC 1321), SHA-1 and SHA-256 (FIPS 180-4), streaming, no libc.
 */
#include <psre/m073/hash.h>

static uint32_t rol(uint32_t x, uint32_t n) {
    return (x << n) | (x >> (32u - n));
}

static uint32_t ror(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static uint32_t load_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t load_be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void store_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

/* ---- MD5 ------------------------------------------------------------------ */

static const uint32_t md5_k[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
static const uint8_t md5_r[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                  5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};

static void md5_block(uint32_t s[4], const uint8_t *p) {
    uint32_t m[16];
    for (uint32_t i = 0; i < 16u; ++i) {
        m[i] = load_le32(p + i * 4u);
    }
    uint32_t a = s[0], b = s[1], c = s[2], d = s[3];
    for (uint32_t i = 0; i < 64u; ++i) {
        uint32_t f, g;
        if (i < 16u) {
            f = (b & c) | (~b & d);
            g = i;
        } else if (i < 32u) {
            f = (d & b) | (~d & c);
            g = (5u * i + 1u) % 16u;
        } else if (i < 48u) {
            f = b ^ c ^ d;
            g = (3u * i + 5u) % 16u;
        } else {
            f = c ^ (b | ~d);
            g = (7u * i) % 16u;
        }
        uint32_t t = d;
        d = c;
        c = b;
        b = b + rol(a + f + md5_k[i] + m[g], md5_r[i]);
        a = t;
    }
    s[0] += a;
    s[1] += b;
    s[2] += c;
    s[3] += d;
}

void psre_md5_init(psre_md5_t *c) {
    c->state[0] = 0x67452301u;
    c->state[1] = 0xefcdab89u;
    c->state[2] = 0x98badcfeu;
    c->state[3] = 0x10325476u;
    c->length = 0;
    c->used = 0;
}

void psre_md5_update(psre_md5_t *c, const void *data, uint64_t length) {
    const uint8_t *p = (const uint8_t *)data;
    c->length += length;
    while (length) {
        if (c->used == 0 && length >= 64u) {
            md5_block(c->state, p);
            p += 64;
            length -= 64u;
            continue;
        }
        c->block[c->used++] = *p++;
        --length;
        if (c->used == 64u) {
            md5_block(c->state, c->block);
            c->used = 0;
        }
    }
}

void psre_md5_final(psre_md5_t *c, uint8_t out[16]) {
    uint64_t bits = c->length * 8u;
    uint8_t pad = 0x80;
    uint64_t saved = c->length;
    psre_md5_update(c, &pad, 1);
    uint8_t zero = 0;
    while (c->used != 56u) {
        psre_md5_update(c, &zero, 1);
    }
    uint8_t len[8];
    for (uint32_t i = 0; i < 8u; ++i) {
        len[i] = (uint8_t)(bits >> (8u * i));
    }
    psre_md5_update(c, len, 8);
    c->length = saved;
    for (uint32_t i = 0; i < 4u; ++i) {
        out[i * 4u] = (uint8_t)c->state[i];
        out[i * 4u + 1u] = (uint8_t)(c->state[i] >> 8);
        out[i * 4u + 2u] = (uint8_t)(c->state[i] >> 16);
        out[i * 4u + 3u] = (uint8_t)(c->state[i] >> 24);
    }
}

/* ---- SHA-1 ---------------------------------------------------------------- */

static void sha1_block(uint32_t s[5], const uint8_t *p) {
    uint32_t w[80];
    for (uint32_t i = 0; i < 16u; ++i) {
        w[i] = load_be32(p + i * 4u);
    }
    for (uint32_t i = 16; i < 80u; ++i) {
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = s[0], b = s[1], c = s[2], d = s[3], e = s[4];
    for (uint32_t i = 0; i < 80u; ++i) {
        uint32_t f, k;
        if (i < 20u) {
            f = (b & c) | (~b & d);
            k = 0x5a827999u;
        } else if (i < 40u) {
            f = b ^ c ^ d;
            k = 0x6ed9eba1u;
        } else if (i < 60u) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8f1bbcdcu;
        } else {
            f = b ^ c ^ d;
            k = 0xca62c1d6u;
        }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol(b, 30);
        b = a;
        a = t;
    }
    s[0] += a;
    s[1] += b;
    s[2] += c;
    s[3] += d;
    s[4] += e;
}

void psre_sha1_init(psre_sha1_t *c) {
    c->state[0] = 0x67452301u;
    c->state[1] = 0xefcdab89u;
    c->state[2] = 0x98badcfeu;
    c->state[3] = 0x10325476u;
    c->state[4] = 0xc3d2e1f0u;
    c->length = 0;
    c->used = 0;
}

void psre_sha1_update(psre_sha1_t *c, const void *data, uint64_t length) {
    const uint8_t *p = (const uint8_t *)data;
    c->length += length;
    while (length) {
        if (c->used == 0 && length >= 64u) {
            sha1_block(c->state, p);
            p += 64;
            length -= 64u;
            continue;
        }
        c->block[c->used++] = *p++;
        --length;
        if (c->used == 64u) {
            sha1_block(c->state, c->block);
            c->used = 0;
        }
    }
}

void psre_sha1_final(psre_sha1_t *c, uint8_t out[20]) {
    uint64_t bits = c->length * 8u;
    uint8_t pad = 0x80, zero = 0;
    psre_sha1_update(c, &pad, 1);
    while (c->used != 56u) {
        psre_sha1_update(c, &zero, 1);
    }
    uint8_t len[8];
    for (uint32_t i = 0; i < 8u; ++i) {
        len[i] = (uint8_t)(bits >> (56u - 8u * i));
    }
    psre_sha1_update(c, len, 8);
    for (uint32_t i = 0; i < 5u; ++i) {
        store_be32(out + i * 4u, c->state[i]);
    }
}

/* ---- SHA-256 -------------------------------------------------------------- */

static const uint32_t sha256_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};

static void sha256_block(uint32_t s[8], const uint8_t *p) {
    uint32_t w[64];
    for (uint32_t i = 0; i < 16u; ++i) {
        w[i] = load_be32(p + i * 4u);
    }
    for (uint32_t i = 16; i < 64u; ++i) {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s[0], b = s[1], c = s[2], d = s[3], e = s[4], f = s[5], g = s[6], h = s[7];
    for (uint32_t i = 0; i < 64u; ++i) {
        uint32_t t1 = h + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + sha256_k[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    s[0] += a;
    s[1] += b;
    s[2] += c;
    s[3] += d;
    s[4] += e;
    s[5] += f;
    s[6] += g;
    s[7] += h;
}

void psre_sha256_init(psre_sha256_t *c) {
    static const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    for (uint32_t i = 0; i < 8u; ++i) {
        c->state[i] = iv[i];
    }
    c->length = 0;
    c->used = 0;
}

void psre_sha256_update(psre_sha256_t *c, const void *data, uint64_t length) {
    const uint8_t *p = (const uint8_t *)data;
    c->length += length;
    while (length) {
        if (c->used == 0 && length >= 64u) {
            sha256_block(c->state, p);
            p += 64;
            length -= 64u;
            continue;
        }
        c->block[c->used++] = *p++;
        --length;
        if (c->used == 64u) {
            sha256_block(c->state, c->block);
            c->used = 0;
        }
    }
}

void psre_sha256_final(psre_sha256_t *c, uint8_t out[32]) {
    uint64_t bits = c->length * 8u;
    uint8_t pad = 0x80, zero = 0;
    psre_sha256_update(c, &pad, 1);
    while (c->used != 56u) {
        psre_sha256_update(c, &zero, 1);
    }
    uint8_t len[8];
    for (uint32_t i = 0; i < 8u; ++i) {
        len[i] = (uint8_t)(bits >> (56u - 8u * i));
    }
    psre_sha256_update(c, len, 8);
    for (uint32_t i = 0; i < 8u; ++i) {
        store_be32(out + i * 4u, c->state[i]);
    }
}

/* ---- hex ------------------------------------------------------------------ */

void psre_hash_hex(const uint8_t *bytes, uint32_t n, char *out) {
    static const char digits[] = "0123456789abcdef";
    for (uint32_t i = 0; i < n; ++i) {
        out[2u * i] = digits[bytes[i] >> 4];
        out[2u * i + 1u] = digits[bytes[i] & 15u];
    }
    out[2u * n] = 0;
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

bool psre_hash_parse_hex(const char *text, uint32_t text_length, uint8_t *out, uint32_t n) {
    if (text_length != 2u * n) {
        return false;
    }
    for (uint32_t i = 0; i < n; ++i) {
        int hi = hex_value(text[2u * i]), lo = hex_value(text[2u * i + 1u]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}
