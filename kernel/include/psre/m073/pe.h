#ifndef PSRE_M073_PE_H
#define PSRE_M073_PE_H
/* M073 - Minimal Windows PE (EXE/DLL/SYS) header parser for the malware scanner. Read-only, bounds-checked.
 */
#include <stdbool.h>
#include <stdint.h>

#define PSRE_PE_MAX_SECTIONS 32u

typedef struct {
    char name[9];
    uint32_t virtual_address, virtual_size;
    uint32_t raw_offset, raw_size;
    uint32_t characteristics;
} psre_pe_section_t;

typedef struct {
    bool is_pe; /* "MZ" + valid "PE\0\0" header */
    bool pe64;  /* PE32+ */
    bool dll;   /* IMAGE_FILE_DLL */
    uint16_t machine;
    uint16_t section_count; /* from the header (may exceed the sections kept) */
    uint16_t sections_kept;
    uint32_t entry_rva;
    bool entry_in_section;   /* the entry point lies inside a section */
    uint64_t entry_offset;   /* file offset of the entry point (valid if entry_in_section) */
    bool wx_section;         /* a section is both writable and executable */
    bool upx;                /* UPX0/UPX1 section names */
    bool sections_truncated; /* the section table is cut off by the end of the data */
    psre_pe_section_t sections[PSRE_PE_MAX_SECTIONS];
} psre_pe_info_t;

/* Parses the headers in data[0..length). length may be less than the file (headers only). */
bool psre_pe_parse(const uint8_t *data, uint64_t length, psre_pe_info_t *out);
/* True if the data starts like an ELF or Mach-O executable. */
bool psre_is_elf(const uint8_t *data, uint64_t length);
bool psre_is_macho(const uint8_t *data, uint64_t length);
#endif
