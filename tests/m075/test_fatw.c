/*
 * M075 FAT32 writer tests. Images are made by mkfs.fat; after every phase the image is checked by the
 * independent tools fsck.fat (no errors, free count right) and mtools (names, sizes and contents).
 * usage: test_fatw WORKDIR
 */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psre/m075/fatw.h>

static uint8_t *disk;
static size_t disk_size;
static char work[1024];
static long writes_left = -1; /* >= 0: fail after this many sector writes (simulated pulled stick) */
static unsigned flushes;

static bool dev_read(void *ctx, uint64_t lba, uint32_t count, void *buf) {
    (void)ctx;
    if ((lba + count) * 512u > disk_size) {
        return false;
    }
    memcpy(buf, disk + lba * 512u, count * 512u);
    return true;
}

static bool dev_write(void *ctx, uint64_t lba, uint32_t count, const void *buf) {
    (void)ctx;
    if ((lba + count) * 512u > disk_size) {
        return false;
    }
    if (writes_left >= 0) {
        if (writes_left < (long)count) {
            return false;
        }
        writes_left -= count;
    }
    memcpy(disk + lba * 512u, buf, count * 512u);
    return true;
}

static bool dev_flush(void *ctx) {
    (void)ctx;
    ++flushes;
    return true;
}

static const psre_fatw_device_t device = {dev_read, dev_write, dev_flush, 0};

static int sh(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static int sh(const char *fmt, ...) {
    char cmd[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof cmd, fmt, ap);
    va_end(ap);
    return system(cmd);
}

static void make_image(const char *name, unsigned mb, const char *mkfs_args) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", work, name);
    assert(sh("rm -f '%s' && truncate -s %uM '%s' && mkfs.fat -F 32 %s '%s' >/dev/null", path, mb, path,
              mkfs_args, path) == 0);
    FILE *f = fopen(path, "rb");
    assert(f);
    fseek(f, 0, SEEK_END);
    disk_size = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    free(disk);
    disk = malloc(disk_size);
    assert(fread(disk, 1, disk_size, f) == disk_size);
    fclose(f);
}

static void save(const char *name) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", work, name);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(disk, 1, disk_size, f) == disk_size);
    fclose(f);
}

static void reload(const char *name) {
    char path[1200];
    snprintf(path, sizeof path, "%s/%s", work, name);
    FILE *f = fopen(path, "rb");
    assert(f && fread(disk, 1, disk_size, f) == disk_size);
    fclose(f);
}

/* fsck.fat must find nothing to fix (it says "Free cluster summary wrong" if FSInfo is off). */
static void fsck_clean(const char *name) {
    save(name);
    int rc = sh("fsck.fat -n -v '%s/%s' > '%s/fsck.log' 2>&1", work, name, work);
    int bad = sh("grep -q -i -E 'wrong|differ|lost|orphan|invalid|bad |not deleted|dirty|truncat|repair|but "
                 "has [0-9]+ clusters|shared|chain' "
                 "'%s/fsck.log'",
                 work);
    if (rc != 0 || bad == 0) {
        sh("cat '%s/fsck.log'", work);
        fprintf(stderr, "fsck.fat found problems in %s\n", name);
        abort();
    }
}

static void fill(uint8_t *b, size_t n, unsigned seed) {
    for (size_t i = 0; i < n; ++i) {
        seed = seed * 1103515245u + 12345u;
        b[i] = (uint8_t)(seed >> 16);
    }
}

static void write_file(uint32_t dir, const char *name, size_t size, unsigned seed, size_t chunk) {
    static uint8_t buf[3u << 20];
    assert(size <= sizeof buf);
    fill(buf, size, seed);
    psre_fatw_file_t f;
    assert(psre_fatw_file_begin(&f, dir, name));
    for (size_t at = 0; at < size; at += chunk) {
        size_t n = size - at < chunk ? size - at : chunk;
        assert(psre_fatw_file_write(&f, buf + at, (uint32_t)n));
    }
    assert(psre_fatw_file_end(&f));
}

/* mtools must read the file back with the same bytes */
static void check_file(const char *image, const char *path, size_t size, unsigned seed) {
    static uint8_t want[3u << 20];
    fill(want, size, seed);
    char out[1200];
    snprintf(out, sizeof out, "%s/check.bin", work);
    if (sh("mcopy -n -o -i '%s/%s' '::%s' '%s'", work, image, path, out) != 0) {
        fprintf(stderr, "mcopy could not read %s\n", path);
        abort();
    }
    FILE *f = fopen(out, "rb");
    assert(f);
    static uint8_t got[3u << 20];
    size_t n = fread(got, 1, sizeof got, f);
    fclose(f);
    if (n != size || memcmp(got, want, size) != 0) {
        fprintf(stderr, "%s: content differs (%zu vs %zu bytes)\n", path, n, size);
        abort();
    }
}

typedef struct {
    int count;
    char names[400][PSRE_FATW_NAME_MAX];
} names_t;

static bool collect(void *ctx, const psre_fatw_entry_t *e) {
    names_t *n = ctx;
    if (n->count < 400) {
        strcpy(n->names[n->count++], e->name);
    }
    return true;
}

static void scenario(const char *image, unsigned mb, const char *mkfs_args) {
    make_image(image, mb, mkfs_args);
    assert(sh("echo hello > '%s/pre.txt' && mcopy -i '%s/%s' '%s/pre.txt' '::Existing Long Name.txt' && "
              "mmd -i '%s/%s' ::Docs && mcopy -i '%s/%s' '%s/pre.txt' ::Docs/README.TXT",
              work, work, image, work, work, image, work, image, work) == 0);
    reload(image);
    psre_fatw_set_time(2026, 12, 17, 18, 30, 4);
    assert(psre_fatw_open(&device, 0, disk_size / 512u));
    const psre_fatw_status_t *st = psre_fatw_get_status();
    uint32_t free0 = st->free_clusters;
    assert(st->free_known && st->clusters >= 8000u);
    uint32_t root = psre_fatw_root(), docs, sub, deep;
    psre_fatw_entry_t e;

    /* what other software wrote is found, long and 8.3 names, any case */
    assert(psre_fatw_lookup(root, "existing long name.TXT", &e) && !e.directory && e.size == 6u);
    assert(psre_fatw_lookup(root, "DOCS", &e) && e.directory);
    assert(psre_fatw_resolve_dir("/docs", &docs) && docs == e.first_cluster);
    assert(psre_fatw_lookup(docs, "readme.txt", &e));
    assert(!psre_fatw_resolve_dir("\\nope", &sub));

    /* folders: create, nest, merge, refuse duplicates */
    bool existed;
    assert(psre_fatw_mkdir(root, "Recovered Photos 2026", false, &sub, &existed) && !existed);
    assert(psre_fatw_mkdir(root, "recovered photos 2026", true, &deep, &existed) && existed && deep == sub);
    assert(!psre_fatw_mkdir(root, "Recovered Photos 2026", false, &deep, &existed));
    assert(psre_fatw_mkdir(sub, "a", false, &deep, 0));
    for (int d = 0; d < 6; ++d) {
        char n[24];
        snprintf(n, sizeof n, "level%d", d);
        assert(psre_fatw_mkdir(deep, n, false, &deep, 0));
    }
    uint32_t cb = st->cluster_bytes;

    /* files: every size boundary, written in various chunk sizes */
    write_file(root, "empty.txt", 0, 1, 7);
    write_file(root, "ONE.BIN", 1, 2, 1);
    write_file(sub, "sector.bin", 511, 3, 100);
    write_file(sub, "sector2.bin", 512, 4, 512);
    write_file(sub, "cluster-1.bin", cb - 1u, 5, 4096);
    write_file(sub, "cluster.bin", cb, 6, cb);
    write_file(sub, "cluster+1.bin", cb + 1u, 7, 3000);
    write_file(sub, "big photo.jpg", 3u << 20, 8, 65536);
    write_file(deep, "deep file with a long name, commas & (brackets).txt", 1000, 9, 333);
    char clean[PSRE_FATW_NAME_MAX];
    psre_fatw_clean_name("what?:*<>|\"name.  ", clean);
    assert(strcmp(clean, "what_______name") == 0);
    write_file(sub, clean, 10, 10, 10);
    /* unique names */
    char u[PSRE_FATW_NAME_MAX];
    assert(psre_fatw_unique_name(sub, "cluster.bin", u) && strcmp(u, "cluster (2).bin") == 0);
    write_file(sub, u, 20, 11, 20);
    assert(psre_fatw_unique_name(sub, "CLUSTER.BIN", u) && strcmp(u, "CLUSTER (3).BIN") == 0);
    assert(psre_fatw_unique_name(sub, "new.bin", u) && strcmp(u, "new.bin") == 0);
    assert(psre_fatw_unique_name(root, "Docs", u) && strcmp(u, "Docs (2)") == 0);
    psre_fatw_file_t f;
    assert(!psre_fatw_file_begin(&f, sub, "cluster.bin")); /* never overwrites */
    /* many entries: the folder grows by clusters; 8.3 aliases stay unique */
    uint32_t many;
    assert(psre_fatw_mkdir(root, "many", false, &many, 0));
    for (int i = 0; i < 300; ++i) {
        char n[64];
        snprintf(n, sizeof n, "Long file name number %03d.data", i);
        write_file(many, n, (size_t)(i % 7) * 100u, 100u + (unsigned)i, 64);
    }
    names_t *names = calloc(1, sizeof *names);
    assert(psre_fatw_list(many, collect, names) && names->count == 300);
    assert(strcmp(names->names[299], "Long file name number 299.data") == 0);
    /* abort frees the clusters */
    uint32_t before_abort = st->free_clusters;
    assert(psre_fatw_file_begin(&f, root, "aborted.bin"));
    static uint8_t junk[200000];
    assert(psre_fatw_file_write(&f, junk, sizeof junk));
    assert(st->free_clusters < before_abort);
    psre_fatw_file_abort(&f);
    assert(st->free_clusters == before_abort && !psre_fatw_lookup(root, "aborted.bin", 0));
    assert(psre_fatw_close() && flushes > 0);
    fsck_clean(image);

    /* everything reads back with mtools */
    check_file(image, "/ONE.BIN", 1, 2);
    check_file(image, "/empty.txt", 0, 1);
    check_file(image, "/Recovered Photos 2026/sector.bin", 511, 3);
    check_file(image, "/Recovered Photos 2026/sector2.bin", 512, 4);
    check_file(image, "/Recovered Photos 2026/cluster-1.bin", cb - 1u, 5);
    check_file(image, "/Recovered Photos 2026/cluster.bin", cb, 6);
    check_file(image, "/Recovered Photos 2026/cluster+1.bin", cb + 1u, 7);
    check_file(image, "/Recovered Photos 2026/big photo.jpg", 3u << 20, 8);
    check_file(image, "/Recovered Photos 2026/cluster (2).bin", 20, 11);
    check_file(image, "/Recovered Photos 2026/what_______name", 10, 10);
    check_file(image,
               "/Recovered Photos 2026/a/level0/level1/level2/level3/level4/level5/"
               "deep file with a long name, commas & (brackets).txt",
               1000, 9);
    check_file(image, "/many/Long file name number 123.data", (123 % 7) * 100u, 223);
    assert(sh("mdir -/ -b -i '%s/%s' :: | grep -c 'Long file name number' | grep -qx 300", work, image) == 0);
    /* time stamp: 2026-12-17 18:30 */
    assert(sh("mdir -i '%s/%s' ::ONE.BIN | grep -q '2026-12-17  18:30'", work, image) == 0);

    /* delete: a file, a deep folder tree, a big folder; free space comes back */
    assert(psre_fatw_open(&device, 0, disk_size / 512u));
    assert(psre_fatw_delete(root, "ONE.BIN"));
    assert(!psre_fatw_delete(root, "ONE.BIN"));
    assert(psre_fatw_delete(root, "recovered PHOTOS 2026"));
    assert(psre_fatw_delete(root, "many"));
    assert(psre_fatw_delete(root, "Existing Long Name.txt")); /* written by mtools */
    assert(!psre_fatw_lookup(root, "Existing Long Name.txt", 0));
    assert(psre_fatw_delete(root, "empty.txt"));
    assert(psre_fatw_close());
    fsck_clean(image);
    /* after deleting what PSRE wrote and the mtools file, only Docs remains */
    assert(sh("test \"$(mdir -b -i '%s/%s' ::/ | tr -d ' ')\" = '::/Docs/'", work, image) == 0);
    assert(sh("fsck.fat -n -v '%s/%s' | grep -q 'files, '", work, image) == 0);
    assert(psre_fatw_open(&device, 0, disk_size / 512u));
    /* everything PSRE wrote is free again, plus the mtools file's cluster; the root folder may keep the
       clusters it grew by (FAT never shrinks folders) */
    assert(st->free_known && st->free_clusters <= free0 + 1u && st->free_clusters + 2u >= free0 + 1u);
    assert(psre_fatw_close());
    free(names);
}

static void full_and_failures(void) {
    /* a small stick: fill it until it is full */
    make_image("small.img", 34, "-s 1");
    assert(psre_fatw_open(&device, 0, disk_size / 512u));
    const psre_fatw_status_t *st = psre_fatw_get_status();
    uint32_t root = psre_fatw_root();
    psre_fatw_file_t f;
    static uint8_t chunk[1 << 20];
    assert(psre_fatw_file_begin(&f, root, "too big.bin"));
    bool ok = true;
    for (int i = 0; i < 64 && ok; ++i) {
        ok = psre_fatw_file_write(&f, chunk, sizeof chunk);
    }
    assert(!ok && strstr(st->error, "full"));
    psre_fatw_file_abort(&f);
    write_file(root, "after.txt", 100, 42, 100);
    assert(psre_fatw_close());
    fsck_clean("small.img");
    check_file("small.img", "/after.txt", 100, 42);

    /* the stick is pulled in the middle: operations fail, nothing crashes, fsck only finds lost clusters */
    make_image("pulled.img", 40, "");
    for (long limit = 1; limit < 400; limit += 37) {
        reload("pulled.img");
        writes_left = limit;
        if (psre_fatw_open(&device, 0, disk_size / 512u)) {
            uint32_t d;
            bool good = psre_fatw_mkdir(psre_fatw_root(), "folder", false, &d, 0);
            psre_fatw_file_t g;
            if (good && psre_fatw_file_begin(&g, d, "file.bin")) {
                for (int i = 0; i < 4 && psre_fatw_file_write(&g, chunk, 100000); ++i) {
                }
                (void)psre_fatw_file_end(&g);
            }
            (void)psre_fatw_close();
        }
        writes_left = -1;
    }
    /* write protected: the first write fails, the volume is unchanged */
    make_image("ro.img", 40, "");
    uint8_t *copy = malloc(disk_size);
    memcpy(copy, disk, disk_size);
    writes_left = 0;
    assert(psre_fatw_open(&device, 0, disk_size / 512u));
    uint32_t d;
    assert(!psre_fatw_mkdir(psre_fatw_root(), "x", false, &d, 0) && strstr(st->error, "write"));
    (void)psre_fatw_close();
    writes_left = -1;
    assert(memcmp(copy, disk, disk_size) == 0);
    free(copy);

    /* not FAT32: FAT16 and garbage are refused */
    make_image("fat16.img", 40, "");
    assert(sh("mkfs.fat -F 16 '%s/fat16.img' >/dev/null", work) == 0);
    reload("fat16.img");
    assert(!psre_fatw_open(&device, 0, disk_size / 512u));
    memset(disk, 0x5A, 4096);
    assert(!psre_fatw_open(&device, 0, disk_size / 512u));
}

int main(int argc, char **argv) {
    assert(argc == 2);
    snprintf(work, sizeof work, "%s", argv[1]);
    scenario("s8.img", 300, "-s 8");     /* 4 KiB clusters, 2 FATs, >65525 clusters */
    scenario("s1.img", 40, "-s 1 -f 1"); /* 512-byte clusters, 1 FAT */
    scenario("s64.img", 300, "-s 64");   /* 32 KiB clusters (small FAT32 as mkfs.fat makes it) */
    full_and_failures();
    puts("M075 FAT32 writer tests passed");
    return 0;
}
