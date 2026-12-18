/*
 * Host-test stand-in for the PSRE file system node API (psre/m006/fs.h): serves a host directory as the
 * mounted drive C: (NTFS), read-only, through the same calls the M073 scanner uses on real disks.
 * The root directory comes from fakefs_set_root(). References are indexes into a table of host paths.
 * Build with -DFAKEFS_NO_VOLUME_API when the test defines the volume functions itself.
 */
#define _DEFAULT_SOURCE
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <psre/m006/fs.h>
#include <psre/m071/volumes.h>

static char **paths;
static size_t path_count, path_cap;
static char root[4096];
static uint32_t generation = 1;
static int mounted = 1;
unsigned fakefs_reads; /* number of psre_fs_read calls */
int fakefs_fail_reads; /* when set, every read fails (unreadable files) */

static uint64_t ref_of(const char *path) {
    for (size_t i = 0; i < path_count; ++i) {
        if (strcmp(paths[i], path) == 0) {
            return i + 16u;
        }
    }
    if (path_count == path_cap) {
        path_cap = path_cap ? path_cap * 2u : 64u;
        paths = realloc(paths, path_cap * sizeof(char *));
    }
    paths[path_count] = strdup(path);
    return (path_count++) + 16u;
}

static const char *path_of(uint64_t ref) {
    return (ref >= 16u && ref - 16u < path_count) ? paths[ref - 16u] : 0;
}

void fakefs_set_root(const char *dir) {
    snprintf(root, sizeof(root), "%s", dir);
    for (size_t i = 0; i < path_count; ++i) {
        free(paths[i]);
    }
    path_count = 0;
    (void)ref_of(root);
    ++generation;
    mounted = 1;
}

void fakefs_unmount(void) {
    mounted = 0;
    ++generation;
}

void fakefs_bump_generation(void) {
    ++generation;
}

uint32_t psre_fs_mount_generation(void) {
    return generation;
}

uint8_t psre_fs_mounted_type(void) {
    return mounted ? PSRE_VOLUME_NTFS : 0u;
}

char psre_fs_mounted_letter(void) {
    return mounted ? 'C' : 0;
}

uint64_t psre_fs_root_ref(void) {
    return mounted ? ref_of(root) : 0u;
}

static int by_name(const struct dirent **a, const struct dirent **b) {
    return strcmp((*a)->d_name, (*b)->d_name);
}

bool psre_fs_list_ref(uint64_t dir_ref, psre_fs_node_cb cb, void *ctx) {
    const char *dir = path_of(dir_ref);
    if (!mounted || !dir || !cb) {
        return false;
    }
    struct dirent **list;
    int n = scandir(dir, &list, 0, by_name);
    if (n < 0) {
        return false;
    }
    bool go = true;
    for (int i = 0; i < n; ++i) {
        if (go && strcmp(list[i]->d_name, ".") && strcmp(list[i]->d_name, "..")) {
            char full[8192];
            snprintf(full, sizeof(full), "%s/%s", dir, list[i]->d_name);
            struct stat sb;
            if (lstat(full, &sb) == 0) {
                psre_fs_node_t node;
                memset(&node, 0, sizeof(node));
                strncpy(node.name, list[i]->d_name, sizeof(node.name) - 1u); /* truncated like NTFS names */
                node.name_truncated = strlen(list[i]->d_name) >= sizeof(node.name);
                node.directory = S_ISDIR(sb.st_mode);
                node.size = node.directory ? 0u : (uint64_t)sb.st_size;
                node.attributes = node.directory ? 0x10u : 0x20u;
                if (S_ISLNK(sb.st_mode)) {
                    node.attributes |= 0x400u; /* reparse point */
                }
                node.ref = ref_of(full);
                go = cb(ctx, &node);
            }
        }
        free(list[i]);
    }
    free(list);
    return true;
}

bool psre_fs_open_ref(uint64_t ref, uint64_t size, psre_fs_file_t *file) {
    if (!mounted || !file || !path_of(ref)) {
        return false;
    }
    memset(file, 0, sizeof(*file));
    file->open = true;
    file->fs = PSRE_VOLUME_NTFS;
    file->generation = generation;
    file->ref = ref;
    file->size = size;
    return true;
}

bool psre_fs_seek(psre_fs_file_t *file, uint64_t pos) {
    if (!file || !file->open || file->generation != generation) {
        return false;
    }
    file->pos = pos > file->size ? file->size : pos;
    return true;
}

bool psre_fs_read(psre_fs_file_t *file, void *buffer, uint32_t length, uint32_t *got) {
    ++fakefs_reads;
    if (!file || !buffer || !got || !file->open || file->generation != generation || fakefs_fail_reads) {
        return false;
    }
    *got = 0;
    if (file->pos >= file->size) {
        return true;
    }
    FILE *f = fopen(path_of(file->ref), "rb");
    if (!f) {
        return false;
    }
    if (length > file->size - file->pos) {
        length = (uint32_t)(file->size - file->pos);
    }
    fseek(f, (long)file->pos, SEEK_SET);
    size_t n = fread(buffer, 1, length, f);
    fclose(f);
    file->pos += n;
    *got = (uint32_t)n;
    return true;
}

#ifndef FAKEFS_NO_VOLUME_API
bool psre_fat32_mount_first(void) {
    if (!root[0]) {
        return false;
    }
    mounted = 1;
    ++generation;
    return true;
}

uint32_t psre_fs_scan_volumes(psre_fs_volume_info_t *out, uint32_t capacity) {
    if (out && capacity) {
        memset(out, 0, sizeof(*out));
        out->fs = PSRE_VOLUME_NTFS;
        out->letter = 'C';
        out->mounted = mounted;
        out->sectors = 1000000u;
        snprintf(out->label, sizeof(out->label), "Windows");
    }
    return 1;
}

bool psre_fs_mount_scanned(uint32_t index) {
    if (index != 0u) {
        return false;
    }
    mounted = 1;
    ++generation;
    return true;
}
#endif

/* claim API (same rules as M006) */
static const char *claim_owner;

bool psre_fs_claim(const char *owner) {
    if (claim_owner && claim_owner != owner) {
        return false;
    }
    claim_owner = owner;
    return true;
}

void psre_fs_release(const char *owner) {
    if (claim_owner == owner) {
        claim_owner = 0;
    }
}

uint32_t psre_fs_devices_generation(void) {
    return 0;
}

const char *psre_fs_claimed_by(void) {
    return claim_owner;
}
