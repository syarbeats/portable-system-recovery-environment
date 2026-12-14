/*
 * M071 host test: drives the kernel's NTFS engine against real NTFS images made by mkntfs/ntfs-3g
 * (tools/make_ntfs_test_images.sh).
 *
 *   test_ntfs IMAGE manifest          print "D path" / "F path size crc32" for every entry (compared to
 * .expected) test_ntfs IMAGE checks VARIANT    targeted checks (lookups, offsets, errors, compressed data,
 * DOS names) test_ntfs IMAGE fuzz ROUNDS       corrupt random metadata bytes and make sure nothing crashes or
 * hangs
 */
#include <psre/m071/ntfs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *image;
static size_t image_size;
static uint64_t reads;

static bool read_sector(void *ctx, uint64_t sector, uint8_t *buf) {
    (void)ctx;
    ++reads;
    if (sector >= image_size / 512u) {
        return false;
    }
    memcpy(buf, image + sector * 512u, 512u);
    return true;
}

static int failures;
#define CHECK(cond)                                                                             \
    do {                                                                                        \
        if (!(cond)) {                                                                          \
            fprintf(stderr, "CHECK failed at line %d: %s (engine says: %s)\n", __LINE__, #cond, \
                    psre_ntfs_last_error());                                                    \
            ++failures;                                                                         \
        }                                                                                       \
    } while (0)

static uint32_t crc32_update(uint32_t crc, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        crc ^= p[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t) - (int32_t)(crc & 1u));
        }
    }
    return crc;
}

static uint32_t rng_state = 12345u;

static uint32_t rng(void) {
    rng_state = rng_state * 1103515245u + 12345u;
    return rng_state >> 8;
}

/* ---- directory listing into a growable array (the engine must not be re-entered from its callback) --------
 */
typedef struct {
    psre_ntfs_entry_t *items;
    size_t count, cap;
} list_t;

static bool collect(void *ctx, const psre_ntfs_entry_t *e) {
    list_t *l = ctx;
    if (l->count == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 64;
        l->items = realloc(l->items, l->cap * sizeof *l->items);
    }
    l->items[l->count++] = *e;
    return true;
}

/* Reads a whole file in irregular chunk sizes; returns false on any engine error. */
static bool read_whole(uint64_t ref, uint64_t size, uint32_t *crc_out, uint8_t **copy_out) {
    uint8_t *data = malloc(size ? size : 1);
    uint64_t off = 0;
    while (off < size) {
        uint32_t want = 1 + rng() % 70000u;
        uint32_t got = 0;
        if (!psre_ntfs_read_file(ref, off, data + off, want, &got)) {
            free(data);
            return false;
        }
        if (got == 0) {
            break;
        }
        off += got;
    }
    uint32_t got = 1;
    uint8_t extra;
    bool eof_ok = psre_ntfs_read_file(ref, size, &extra, 1, &got) && got == 0;
    *crc_out = crc32_update(0xFFFFFFFFu, data, (size_t)off) ^ 0xFFFFFFFFu;
    if (copy_out) {
        *copy_out = data;
    } else {
        free(data);
    }
    return off == size && eof_ok;
}

static int walk(uint64_t dir, const char *path, bool print) {
    list_t l = {0};
    uint32_t total = 0;
    if (!psre_ntfs_read_dir(dir, collect, &l, &total)) {
        if (print) {
            printf("ERROR listing %s: %s\n", path, psre_ntfs_last_error());
        }
        free(l.items);
        return 1;
    }
    int errors = 0;
    if (total != l.count) {
        ++errors;
    }
    for (size_t i = 0; i < l.count; ++i) {
        psre_ntfs_entry_t *e = &l.items[i];
        char child[1024];
        snprintf(child, sizeof child, "%s/%s", strcmp(path, "/") ? path : "", e->name);
        if (e->directory) {
            if (print) {
                printf("D %s\n", child);
            }
            errors += walk(e->ref, child, print);
            continue;
        }
        psre_ntfs_entry_t st;
        if (!psre_ntfs_stat(e->ref, &st) || st.size != e->size || st.directory) {
            if (print) {
                printf("ERROR stat %s: %s\n", child, psre_ntfs_last_error());
            }
            ++errors;
            continue;
        }
        uint32_t crc = 0;
        if (!read_whole(e->ref, st.size, &crc, NULL)) {
            if (print) {
                printf("ERROR read %s: %s\n", child, psre_ntfs_last_error());
            }
            ++errors;
            continue;
        }
        if (print) {
            printf("F %s %llu %08X\n", child, (unsigned long long)st.size, crc);
        }
    }
    free(l.items);
    return errors;
}

/* ---- path helper used by the checks
 * -------------------------------------------------------------------------- */
static bool resolve(const char *path, psre_ntfs_entry_t *out) {
    char work[512];
    snprintf(work, sizeof work, "%s", path);
    uint64_t dir = PSRE_NTFS_ROOT_REF;
    memset(out, 0, sizeof *out);
    out->ref = dir;
    out->directory = true;
    for (char *part = strtok(work, "/"); part; part = strtok(NULL, "/")) {
        if (!out->directory || !psre_ntfs_lookup(dir, part, out)) {
            return false;
        }
        dir = out->ref;
    }
    return true;
}

static void checks(const char *variant) {
    const psre_ntfs_volume_t *v = psre_ntfs_get_volume();
    CHECK(v && v->valid);
    bool v4k = strcmp(variant, "4k") == 0;
    char label[40];
    snprintf(label, sizeof label, "PSRE-NTFS-%s", variant);
    CHECK(strcmp(v->label, label) == 0);
    CHECK(v->cluster_size == (v4k ? 4096u : 65536u));
    CHECK(v->mft_record_size == 1024u && v->index_record_size == 4096u);
    CHECK(v->major_version == 3);

    psre_ntfs_entry_t e;
    /* Case-insensitive lookups, nested paths, long names with spaces. */
    CHECK(resolve("/readme.txt", &e) && e.size == 48 && !e.directory && strcmp(e.name, "README.TXT") == 0);
    CHECK(resolve("/DOCUMENTS/sub/DEEP/deeper/Nested.TXT", &e) && e.size == 23);
    CHECK(resolve("/Long File Name With Spaces.txt", &e) && e.size == 500);
    CHECK(resolve("/Documents", &e) && e.directory && e.size == 0);
    /* Non-ASCII characters show as '?', and '?' matches them in lookups. */
    CHECK(resolve("/?n?c?d?-?\?-?.txt", &e) && e.size == 13);
    CHECK(!resolve("/xn?c?d?-?\?-?.txt", &e));
    /* Missing names and paths through files fail cleanly. */
    CHECK(!resolve("/no-such-file", &e));
    CHECK(!resolve("/README.TXT/inside", &e));
    /* Metafiles are hidden from listings and lookups. */
    CHECK(!resolve("/$MFT", &e));
    CHECK(!resolve("/$Bitmap", &e));
    /* Parent references: nested.txt -> Deeper -> Deep. */
    psre_ntfs_entry_t deeper, deep;
    CHECK(resolve("/Documents/Sub/Deep/Deeper", &deeper) && resolve("/Documents/Sub/Deep", &deep));
    CHECK(resolve("/Documents/Sub/Deep/Deeper/nested.txt", &e) && e.parent_ref == deeper.ref);
    CHECK(deeper.parent_ref == deep.ref);
    psre_ntfs_entry_t root;
    CHECK(psre_ntfs_stat(PSRE_NTFS_ROOT_REF, &root) && root.directory &&
          root.parent_ref == PSRE_NTFS_ROOT_REF);
    /* Reading a directory as a file is refused. */
    uint8_t buf[256];
    uint32_t got = 99;
    CHECK(resolve("/Documents", &e) && !psre_ntfs_read_file(e.ref, 0, buf, sizeof buf, &got) && got == 0);
    CHECK(strstr(psre_ntfs_last_error(), "directory") != NULL);
    /* Empty file, reads past the end. */
    CHECK(resolve("/empty.txt", &e) && e.size == 0);
    CHECK(psre_ntfs_read_file(e.ref, 0, buf, sizeof buf, &got) && got == 0);
    CHECK(resolve("/README.TXT", &e) && psre_ntfs_read_file(e.ref, 1000, buf, sizeof buf, &got) && got == 0);
    CHECK(psre_ntfs_read_file(e.ref, 0, buf, sizeof buf, &got) && got == 48 &&
          memcmp(buf, "PSRE NTFS", 9) == 0);
    /* Sparse file: data at both ends, zeros between. */
    CHECK(resolve("/sparse.bin", &e) && e.size == 20u * 1024u * 1024u + 1u);
    CHECK(psre_ntfs_read_file(e.ref, 0, buf, 12, &got) && got == 12 && memcmp(buf, "SPARSE-START", 12) == 0);
    CHECK(psre_ntfs_read_file(e.ref, 10u * 1024u * 1024u, buf, 64, &got) && got == 64);
    bool zeros = true;
    for (int i = 0; i < 64; ++i) {
        zeros = zeros && buf[i] == 0;
    }
    CHECK(zeros);
    CHECK(psre_ntfs_read_file(e.ref, e.size - 10, buf, 100, &got) && got == 10 &&
          memcmp(buf, "SPARSE-END", 10) == 0);
    /* Big directory: every one of the photos can be looked up (B+ tree walk). */
    int found = 0;
    int photos = v4k ? 3000 : 600;
    for (int i = 0; i < photos; i += 7) {
        char p[64];
        snprintf(p, sizeof p, "/Photos/img_%05d.JPG", i);
        found += resolve(p, &e) && e.size == (uint64_t)(64 + (i * 37) % 900);
    }
    CHECK(found == (photos + 6) / 7);
    /* Fragmented file: random-offset reads agree with a sequential read. */
    uint32_t crc;
    uint8_t *whole = NULL;
    CHECK(resolve("/fragmented.bin", &e) && read_whole(e.ref, e.size, &crc, &whole));
    for (int i = 0; whole && i < 300; ++i) {
        uint64_t off = rng() % e.size;
        uint32_t len = 1 + rng() % 9000u;
        uint8_t tmp[9000];
        CHECK(psre_ntfs_read_file(e.ref, off, tmp, len, &got));
        uint32_t expect = (uint32_t)((off + len > e.size) ? e.size - off : len);
        CHECK(got == expect && memcmp(tmp, whole + off, got) == 0);
    }
    free(whole);
    if (!v4k) {
        return;
    }
    /* DOS 8.3 alias resolves to the file and reports its long name. */
    CHECK(resolve("/LONGFI~1.TXT", &e) && strcmp(e.name, "Long File Name With Spaces.txt") == 0);
    /* Hidden attribute is reported. */
    CHECK(resolve("/hidden.txt", &e) && (e.attributes & 0x02u));
    /* Compressed files: random-offset reads (crossing compression units) agree with a sequential read. */
    const char *compressed[] = {"/Compressed/log.txt", "/Compressed/mixed.bin"};
    for (int f = 0; f < 2; ++f) {
        whole = NULL;
        CHECK(resolve(compressed[f], &e) && read_whole(e.ref, e.size, &crc, &whole));
        CHECK((e.attributes & 0x800u) != 0); /* FILE_ATTRIBUTE_COMPRESSED */
        for (int i = 0; whole && i < 200; ++i) {
            uint64_t off = rng() % e.size;
            uint32_t len = 1 + rng() % 9000u;
            uint8_t tmp[9000];
            CHECK(psre_ntfs_read_file(e.ref, off, tmp, len, &got));
            uint32_t expect = (uint32_t)((off + len > e.size) ? e.size - off : len);
            CHECK(got == expect && memcmp(tmp, whole + off, got) == 0);
        }
        free(whole);
    }
    CHECK(resolve("/Compressed/log.txt", &e) && psre_ntfs_read_file(e.ref, 0, buf, 14, &got) &&
          memcmp(buf, "line 000000: t", 14) == 0);
}

/* ---- fuzzing: corrupt metadata, the engine must fail cleanly (ASan/UBSan catch memory errors) -------------
 */
static void fuzz(int rounds) {
    uint8_t *pristine = malloc(image_size);
    memcpy(pristine, image, image_size);
    const psre_ntfs_volume_t *v0 = psre_ntfs_get_volume();
    uint64_t mft_byte = v0->mft_lcn * v0->cluster_size;
    uint64_t cs = v0->cluster_size;
    int mounts = 0;
    for (int r = 0; r < rounds; ++r) {
        memcpy(image, pristine, image_size);
        int flips = 1 + (int)(rng() % 40u);
        for (int i = 0; i < flips; ++i) {
            uint64_t where;
            switch (rng() % 4u) {
                case 0: /* boot sector */
                    where = rng() % 512u;
                    break;
                case 1: /* first MFT records (system files, root directory) */
                    where = mft_byte + rng() % (64u * 1024u);
                    break;
                case 2: /* anywhere in the MFT zone (file records) */
                    where = mft_byte + (uint64_t)rng() % (4u * 1024u * 1024u);
                    break;
                default: /* anywhere on the volume (index blocks, attribute lists, data) */
                    where = ((uint64_t)rng() * 64u) % image_size;
                    break;
            }
            if (where < image_size) {
                image[where] ^= (uint8_t)(1u << (rng() % 8u));
            }
        }
        (void)cs;
        reads = 0;
        if (psre_ntfs_mount(read_sector, NULL, image_size / 512u)) {
            ++mounts;
            (void)walk(PSRE_NTFS_ROOT_REF, "/", false);
        }
        if (reads > 20000000ull) {
            fprintf(stderr, "fuzz round %d: runaway read count %llu\n", r, (unsigned long long)reads);
            ++failures;
        }
    }
    memcpy(image, pristine, image_size);
    free(pristine);
    printf("fuzz: %d rounds, %d corrupted volumes still mounted, no crash\n", rounds, mounts);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s IMAGE manifest|checks VARIANT|fuzz ROUNDS\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) {
        perror(argv[1]);
        return 2;
    }
    fseek(f, 0, SEEK_END);
    image_size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    image = malloc(image_size);
    if (fread(image, 1, image_size, f) != image_size) {
        return 2;
    }
    fclose(f);
    if (!psre_ntfs_mount(read_sector, NULL, image_size / 512u)) {
        fprintf(stderr, "mount failed: %s\n", psre_ntfs_last_error());
        return 1;
    }
    if (strcmp(argv[2], "manifest") == 0) {
        return walk(PSRE_NTFS_ROOT_REF, "/", true) ? 1 : 0;
    }
    if (strcmp(argv[2], "checks") == 0 && argc > 3) {
        checks(argv[3]);
        /* Damaged MFT record 0: the mount falls back to $MFTMirr. */
        const psre_ntfs_volume_t *v = psre_ntfs_get_volume();
        uint64_t record0 = v->mft_lcn * v->cluster_size;
        uint8_t saved = image[record0];
        image[record0] = 'X'; /* breaks the "FILE" signature */
        CHECK(psre_ntfs_mount(read_sector, NULL, image_size / 512u));
        psre_ntfs_entry_t e;
        CHECK(psre_ntfs_lookup(PSRE_NTFS_ROOT_REF, "README.TXT", &e) && e.size == 48);
        image[record0] = saved;
        /* Not NTFS at all: a clean refusal. */
        uint8_t boot0 = image[3];
        image[3] = 'X';
        CHECK(!psre_ntfs_mount(read_sector, NULL, image_size / 512u));
        CHECK(strstr(psre_ntfs_last_error(), "not an NTFS") != NULL);
        image[3] = boot0;
        printf("checks (%s): %s\n", argv[3], failures ? "FAILED" : "passed");
        return failures ? 1 : 0;
    }
    if (strcmp(argv[2], "fuzz") == 0 && argc > 3) {
        fuzz(atoi(argv[3]));
        return failures ? 1 : 0;
    }
    return 2;
}
