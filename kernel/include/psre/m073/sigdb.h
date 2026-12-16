#ifndef PSRE_M073_SIGDB_H
#define PSRE_M073_SIGDB_H
/*
 * M073 - Malware signature database.
 *
 * Signatures come from text "sources" in ClamAV's database formats, so the public ClamAV signatures can be
 * used as they are (after unpacking the .cvd archives, see tools/clamav_import.sh):
 *
 *   .hdb .hdu   MD5:FileSize:Name                    whole-file MD5
 *   .hsb .hsu   SHA1-or-SHA256:FileSize:Name         whole-file SHA-1 / SHA-256 (hash length decides)
 *   .mdb .mdu   SectionSize:MD5:Name                 MD5 of one PE section
 *   .msb .msu   SectionSize:SHA1-or-SHA256:Name      SHA-1 / SHA-256 of one PE section
 *   .ndb .ndu   Name:Target:Offset:HexSignature      byte pattern (see below)
 *   .fp         MD5:FileSize:Name                    allow list: a file with this hash is never reported
 *   .sfp        SHA1-or-SHA256:FileSize:Name         allow list
 *   .ign2       Name                                 signature names to ignore (false positives)
 *
 * FileSize may be '*' (any size). Text after a fourth ':' (functionality level) is ignored. Lines starting
 * with '#' and empty lines are skipped.
 *
 * Byte patterns (.ndb): Target 0 = any file, 1 = PE, 6 = ELF, 9 = Mach-O (others are skipped and counted
 * as unsupported). Offset: '*', 'n', 'n,m', 'EOF-n', 'EOF-n,m', 'EP+n', 'EP-n', 'EP+n,m'. HexSignature:
 * hex bytes, '??' any byte, 'a?' / '?a' nibble wildcards, '*' any number of bytes, '{n}' '{n-m}' '{n-}'
 * '{-m}' and '[n-m]' gaps, '(aa|bb|cc)' alternatives of equal length. Other ClamAV constructs (negation,
 * boundaries, section offsets, logical signatures) are skipped and counted as unsupported.
 *
 * The database is built in one block of memory from all sources (built-in, boot modules and files loaded
 * at run time) by psre_sigdb_rebuild(); lookups are binary searches, patterns are indexed by two bytes.
 */
#include <stdbool.h>
#include <stdint.h>
#include <psre/m073/pe.h>

#define PSRE_SIGDB_MAX_SOURCES 64u
#define PSRE_SIGDB_NAME_MAX    64u

typedef enum {
    PSRE_HASH_MD5 = 0,
    PSRE_HASH_SHA1,
    PSRE_HASH_SHA256,
    PSRE_HASH_KINDS
} psre_hash_kind_t;

typedef struct {
    char name[PSRE_SIGDB_NAME_MAX]; /* file name, e.g. "main.hdb" */
    const char *data;
    uint64_t size;
    bool builtin;   /* compiled into PSRE */
    bool module;    /* loaded by the boot loader (limine.conf module_path) */
    uint32_t lines; /* signatures accepted from this source at the last rebuild */
    uint32_t rejected;
} psre_sigdb_source_t;

typedef struct {
    bool built;
    uint32_t sources;
    uint32_t file_hashes[PSRE_HASH_KINDS];    /* whole-file hash signatures */
    uint32_t section_hashes[PSRE_HASH_KINDS]; /* PE section hash signatures */
    uint32_t allow_hashes;                    /* .fp / .sfp */
    uint32_t patterns;                        /* usable .ndb byte patterns */
    uint32_t ignored_names;                   /* .ign2 */
    uint32_t unsupported;                     /* lines in a known format using features PSRE lacks */
    uint32_t malformed;                       /* lines that could not be parsed */
    uint32_t unknown_sources;                 /* sources with an unrecognised extension */
    uint64_t memory_bytes;                    /* size of the database block */
} psre_sigdb_stats_t;

/* Memory for the database (kernel: physical pages; host tests: malloc). */
void *psre_m073_alloc(uint64_t bytes);
void psre_m073_free(void *block, uint64_t bytes);

/* Clears all sources and the database (the built-in source is added again). */
void psre_sigdb_reset(void);
/* Adds a source; data must stay valid while it is registered. The format comes from the name's extension. */
bool psre_sigdb_add_source(const char *name, const char *data, uint64_t size, bool module);
uint32_t psre_sigdb_source_count(void);
const psre_sigdb_source_t *psre_sigdb_get_source(uint32_t index);
/* (Re)builds the database from all sources. */
bool psre_sigdb_rebuild(void);
const psre_sigdb_stats_t *psre_sigdb_get_stats(void);

/* Which whole-file hashes a file of this size needs (false for all: no hash signature can match). */
void psre_sigdb_hashes_needed(uint64_t size, bool need[PSRE_HASH_KINDS]);
/* Like psre_sigdb_hashes_needed, ignoring size '*' signatures (used for files too big to read fully). */
void psre_sigdb_hashes_needed_exact(uint64_t size, bool need[PSRE_HASH_KINDS]);
/* Whole-file lookup. Returns the signature name, or 0. *allowed is set when an allow-list entry matched. */
const char *psre_sigdb_lookup(psre_hash_kind_t kind, const uint8_t *hash, uint64_t size, bool *allowed);
/* PE section hash signatures. */
bool psre_sigdb_has_section_hashes(void);
void psre_sigdb_section_hashes_needed(uint64_t section_size, bool need[PSRE_HASH_KINDS]);
const char *psre_sigdb_lookup_section(psre_hash_kind_t kind, const uint8_t *hash, uint64_t section_size);
/* Byte patterns. pe may be 0 if the data is not a PE file. Returns the first matching name, or 0. */
bool psre_sigdb_has_patterns(void);
const char *psre_sigdb_match(const uint8_t *data, uint64_t size, const psre_pe_info_t *pe);
/* True if the signature name is on an .ign2 list. */
bool psre_sigdb_ignored(const char *name);

/* Parses one .ndb hex signature (exposed for tests): returns false if it is malformed or unsupported. */
bool psre_sigdb_pattern_ok(const char *hexsig);
#endif
