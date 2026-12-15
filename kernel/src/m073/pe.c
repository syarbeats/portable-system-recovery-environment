/* M073 - Minimal PE header parser (see psre/m073/pe.h). */
#include <psre/m073/pe.h>

#define SCN_EXECUTE 0x20000000u
#define SCN_WRITE   0x80000000u

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void clear(psre_pe_info_t *pe) {
    uint8_t *p = (uint8_t *)pe;
    for (uint64_t i = 0; i < sizeof(*pe); ++i) {
        p[i] = 0;
    }
}

bool psre_pe_parse(const uint8_t *d, uint64_t n, psre_pe_info_t *pe) {
    if (!pe) {
        return false;
    }
    clear(pe);
    if (!d || n < 0x40u || d[0] != 'M' || d[1] != 'Z') {
        return false;
    }
    uint32_t pe_off = rd32(d + 0x3C);
    if (pe_off < 0x40u || (uint64_t)pe_off + 24u > n || pe_off > 0x10000000u) {
        return false;
    }
    const uint8_t *h = d + pe_off;
    if (h[0] != 'P' || h[1] != 'E' || h[2] != 0 || h[3] != 0) {
        return false;
    }
    pe->is_pe = true;
    pe->machine = rd16(h + 4);
    pe->section_count = rd16(h + 6);
    uint16_t opt_size = rd16(h + 20);
    pe->dll = (rd16(h + 22) & 0x2000u) != 0;
    const uint8_t *opt = h + 24;
    if ((uint64_t)pe_off + 24u + 2u > n) {
        return true;
    }
    uint16_t magic = rd16(opt);
    pe->pe64 = magic == 0x20Bu;
    if ((uint64_t)pe_off + 24u + 20u <= n) {
        pe->entry_rva = rd32(opt + 16);
    }
    uint64_t table = (uint64_t)pe_off + 24u + opt_size;
    for (uint32_t i = 0; i < pe->section_count; ++i) {
        uint64_t at = table + (uint64_t)i * 40u;
        if (at + 40u > n) {
            pe->sections_truncated = true;
            break;
        }
        const uint8_t *s = d + at;
        psre_pe_section_t sec;
        for (uint32_t k = 0; k < 8u; ++k) {
            char c = (char)s[k];
            sec.name[k] = (c >= 0x20 && c < 0x7F) ? c : (c ? '?' : 0);
        }
        sec.name[8] = 0;
        sec.virtual_size = rd32(s + 8);
        sec.virtual_address = rd32(s + 12);
        sec.raw_size = rd32(s + 16);
        sec.raw_offset = rd32(s + 20);
        sec.characteristics = rd32(s + 36);
        if ((sec.characteristics & SCN_EXECUTE) && (sec.characteristics & SCN_WRITE)) {
            pe->wx_section = true;
        }
        if (sec.name[0] == 'U' && sec.name[1] == 'P' && sec.name[2] == 'X') {
            pe->upx = true;
        }
        uint32_t span = sec.virtual_size > sec.raw_size ? sec.virtual_size : sec.raw_size;
        if (!pe->entry_in_section && pe->entry_rva >= sec.virtual_address &&
            pe->entry_rva - sec.virtual_address < span) {
            uint32_t delta = pe->entry_rva - sec.virtual_address;
            if (delta < sec.raw_size) {
                pe->entry_in_section = true;
                pe->entry_offset = (uint64_t)sec.raw_offset + delta;
            }
        }
        if (pe->sections_kept < PSRE_PE_MAX_SECTIONS) {
            pe->sections[pe->sections_kept++] = sec;
        }
    }
    return true;
}

bool psre_is_elf(const uint8_t *d, uint64_t n) {
    return d && n >= 4u && d[0] == 0x7F && d[1] == 'E' && d[2] == 'L' && d[3] == 'F';
}

bool psre_is_macho(const uint8_t *d, uint64_t n) {
    if (!d || n < 4u) {
        return false;
    }
    uint32_t m = rd32(d);
    return m == 0xFEEDFACEu || m == 0xFEEDFACFu || m == 0xCEFAEDFEu || m == 0xCFFAEDFEu || m == 0xBEBAFECAu;
}
