/*
 * M071: read-only NTFS engine. See psre/m071/ntfs.h for what is supported.
 *
 * Layout reminders (all values little-endian):
 *   Boot sector     "NTFS    " at 3, bytes/sector at 0x0B, sectors/cluster at 0x0D, total sectors at 0x28,
 *                   $MFT LCN at 0x30, $MFTMirr LCN at 0x38, clusters per MFT record at 0x40,
 *                   clusters per index block at 0x44, serial number at 0x48.
 *   MFT record      "FILE", update sequence at 0x04/0x06, first attribute at 0x14, flags at 0x16
 *                   (0x01 in use, 0x02 directory), bytes in use at 0x18, base record reference at 0x20.
 *   Attribute       type 0x00, length 0x04, non-resident 0x08, name length 0x09, name offset 0x0A, flags
 * 0x0C. Resident: value length 0x10, value offset 0x14. Non-resident: start VCN 0x10, last VCN 0x18, runlist
 * offset 0x20, compression unit 0x22, allocated size 0x28, data size 0x30, initialized size 0x38. Index block
 * "INDX", update sequence, VCN at 0x10, node header at 0x18.
 *
 * Nothing in this file writes to the volume.
 */
#include <psre/m071/ntfs.h>
#include <stddef.h>

#define SECTOR_SIZE     512u
#define MAX_RECORD_SIZE 4096u
#define MAX_INDEX_SIZE  4096u
#define MAX_INDEX_DEPTH 8u
#define MFT_MAX_RUNS    1024u
#define DIR_MAX_RUNS    1024u
#define FILE_MAX_RUNS   4096u
#define ALIST_MAX_RUNS  256u
#define ALIST_MAX_BYTES 32768u
#define CU_MAX_BYTES    65536u /* compression unit: 16 clusters of at most 4 KiB */
#define LZNT1_CHUNK     4096u

#define AT_STANDARD_INFORMATION 0x10u
#define AT_ATTRIBUTE_LIST       0x20u
#define AT_FILE_NAME            0x30u
#define AT_VOLUME_NAME          0x60u
#define AT_VOLUME_INFORMATION   0x70u
#define AT_DATA                 0x80u
#define AT_INDEX_ROOT           0x90u
#define AT_INDEX_ALLOCATION     0xA0u
#define AT_REPARSE_POINT        0xC0u
#define AT_END                  0xFFFFFFFFu

#define ATTR_FLAG_COMPRESSED_MASK 0x00FFu
#define ATTR_FLAG_ENCRYPTED       0x4000u

#define RECORD_IN_USE    0x0001u
#define RECORD_DIRECTORY 0x0002u

#define FILE_NAME_POSIX     0u
#define FILE_NAME_WIN32     1u
#define FILE_NAME_DOS       2u
#define FILE_NAME_WIN32_DOS 3u
#define FILE_ATTR_DIRECTORY 0x10u
#define FILE_ATTR_DIR_INDEX 0x10000000u /* "has $I30 index" = directory, as stored in $FILE_NAME */
#define REPARSE_TAG_WOF     0x80000017u
#define FIRST_USER_RECORD   16u
#define REF_MASK            0x0000FFFFFFFFFFFFull
#define SPARSE_LCN          UINT64_MAX

typedef struct {
    uint64_t vcn;
    uint64_t lcn; /* SPARSE_LCN for a hole */
    uint64_t length;
} run_t;

typedef struct {
    bool resident;
    uint16_t flags;
    uint8_t compression_unit; /* log2 of clusters per compression unit */
    uint64_t data_size, init_size, alloc_size;
    uint8_t *resident_data; /* NULL: sizes only */
    uint32_t resident_cap, resident_len;
    run_t *runs; /* NULL: sizes only */
    uint32_t run_cap, run_count;
    uint64_t next_vcn;
} stream_t;

/* ---- state
 * ------------------------------------------------------------------------------------------------- */
static psre_ntfs_read_fn reader;
static psre_ntfs_bulk_read_fn bulk_reader;

void psre_ntfs_set_bulk_reader(psre_ntfs_bulk_read_fn fn) {
    bulk_reader = fn;
}

static void *reader_ctx;
static uint64_t volume_limit; /* sectors that may be read */
static psre_ntfs_volume_t vol;
static bool mounted;
static const char *last_error = "no error";

static uint8_t sector_buf[SECTOR_SIZE] __attribute__((aligned(16)));
static uint8_t rec_base[MAX_RECORD_SIZE] __attribute__((aligned(16)));
static uint8_t rec_seg[MAX_RECORD_SIZE] __attribute__((aligned(16)));
static uint8_t index_bufs[MAX_INDEX_DEPTH][MAX_INDEX_SIZE] __attribute__((aligned(16)));
static uint8_t root_value[MAX_RECORD_SIZE] __attribute__((aligned(16)));
static uint8_t file_resident[MAX_RECORD_SIZE] __attribute__((aligned(16)));
static uint8_t alist_buf[ALIST_MAX_BYTES] __attribute__((aligned(16)));
static uint8_t cu_in[CU_MAX_BYTES] __attribute__((aligned(16)));
static uint8_t cu_out[CU_MAX_BYTES] __attribute__((aligned(16)));

static run_t mft_runs_a[MFT_MAX_RUNS], mft_runs_b[MFT_MAX_RUNS];
static run_t dir_runs[DIR_MAX_RUNS];
static run_t file_runs[FILE_MAX_RUNS];
static run_t alist_runs[ALIST_MAX_RUNS];

static stream_t mft_a, mft_b;
static stream_t *mft; /* stream used to locate MFT records */
static stream_t root_stream, dir_stream, file_stream, size_stream, alist_stream;

static bool file_cached;
static uint64_t file_cached_ref;
static bool cu_cached;
static uint64_t cu_cached_index;
static uint32_t index_blocks_visited, index_blocks_limit;

/* ---- small helpers
 * ----------------------------------------------------------------------------------------- */
/* rep movsb / rep stosb: the kernel has no memcpy/memset, and the compiler must not invent calls to them. */
static void mem_copy(void *dst, const void *src, size_t n) {
    __asm__ volatile("rep movsb" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
}

static void mem_zero(void *dst, size_t n) {
    __asm__ volatile("rep stosb" : "+D"(dst), "+c"(n) : "a"(0) : "memory");
}

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static void wr16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static bool fail(const char *why) {
    last_error = why;
    return false;
}

static char ascii_upper(char c) {
    return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
}

static bool is_power_of_two(uint64_t x) {
    return x && !(x & (x - 1));
}

/* UTF-16LE name -> ASCII. Returns true if the whole name fitted. */
static bool name_to_ascii(const uint8_t *utf16, uint32_t units, char *out, uint32_t cap) {
    uint32_t n = 0;
    bool complete = true;
    for (uint32_t i = 0; i < units; ++i) {
        uint16_t u = rd16(utf16 + 2u * i);
        if (u >= 0xDC00u && u <= 0xDFFFu) {
            continue; /* low surrogate: its high surrogate already produced a '?' */
        }
        if (n + 1u >= cap) {
            complete = false;
            break;
        }
        out[n++] = (u >= 0x20u && u < 0x7Fu) ? (char)u : '?';
    }
    out[n] = 0;
    return complete;
}

/* Case-insensitive compare of a UTF-16 name against ASCII input; '?' in the input matches any non-ASCII char.
 */
static bool name_matches(const uint8_t *utf16, uint32_t units, const char *ascii) {
    uint32_t j = 0;
    for (uint32_t i = 0; i < units; ++i) {
        uint16_t u = rd16(utf16 + 2u * i);
        if (u >= 0xDC00u && u <= 0xDFFFu) {
            continue;
        }
        char c = ascii[j++];
        if (!c) {
            return false;
        }
        if (u >= 0x80u) {
            if (c != '?') {
                return false;
            }
        } else if (ascii_upper((char)u) != ascii_upper(c)) {
            return false;
        }
    }
    return ascii[j] == 0;
}

/* Attribute-name compare: exact, ASCII; NULL means "unnamed". */
static bool attr_name_is(const uint8_t *utf16, uint32_t units, const char *name) {
    if (!name) {
        return units == 0;
    }
    uint32_t i = 0;
    for (; i < units; ++i) {
        if (!name[i] || rd16(utf16 + 2u * i) != (uint8_t)name[i]) {
            return false;
        }
    }
    return name[i] == 0;
}

/* ---- sector and stream reads
 * ------------------------------------------------------------------------------- */
static bool read_volume_bytes(uint64_t byte_offset, uint8_t *dst, uint32_t length) {
    while (length) {
        uint64_t sector = byte_offset / SECTOR_SIZE;
        uint32_t within = (uint32_t)(byte_offset % SECTOR_SIZE);
        if (sector >= volume_limit) {
            return fail("read beyond the end of the NTFS volume");
        }
        if (bulk_reader && within == 0u && length >= SECTOR_SIZE) {
            uint64_t count = length / SECTOR_SIZE;
            if (count > 64u) {
                count = 64u;
            }
            if (count > volume_limit - sector) {
                count = volume_limit - sector;
            }
            if (!bulk_reader(reader_ctx, sector, (uint32_t)count, dst)) {
                return fail("disk read error");
            }
            dst += count * SECTOR_SIZE;
            byte_offset += count * SECTOR_SIZE;
            length -= (uint32_t)(count * SECTOR_SIZE);
            continue;
        }
        if (!reader(reader_ctx, sector, sector_buf)) {
            return fail("disk read error");
        }
        uint32_t take = SECTOR_SIZE - within;
        if (take > length) {
            take = length;
        }
        mem_copy(dst, sector_buf + within, take);
        dst += take;
        byte_offset += take;
        length -= take;
    }
    return true;
}

static const run_t *find_run(const stream_t *s, uint64_t vcn) {
    uint32_t lo = 0, hi = s->run_count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        const run_t *r = &s->runs[mid];
        if (vcn < r->vcn) {
            hi = mid;
        } else if (vcn >= r->vcn + r->length) {
            lo = mid + 1u;
        } else {
            return r;
        }
    }
    return 0;
}

/* Reads allocated (on-disk) bytes of a non-resident stream; holes read as zeros. No decompression. */
static bool stream_read_raw(const stream_t *s, uint64_t vbyte, uint8_t *dst, uint32_t length) {
    const uint64_t cs = vol.cluster_size;
    while (length) {
        uint64_t vcn = vbyte / cs;
        uint64_t within = vbyte % cs;
        const run_t *r = s->runs ? find_run(s, vcn) : 0;
        if (!r) {
            return fail("read beyond the allocated part of an attribute");
        }
        uint64_t available = (r->vcn + r->length - vcn) * cs - within;
        uint32_t take = (available < length) ? (uint32_t)available : length;
        if (r->lcn == SPARSE_LCN) {
            mem_zero(dst, take);
        } else {
            uint64_t byte = (r->lcn + (vcn - r->vcn)) * cs + within;
            if (!read_volume_bytes(byte, dst, take)) {
                return false;
            }
        }
        dst += take;
        vbyte += take;
        length -= take;
    }
    return true;
}

/* Applies the update sequence array ("fixups") of an MFT record or index block. */
static bool apply_fixups(uint8_t *buf, uint32_t size, const char magic[4]) {
    if (buf[0] != (uint8_t)magic[0] || buf[1] != (uint8_t)magic[1] || buf[2] != (uint8_t)magic[2] ||
        buf[3] != (uint8_t)magic[3]) {
        return fail(magic[0] == 'F' ? "MFT record has no FILE signature"
                                    : "index block has no INDX signature");
    }
    uint32_t usa_offset = rd16(buf + 4);
    uint32_t usa_count = rd16(buf + 6);
    if (usa_count != size / SECTOR_SIZE + 1u || usa_offset < 8u || usa_offset + 2u * usa_count > size) {
        return fail("corrupt update sequence array");
    }
    uint16_t usn = rd16(buf + usa_offset);
    for (uint32_t i = 1; i < usa_count; ++i) {
        uint8_t *tail = buf + i * SECTOR_SIZE - 2u;
        if (rd16(tail) != usn) {
            return fail("torn write: update sequence number mismatch");
        }
        wr16(tail, rd16(buf + usa_offset + 2u * i));
    }
    return true;
}

static bool read_record(uint64_t ref, uint8_t *buf) {
    if (ref >= vol.mft_records) {
        return fail("MFT record number out of range");
    }
    if (!stream_read_raw(mft, ref * vol.mft_record_size, buf, vol.mft_record_size)) {
        return false;
    }
    if (!apply_fixups(buf, vol.mft_record_size, "FILE")) {
        return false;
    }
    uint32_t first = rd16(buf + 0x14);
    uint32_t used = rd32(buf + 0x18);
    if (used > vol.mft_record_size || first < 0x30u || first + 8u > used) {
        return fail("corrupt MFT record header");
    }
    return true;
}

/* Finds the next attribute of the given type and name in a record (after "after", or from the start). */
static const uint8_t *find_attr(const uint8_t *rec, uint32_t type, const char *name, bool any_name,
                                const uint8_t *after) {
    uint32_t used = rd32(rec + 0x18);
    const uint8_t *end = rec + used;
    const uint8_t *p = after ? after + rd32(after + 4) : rec + rd16(rec + 0x14);
    while (p + 8 <= end) {
        uint32_t t = rd32(p);
        if (t == AT_END) {
            break;
        }
        uint32_t len = rd32(p + 4);
        if (len < 0x18u || len > (uint32_t)(end - p)) {
            fail("corrupt attribute length");
            return 0;
        }
        if (t == type) {
            uint32_t name_len = p[9];
            uint32_t name_off = rd16(p + 0x0A);
            bool nonresident = p[8] != 0;
            if ((nonresident && len < 0x40u) || name_off + 2u * name_len > len) {
                fail("corrupt attribute header");
                return 0;
            }
            if (any_name || attr_name_is(p + name_off, name_len, name)) {
                return p;
            }
        }
        p += len;
    }
    return 0;
}

static bool resident_value(const uint8_t *attr, const uint8_t **value, uint32_t *length) {
    uint32_t len = rd32(attr + 4);
    uint32_t vlen = rd32(attr + 0x10);
    uint32_t voff = rd16(attr + 0x14);
    if (attr[8] || voff > len || vlen > len - voff) {
        return fail("corrupt resident attribute");
    }
    *value = attr + voff;
    *length = vlen;
    return true;
}

static bool decode_runs(const uint8_t *attr, stream_t *s) {
    uint32_t len = rd32(attr + 4);
    uint32_t offset = rd16(attr + 0x20);
    if (offset >= len) {
        return fail("corrupt runlist offset");
    }
    const uint8_t *p = attr + offset;
    const uint8_t *end = attr + len;
    uint64_t vcn = rd64(attr + 0x10);
    uint64_t last_vcn = rd64(attr + 0x18);
    int64_t lcn = 0;
    while (p < end && *p) {
        uint8_t header = *p++;
        uint32_t len_bytes = header & 0x0Fu;
        uint32_t off_bytes = header >> 4;
        if (!len_bytes || len_bytes > 8u || off_bytes > 8u || (uint32_t)(end - p) < len_bytes + off_bytes) {
            return fail("corrupt runlist");
        }
        uint64_t count = 0;
        for (uint32_t i = 0; i < len_bytes; ++i) {
            count |= (uint64_t)p[i] << (8u * i);
        }
        p += len_bytes;
        uint64_t run_lcn = SPARSE_LCN;
        if (off_bytes) {
            uint64_t delta = 0;
            for (uint32_t i = 0; i < off_bytes; ++i) {
                delta |= (uint64_t)p[i] << (8u * i);
            }
            if (p[off_bytes - 1u] & 0x80u) {
                for (uint32_t i = off_bytes; i < 8u; ++i) {
                    delta |= (uint64_t)0xFFu << (8u * i);
                }
            }
            p += off_bytes;
            lcn += (int64_t)delta;
            if (lcn < 0 || (uint64_t)lcn >= vol.total_clusters ||
                count > vol.total_clusters - (uint64_t)lcn) {
                return fail("runlist points outside the volume");
            }
            run_lcn = (uint64_t)lcn;
        }
        if (!count || vcn + count < vcn) {
            return fail("corrupt runlist length");
        }
        if (s->run_count >= s->run_cap) {
            return fail("file is too fragmented for this build (extent table full)");
        }
        s->runs[s->run_count].vcn = vcn;
        s->runs[s->run_count].lcn = run_lcn;
        s->runs[s->run_count].length = count;
        ++s->run_count;
        vcn += count;
    }
    if (vcn != last_vcn + 1u && !(vcn == 0 && last_vcn == UINT64_MAX)) {
        return fail("runlist does not match the attribute's VCN range");
    }
    return true;
}

/* Loads one part of an attribute into s. The first part carries the sizes. */
static bool load_attr_part(stream_t *s, const uint8_t *attr, bool first) {
    if (!attr[8]) {
        const uint8_t *value;
        uint32_t vlen;
        if (!first || !resident_value(attr, &value, &vlen)) {
            return fail("corrupt resident attribute");
        }
        s->resident = true;
        s->flags = rd16(attr + 0x0C);
        s->data_size = s->init_size = s->alloc_size = vlen;
        s->resident_len = vlen;
        if (s->resident_data) {
            if (vlen > s->resident_cap) {
                return fail("resident attribute too large");
            }
            mem_copy(s->resident_data, value, vlen);
        }
        return true;
    }
    uint64_t start_vcn = rd64(attr + 0x10);
    if (first) {
        if (start_vcn != 0) {
            return fail("first attribute extent does not start at VCN 0");
        }
        s->flags = rd16(attr + 0x0C);
        s->compression_unit = attr[0x22];
        s->alloc_size = rd64(attr + 0x28);
        s->data_size = rd64(attr + 0x30);
        s->init_size = rd64(attr + 0x38);
        if (s->init_size > s->data_size) {
            s->init_size = s->data_size;
        }
    } else if (start_vcn != s->next_vcn) {
        return fail("attribute extents are not contiguous");
    }
    s->next_vcn = rd64(attr + 0x18) + 1u;
    return s->runs ? decode_runs(attr, s) : true;
}

static void stream_reset(stream_t *s) {
    s->resident = false;
    s->flags = 0;
    s->compression_unit = 0;
    s->data_size = s->init_size = s->alloc_size = 0;
    s->resident_len = 0;
    s->run_count = 0;
    s->next_vcn = 0;
}

static bool read_attribute_list(const uint8_t *attr, uint32_t *length) {
    if (!attr[8]) {
        const uint8_t *value;
        uint32_t vlen;
        if (!resident_value(attr, &value, &vlen) || vlen > ALIST_MAX_BYTES) {
            return fail("attribute list is too large");
        }
        mem_copy(alist_buf, value, vlen);
        *length = vlen;
        return true;
    }
    stream_reset(&alist_stream);
    if (!load_attr_part(&alist_stream, attr, true)) {
        return false;
    }
    if (alist_stream.data_size > ALIST_MAX_BYTES) {
        return fail("attribute list is too large");
    }
    *length = (uint32_t)alist_stream.data_size;
    return stream_read_raw(&alist_stream, 0, alist_buf, *length);
}

/*
 * Opens attribute (type, name) of base record ref into s, following $ATTRIBUTE_LIST if present.
 * On return rec_base holds the base record.
 */
static bool open_stream(uint64_t ref, uint32_t type, const char *name, stream_t *s) {
    stream_reset(s);
    if (!read_record(ref, rec_base)) {
        return false;
    }
    if (!(rd16(rec_base + 0x16) & RECORD_IN_USE)) {
        return fail("MFT record is not in use (deleted file)");
    }
    if (rd64(rec_base + 0x20) & REF_MASK) {
        return fail("MFT record is an extension record, not a file");
    }
    const uint8_t *list = find_attr(rec_base, AT_ATTRIBUTE_LIST, 0, true, 0);
    if (!list) {
        const uint8_t *a = find_attr(rec_base, type, name, false, 0);
        if (!a) {
            return fail("attribute not found");
        }
        return load_attr_part(s, a, true);
    }
    uint32_t list_len = 0;
    if (!read_attribute_list(list, &list_len)) {
        return false;
    }
    bool found = false;
    uint32_t pos = 0;
    while (pos + 0x1Au <= list_len) {
        const uint8_t *e = alist_buf + pos;
        uint32_t e_type = rd32(e);
        uint32_t e_len = rd16(e + 4);
        uint32_t e_name_len = e[6];
        uint32_t e_name_off = e[7];
        if (e_len < 0x1Au || e_len > list_len - pos || e_name_off + 2u * e_name_len > e_len) {
            return fail("corrupt attribute list");
        }
        pos += e_len;
        if (e_type != type || !attr_name_is(e + e_name_off, e_name_len, name)) {
            continue;
        }
        uint64_t start_vcn = rd64(e + 8);
        uint64_t segment = rd64(e + 0x10) & REF_MASK;
        const uint8_t *rec = rec_base;
        if (segment != ref) {
            if (!read_record(segment, rec_seg)) {
                return false;
            }
            if ((rd64(rec_seg + 0x20) & REF_MASK) != ref) {
                return fail("attribute list points to a record of another file");
            }
            rec = rec_seg;
        }
        const uint8_t *a = find_attr(rec, type, name, false, 0);
        while (a && a[8] && rd64(a + 0x10) != start_vcn) {
            a = find_attr(rec, type, name, false, a);
        }
        if (!a) {
            return fail("attribute list points to a missing attribute");
        }
        if (!load_attr_part(s, a, !found)) {
            return false;
        }
        found = true;
        if (s->resident) {
            break;
        }
    }
    if (!found) {
        return fail("attribute not found");
    }
    return true;
}

/* ---- boot sector and mount
 * --------------------------------------------------------------------------------- */
bool psre_ntfs_check_boot(const uint8_t s[512], psre_ntfs_volume_t *out) {
    static const char oem[8] = {'N', 'T', 'F', 'S', ' ', ' ', ' ', ' '};
    if (!s || !out) {
        return false;
    }
    for (unsigned i = 0; i < 8; ++i) {
        if (s[3 + i] != (uint8_t)oem[i]) {
            return fail("not an NTFS boot sector");
        }
    }
    if (s[510] != 0x55 || s[511] != 0xAA) {
        return fail("NTFS boot sector has no 55AA signature");
    }
    psre_ntfs_volume_t v;
    mem_zero(&v, sizeof v);
    v.bytes_per_sector = rd16(s + 0x0B);
    if (v.bytes_per_sector != SECTOR_SIZE) {
        return fail("NTFS volumes with sectors other than 512 bytes are not supported");
    }
    uint8_t spc = s[0x0D];
    if (spc == 0) {
        return fail("NTFS boot sector: zero sectors per cluster");
    }
    if (spc > 0x80u && 256u - spc > 12u) {
        return fail("NTFS boot sector: invalid cluster size"); /* also keeps the shift below in range */
    }
    v.sectors_per_cluster = (spc <= 0x80u) ? spc : (1u << (256u - spc));
    if (!is_power_of_two(v.sectors_per_cluster) || v.sectors_per_cluster > 4096u) {
        return fail("NTFS boot sector: invalid cluster size");
    }
    v.cluster_size = v.sectors_per_cluster * SECTOR_SIZE;
    v.total_sectors = rd64(s + 0x28);
    v.total_clusters = v.total_sectors / v.sectors_per_cluster;
    v.mft_lcn = rd64(s + 0x30);
    v.mftmirr_lcn = rd64(s + 0x38);
    int8_t mft_c = (int8_t)s[0x40];
    int8_t idx_c = (int8_t)s[0x44];
    v.mft_record_size =
        (mft_c > 0) ? (uint32_t)mft_c * v.cluster_size : (mft_c >= -31 ? (1u << (uint32_t)(-mft_c)) : 0u);
    v.index_record_size =
        (idx_c > 0) ? (uint32_t)idx_c * v.cluster_size : (idx_c >= -31 ? (1u << (uint32_t)(-idx_c)) : 0u);
    v.serial_number = rd64(s + 0x48);
    if (!v.total_clusters || v.mft_lcn >= v.total_clusters || v.mftmirr_lcn >= v.total_clusters) {
        return fail("NTFS boot sector: MFT location outside the volume");
    }
    if (!is_power_of_two(v.mft_record_size) || v.mft_record_size < 512u ||
        v.mft_record_size > MAX_RECORD_SIZE) {
        return fail("NTFS boot sector: unsupported MFT record size");
    }
    if (!is_power_of_two(v.index_record_size) || v.index_record_size < 512u ||
        v.index_record_size > MAX_INDEX_SIZE) {
        return fail("NTFS boot sector: unsupported index block size");
    }
    v.valid = true;
    mem_copy(out, &v, sizeof v);
    return true;
}

static void stream_bind(stream_t *s, run_t *runs, uint32_t cap, uint8_t *res, uint32_t res_cap) {
    s->runs = runs;
    s->run_cap = cap;
    s->resident_data = res;
    s->resident_cap = res_cap;
    stream_reset(s);
}

/* Loads $MFT's own $DATA runlist, starting from a bootstrap run at lcn. */
static bool load_mft(uint64_t lcn) {
    /* Bootstrap: assume the first 16 records are contiguous at lcn (always true for a valid volume). */
    uint64_t boot_bytes = 16ull * vol.mft_record_size;
    uint64_t boot_clusters = (boot_bytes + vol.cluster_size - 1u) / vol.cluster_size;
    stream_reset(&mft_a);
    mft_a.runs[0].vcn = 0;
    mft_a.runs[0].lcn = lcn;
    mft_a.runs[0].length = boot_clusters;
    mft_a.run_count = 1;
    mft = &mft_a;
    vol.mft_records = 16;
    if (!read_record(0, rec_base)) {
        return false;
    }
    const uint8_t *data = find_attr(rec_base, AT_DATA, 0, false, 0);
    if (!data || !data[8]) {
        return fail("$MFT has no non-resident $DATA attribute");
    }
    /* Pass 1: the runs stored in record 0 itself. */
    stream_reset(&mft_b);
    if (!load_attr_part(&mft_b, data, true)) {
        return false;
    }
    mft = &mft_b;
    vol.mft_records = mft_b.data_size / vol.mft_record_size;
    /* Pass 2: a fragmented $MFT can continue in extension records listed in $ATTRIBUTE_LIST. */
    if (find_attr(rec_base, AT_ATTRIBUTE_LIST, 0, true, 0)) {
        if (!open_stream(0, AT_DATA, 0, &mft_a)) {
            return false;
        }
        mft = &mft_a;
        vol.mft_records = mft_a.data_size / vol.mft_record_size;
    }
    if (vol.mft_records < FIRST_USER_RECORD) {
        return fail("$MFT is too small");
    }
    return true;
}

static void read_volume_information(void) {
    vol.label[0] = 0;
    if (!read_record(3, rec_base)) {
        return;
    }
    const uint8_t *a = find_attr(rec_base, AT_VOLUME_NAME, 0, true, 0);
    const uint8_t *value;
    uint32_t len;
    if (a && resident_value(a, &value, &len)) {
        (void)name_to_ascii(value, len / 2u, vol.label, sizeof vol.label);
    }
    a = find_attr(rec_base, AT_VOLUME_INFORMATION, 0, true, 0);
    if (a && resident_value(a, &value, &len) && len >= 12u) {
        vol.major_version = value[8];
        vol.minor_version = value[9];
        vol.dirty = (rd16(value + 10) & 0x0001u) != 0;
    }
}

bool psre_ntfs_mount(psre_ntfs_read_fn read_fn, void *ctx, uint64_t volume_sectors) {
    mounted = false;
    file_cached = false;
    cu_cached = false;
    if (!read_fn) {
        return fail("no sector reader");
    }
    reader = read_fn;
    reader_ctx = ctx;
    volume_limit = UINT64_MAX;
    if (!reader(reader_ctx, 0, sector_buf)) {
        return fail("cannot read the NTFS boot sector");
    }
    psre_ntfs_volume_t v;
    if (!psre_ntfs_check_boot(sector_buf, &v)) {
        return false;
    }
    mem_copy(&vol, &v, sizeof v);
    volume_limit = volume_sectors ? volume_sectors : vol.total_sectors + 1u;
    if (vol.total_sectors < volume_limit) {
        /* Reads stay inside the file system; the backup boot sector follows the last cluster. */
        volume_limit = vol.total_sectors + 1u;
    }
    stream_bind(&mft_a, mft_runs_a, MFT_MAX_RUNS, 0, 0);
    stream_bind(&mft_b, mft_runs_b, MFT_MAX_RUNS, 0, 0);
    stream_bind(&root_stream, 0, 0, root_value, sizeof root_value);
    stream_bind(&dir_stream, dir_runs, DIR_MAX_RUNS, 0, 0);
    stream_bind(&file_stream, file_runs, FILE_MAX_RUNS, file_resident, sizeof file_resident);
    stream_bind(&size_stream, 0, 0, 0, 0);
    stream_bind(&alist_stream, alist_runs, ALIST_MAX_RUNS, 0, 0);

    if (!load_mft(vol.mft_lcn)) {
        /* Damaged first MFT records: retry from the mirror copy ($MFTMirr holds records 0-3). */
        const char *first_error = last_error;
        if (!load_mft(vol.mftmirr_lcn)) {
            return fail(first_error);
        }
    }
    read_volume_information();
    if (!read_record(PSRE_NTFS_ROOT_REF, rec_base) || !(rd16(rec_base + 0x16) & RECORD_DIRECTORY)) {
        return fail("root directory record is missing or damaged");
    }
    mounted = true;
    last_error = "no error";
    return true;
}

void psre_ntfs_unmount(void) {
    mounted = false;
    file_cached = false;
    cu_cached = false;
    vol.valid = false;
}

bool psre_ntfs_is_mounted(void) {
    return mounted;
}

const psre_ntfs_volume_t *psre_ntfs_get_volume(void) {
    return mounted ? &vol : 0;
}

const char *psre_ntfs_last_error(void) {
    return last_error ? last_error : "unknown error";
}

/* ---- directories
 * ------------------------------------------------------------------------------------------- */
typedef bool (*raw_entry_cb)(void *ctx, const uint8_t *key, uint32_t key_len, uint64_t ref);

typedef struct {
    raw_entry_cb cb;
    void *ctx;
    bool stop;
    bool has_allocation;
    uint64_t vcn_unit;
} walk_t;

static bool walk_block(walk_t *w, uint64_t vcn, uint32_t depth);

static bool walk_entries(walk_t *w, const uint8_t *p, const uint8_t *end, uint32_t depth) {
    while (p + 0x10 <= end) {
        uint32_t len = rd16(p + 8);
        uint32_t key_len = rd16(p + 10);
        uint32_t flags = rd16(p + 12);
        if (len < 0x10u || len > (uint32_t)(end - p)) {
            return fail("corrupt directory index entry");
        }
        if (flags & 0x01u) {
            if (!w->has_allocation || len < 0x18u) {
                return fail("directory index points to a missing child block");
            }
            if (!walk_block(w, rd64(p + len - 8u), depth + 1u)) {
                return false;
            }
            if (w->stop) {
                return true;
            }
        }
        if (flags & 0x02u) {
            return true; /* last entry of the node: carries no name */
        }
        if (key_len < 0x42u || 0x10u + key_len > len) {
            return fail("corrupt directory index key");
        }
        if (!w->cb(w->ctx, p + 0x10, key_len, rd64(p) & REF_MASK)) {
            w->stop = true;
            return true;
        }
        p += len;
    }
    return true;
}

static bool walk_block(walk_t *w, uint64_t vcn, uint32_t depth) {
    if (depth >= MAX_INDEX_DEPTH) {
        return fail("directory index is deeper than supported");
    }
    if (++index_blocks_visited > index_blocks_limit) {
        return fail("directory index loops (corrupt volume)");
    }
    uint8_t *buf = index_bufs[depth];
    uint32_t size = vol.index_record_size;
    if (vcn > UINT64_MAX / w->vcn_unit) {
        return fail("corrupt directory index VCN");
    }
    if (!stream_read_raw(&dir_stream, vcn * w->vcn_unit, buf, size) || !apply_fixups(buf, size, "INDX")) {
        return false;
    }
    if (rd64(buf + 0x10) != vcn) {
        return fail("index block VCN mismatch");
    }
    const uint8_t *node = buf + 0x18;
    uint32_t first = rd32(node);
    uint32_t used = rd32(node + 4);
    if (first < 0x10u || used > size - 0x18u || first > used) {
        return fail("corrupt index block header");
    }
    return walk_entries(w, node + first, node + used, depth);
}

static bool dir_walk(uint64_t dir_ref, raw_entry_cb cb, void *ctx) {
    if (!mounted) {
        return fail("no NTFS volume mounted");
    }
    if (!open_stream(dir_ref, AT_INDEX_ROOT, "$I30", &root_stream)) {
        if (!(rd16(rec_base + 0x16) & RECORD_DIRECTORY)) {
            return fail("not a directory");
        }
        return false;
    }
    if (!root_stream.resident || root_stream.resident_len < 0x20u) {
        return fail("corrupt $INDEX_ROOT");
    }
    const uint8_t *v = root_value;
    if (rd32(v) != AT_FILE_NAME) {
        return fail("directory index is not a file-name index");
    }
    const uint8_t *node = v + 0x10;
    uint32_t first = rd32(node);
    uint32_t used = rd32(node + 4);
    if (first < 0x10u || used > root_stream.resident_len - 0x10u || first > used) {
        return fail("corrupt $INDEX_ROOT header");
    }
    walk_t w;
    w.cb = cb;
    w.ctx = ctx;
    w.stop = false;
    w.has_allocation = (node[0x0C] & 0x01u) != 0;
    w.vcn_unit = (vol.index_record_size >= vol.cluster_size) ? vol.cluster_size : SECTOR_SIZE;
    if (w.has_allocation) {
        if (!open_stream(dir_ref, AT_INDEX_ALLOCATION, "$I30", &dir_stream)) {
            return false;
        }
        if (dir_stream.resident) {
            return fail("corrupt $INDEX_ALLOCATION");
        }
    }
    index_blocks_visited = 0;
    index_blocks_limit =
        (uint32_t)((w.has_allocation ? dir_stream.alloc_size / vol.index_record_size : 0) * 2u + 4u);
    return walk_entries(&w, node + first, node + used, 0);
}

static void entry_from_key(const uint8_t *key, uint64_t ref, psre_ntfs_entry_t *e) {
    uint32_t flags = rd32(key + 0x38);
    e->ref = ref;
    e->parent_ref = rd64(key) & REF_MASK;
    e->directory = (flags & (FILE_ATTR_DIR_INDEX | FILE_ATTR_DIRECTORY)) != 0;
    e->attributes = (flags & 0xFFFFu) | (e->directory ? FILE_ATTR_DIRECTORY : 0u);
    e->size = e->directory ? 0 : rd64(key + 0x30);
    e->name_truncated = !name_to_ascii(key + 0x42, key[0x40], e->name, sizeof e->name);
}

static bool key_is_valid(const uint8_t *key, uint32_t key_len) {
    return 0x42u + 2u * (uint32_t)key[0x40] <= key_len;
}

typedef struct {
    psre_ntfs_dir_cb cb;
    void *ctx;
    uint32_t count;
} list_ctx_t;

static bool list_one(void *ctx, const uint8_t *key, uint32_t key_len, uint64_t ref) {
    list_ctx_t *l = (list_ctx_t *)ctx;
    if (!key_is_valid(key, key_len) || key[0x41] == FILE_NAME_DOS || ref < FIRST_USER_RECORD) {
        return true; /* DOS alias, metafile or ".": not shown */
    }
    psre_ntfs_entry_t e;
    entry_from_key(key, ref, &e);
    ++l->count;
    return l->cb ? l->cb(l->ctx, &e) : true;
}

bool psre_ntfs_read_dir(uint64_t dir_ref, psre_ntfs_dir_cb cb, void *ctx, uint32_t *total) {
    list_ctx_t l;
    l.cb = cb;
    l.ctx = ctx;
    l.count = 0;
    bool ok = dir_walk(dir_ref, list_one, &l);
    if (total) {
        *total = l.count;
    }
    return ok;
}

typedef struct {
    const char *name;
    psre_ntfs_entry_t *out;
    bool found;
} lookup_ctx_t;

static bool lookup_one(void *ctx, const uint8_t *key, uint32_t key_len, uint64_t ref) {
    lookup_ctx_t *l = (lookup_ctx_t *)ctx;
    if (!key_is_valid(key, key_len) || ref < FIRST_USER_RECORD) {
        return true;
    }
    if (!name_matches(key + 0x42, key[0x40], l->name)) {
        return true;
    }
    entry_from_key(key, ref, l->out);
    l->found = true;
    return false;
}

bool psre_ntfs_lookup(uint64_t dir_ref, const char *name, psre_ntfs_entry_t *out) {
    if (!name || !*name || !out) {
        return fail("empty name");
    }
    lookup_ctx_t l;
    l.name = name;
    l.out = out;
    l.found = false;
    if (!dir_walk(dir_ref, lookup_one, &l)) {
        return false;
    }
    if (!l.found) {
        return fail("name not found");
    }
    /* A DOS alias was matched: show the long (Win32) name instead. */
    char matched[PSRE_NTFS_NAME_MAX];
    mem_copy(matched, out->name, sizeof matched);
    if (psre_ntfs_stat(out->ref, out)) {
        return true;
    }
    mem_copy(out->name, matched, sizeof matched);
    return fail("directory entry points to an unreadable MFT record");
}

/* ---- file information and data
 * ----------------------------------------------------------------------------- */
static uint32_t name_rank(uint8_t ns) {
    switch (ns) {
        case FILE_NAME_WIN32:
        case FILE_NAME_WIN32_DOS:
            return 3;
        case FILE_NAME_POSIX:
            return 2;
        default:
            return 1;
    }
}

static void consider_file_name(const uint8_t *attr, psre_ntfs_entry_t *out, uint32_t *best) {
    const uint8_t *value;
    uint32_t len;
    if (!resident_value(attr, &value, &len) || len < 0x42u || !key_is_valid(value, len)) {
        return;
    }
    uint32_t rank = name_rank(value[0x41]);
    if (rank > *best) {
        *best = rank;
        out->parent_ref = rd64(value) & REF_MASK;
        out->attributes = rd32(value + 0x38) & 0xFFFFu;
        out->name_truncated = !name_to_ascii(value + 0x42, value[0x40], out->name, sizeof out->name);
    }
}

/* $FILE_NAME can live in an extension record when the base record is full (heavily fragmented files). */
static void file_names_from_list(uint64_t ref, const uint8_t *list, psre_ntfs_entry_t *out, uint32_t *best) {
    uint32_t list_len = 0;
    if (!read_attribute_list(list, &list_len)) {
        return;
    }
    for (uint32_t pos = 0; pos + 0x1Au <= list_len;) {
        const uint8_t *e = alist_buf + pos;
        uint32_t e_len = rd16(e + 4);
        if (e_len < 0x1Au || e_len > list_len - pos) {
            return;
        }
        pos += e_len;
        uint64_t segment = rd64(e + 0x10) & REF_MASK;
        if (rd32(e) != AT_FILE_NAME || segment == ref || !read_record(segment, rec_seg) ||
            (rd64(rec_seg + 0x20) & REF_MASK) != ref) {
            continue;
        }
        for (const uint8_t *a = find_attr(rec_seg, AT_FILE_NAME, 0, true, 0); a;
             a = find_attr(rec_seg, AT_FILE_NAME, 0, true, a)) {
            consider_file_name(a, out, best);
        }
    }
}

bool psre_ntfs_stat(uint64_t ref, psre_ntfs_entry_t *out) {
    if (!mounted) {
        return fail("no NTFS volume mounted");
    }
    if (!out) {
        return fail("no output");
    }
    if (!read_record(ref, rec_base)) {
        return false;
    }
    uint16_t rflags = rd16(rec_base + 0x16);
    if (!(rflags & RECORD_IN_USE)) {
        return fail("MFT record is not in use (deleted file)");
    }
    if (rd64(rec_base + 0x20) & REF_MASK) {
        return fail("MFT record is an extension record, not a file");
    }
    mem_zero(out, sizeof *out);
    out->ref = ref;
    out->directory = (rflags & RECORD_DIRECTORY) != 0;
    uint32_t best = 0;
    for (const uint8_t *a = find_attr(rec_base, AT_FILE_NAME, 0, true, 0); a;
         a = find_attr(rec_base, AT_FILE_NAME, 0, true, a)) {
        consider_file_name(a, out, &best);
    }
    const uint8_t *si = find_attr(rec_base, AT_STANDARD_INFORMATION, 0, true, 0);
    const uint8_t *value;
    uint32_t len;
    if (si && resident_value(si, &value, &len) && len >= 0x24u) {
        out->attributes = rd32(value + 0x20) & 0xFFFFu;
    }
    const uint8_t *list = find_attr(rec_base, AT_ATTRIBUTE_LIST, 0, true, 0);
    if (best < 3u && list) {
        file_names_from_list(ref, list, out, &best); /* uses rec_seg only; rec_base stays intact */
        if (si && resident_value(si, &value, &len) && len >= 0x24u) {
            out->attributes = rd32(value + 0x20) & 0xFFFFu;
        }
    }
    if (out->directory) {
        out->attributes |= FILE_ATTR_DIRECTORY;
        return true;
    }
    if (open_stream(ref, AT_DATA, 0, &size_stream)) {
        out->size = size_stream.data_size;
    }
    last_error = "no error";
    return true;
}

static bool open_file(uint64_t ref) {
    if (file_cached && file_cached_ref == ref) {
        return true;
    }
    file_cached = false;
    cu_cached = false;
    if (!open_stream(ref, AT_DATA, 0, &file_stream)) {
        if (rd16(rec_base + 0x16) & RECORD_DIRECTORY) {
            return fail("is a directory");
        }
        return false;
    }
    if (rd16(rec_base + 0x16) & RECORD_DIRECTORY) {
        return fail("is a directory");
    }
    if (file_stream.flags & ATTR_FLAG_ENCRYPTED) {
        return fail("file is EFS-encrypted; it cannot be read without the owner's key");
    }
    const uint8_t *rp = find_attr(rec_base, AT_REPARSE_POINT, 0, true, 0);
    const uint8_t *value;
    uint32_t len;
    if (rp && resident_value(rp, &value, &len) && len >= 4u && rd32(value) == REPARSE_TAG_WOF) {
        return fail("file is Windows CompactOS (WOF) compressed; not supported");
    }
    if (!file_stream.resident && (file_stream.flags & ATTR_FLAG_COMPRESSED_MASK)) {
        if (!file_stream.compression_unit || file_stream.compression_unit > 8u || vol.cluster_size > 4096u) {
            return fail("unsupported NTFS compression layout");
        }
        uint64_t cu_bytes = (uint64_t)vol.cluster_size << file_stream.compression_unit;
        if (cu_bytes > CU_MAX_BYTES) {
            return fail("unsupported NTFS compression layout");
        }
    }
    file_cached = true;
    file_cached_ref = ref;
    return true;
}

static bool lznt1_decompress(const uint8_t *in, uint32_t in_len, uint8_t *out, uint32_t out_cap) {
    uint32_t ip = 0;
    for (uint32_t chunk = 0; chunk < out_cap && ip + 2u <= in_len; chunk += LZNT1_CHUNK) {
        uint16_t header = rd16(in + ip);
        if (header == 0) {
            break;
        }
        uint32_t clen = (header & 0x0FFFu) + 1u;
        ip += 2u;
        if (clen > in_len - ip) {
            return fail("corrupt compressed data (chunk overruns its unit)");
        }
        uint32_t chunk_end = chunk + LZNT1_CHUNK;
        if (chunk_end > out_cap) {
            chunk_end = out_cap;
        }
        if (!(header & 0x8000u)) {
            uint32_t n = clen < chunk_end - chunk ? clen : chunk_end - chunk;
            mem_copy(out + chunk, in + ip, n);
        } else {
            uint32_t cp = ip, cend = ip + clen, o = chunk;
            while (cp < cend && o < chunk_end) {
                uint8_t tag = in[cp++];
                for (uint32_t bit = 0; bit < 8u && cp < cend && o < chunk_end; ++bit) {
                    if (!(tag & (1u << bit))) {
                        out[o++] = in[cp++];
                        continue;
                    }
                    if (cp + 2u > cend) {
                        return fail("corrupt compressed data (truncated token)");
                    }
                    uint16_t token = rd16(in + cp);
                    cp += 2u;
                    uint32_t pos = o - chunk;
                    uint32_t shift = 0;
                    for (uint32_t i = pos - 1u; i >= 0x10u; i >>= 1) {
                        ++shift;
                    }
                    uint32_t back = (uint32_t)(token >> (12u - shift)) + 1u;
                    uint32_t length = (uint32_t)(token & (0x0FFFu >> shift)) + 3u;
                    if (pos == 0 || back > pos) {
                        return fail("corrupt compressed data (back-reference before chunk)");
                    }
                    for (uint32_t i = 0; i < length && o < chunk_end; ++i, ++o) {
                        out[o] = out[o - back];
                    }
                }
            }
        }
        ip += clen;
    }
    return true;
}

/* Loads compression unit "index" of the open file into cu_out. */
static bool load_compression_unit(uint64_t index) {
    if (cu_cached && cu_cached_index == index) {
        return true;
    }
    cu_cached = false;
    uint64_t clusters = 1ull << file_stream.compression_unit;
    uint64_t cu_bytes = clusters * vol.cluster_size;
    uint64_t first_vcn = index * clusters;
    uint64_t allocated = 0;
    for (uint64_t vcn = first_vcn; vcn < first_vcn + clusters;) {
        const run_t *r = find_run(&file_stream, vcn);
        if (!r) {
            break;
        }
        uint64_t take = r->vcn + r->length - vcn;
        if (take > first_vcn + clusters - vcn) {
            take = first_vcn + clusters - vcn;
        }
        if (r->lcn != SPARSE_LCN) {
            allocated += take;
        }
        vcn += take;
    }
    if (allocated == clusters) {
        if (!stream_read_raw(&file_stream, first_vcn * vol.cluster_size, cu_out, (uint32_t)cu_bytes)) {
            return false;
        }
    } else {
        mem_zero(cu_out, (size_t)cu_bytes);
        if (allocated) {
            uint32_t in_len = (uint32_t)(allocated * vol.cluster_size);
            if (!stream_read_raw(&file_stream, first_vcn * vol.cluster_size, cu_in, in_len) ||
                !lznt1_decompress(cu_in, in_len, cu_out, (uint32_t)cu_bytes)) {
                return false;
            }
        }
    }
    cu_cached = true;
    cu_cached_index = index;
    return true;
}

bool psre_ntfs_read_file(uint64_t ref, uint64_t offset, void *buffer, uint32_t length, uint32_t *got) {
    if (got) {
        *got = 0;
    }
    if (!mounted) {
        return fail("no NTFS volume mounted");
    }
    if (!buffer || !got) {
        return fail("no output buffer");
    }
    if (!open_file(ref)) {
        return false;
    }
    const stream_t *s = &file_stream;
    if (offset >= s->data_size) {
        return true;
    }
    if (length > s->data_size - offset) {
        length = (uint32_t)(s->data_size - offset);
    }
    uint8_t *dst = (uint8_t *)buffer;
    if (s->resident) {
        mem_copy(dst, s->resident_data + offset, length);
        *got = length;
        return true;
    }
    uint32_t done = 0;
    while (done < length) {
        uint64_t pos = offset + done;
        uint32_t want = length - done;
        if (pos >= s->init_size) {
            mem_zero(dst + done, want); /* beyond the initialized size reads as zeros */
            done += want;
            break;
        }
        if (want > s->init_size - pos) {
            want = (uint32_t)(s->init_size - pos);
        }
        if (s->flags & ATTR_FLAG_COMPRESSED_MASK) {
            uint64_t cu_bytes = (uint64_t)vol.cluster_size << s->compression_unit;
            uint64_t within = pos % cu_bytes;
            if (!load_compression_unit(pos / cu_bytes)) {
                return false;
            }
            if (want > cu_bytes - within) {
                want = (uint32_t)(cu_bytes - within);
            }
            mem_copy(dst + done, cu_out + within, want);
        } else if (!stream_read_raw(s, pos, dst + done, want)) {
            return false;
        }
        done += want;
    }
    *got = done;
    return true;
}
