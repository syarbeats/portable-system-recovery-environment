#ifndef PSRE_M073_REG_H
#define PSRE_M073_REG_H
/*
 * M073 - Read-only Windows registry hive ("regf") reader, just enough to list autostart entries:
 * find a key by path, list its values (REG_SZ / REG_EXPAND_SZ as text) and its subkeys.
 * The hive file is read through a callback, so it never has to fit in memory. Every offset is bounds checked;
 * a damaged hive only makes the lookups fail.
 */
#include <stdbool.h>
#include <stdint.h>

#define PSRE_REG_NAME_MAX 128u
#define PSRE_REG_TEXT_MAX 512u

typedef bool (*psre_reg_read_fn)(void *ctx, uint64_t offset, void *buffer, uint32_t length);

typedef struct {
    psre_reg_read_fn read;
    void *ctx;
    uint64_t file_size;
    uint32_t root;      /* root key cell (offset relative to the first hive bin) */
    uint32_t data_size; /* bytes of hive bins */
} psre_reg_hive_t;

typedef bool (*psre_reg_value_cb)(void *ctx, const char *name, uint32_t type, const char *text);
typedef bool (*psre_reg_key_cb)(void *ctx, const char *name, uint32_t key);

bool psre_reg_open(psre_reg_hive_t *hive, psre_reg_read_fn read, void *ctx, uint64_t file_size);
/* path uses '\' between key names, relative to the root key ("Microsoft\\Windows\\CurrentVersion\\Run"). */
bool psre_reg_find_key(const psre_reg_hive_t *hive, const char *path, uint32_t *key);
bool psre_reg_find_subkey(const psre_reg_hive_t *hive, uint32_t parent, const char *name, uint32_t *key);
/* Calls cb for every value; text is the string data for REG_SZ/REG_EXPAND_SZ/REG_MULTI_SZ, else "". */
bool psre_reg_values(const psre_reg_hive_t *hive, uint32_t key, psre_reg_value_cb cb, void *ctx);
/* Reads one string value ("" = the default value). */
bool psre_reg_get_string(const psre_reg_hive_t *hive, uint32_t key, const char *name, char *out,
                         uint32_t cap);
bool psre_reg_subkeys(const psre_reg_hive_t *hive, uint32_t key, psre_reg_key_cb cb, void *ctx);
#endif
