/*
 * M073 - Kernel glue of the malware scanner: memory from the physical page allocator, signature files from
 * boot modules, and the M050 task that runs the scan in the background.
 */
#include <psre/m073/scan.h>
#include <psre/m073/sigdb.h>
#include <psre/limine.h>
#include <psre/memory_map.h>
#include <psre/pmm.h>
#include <psre/m050/event_loop.h>
#include <psre/serial.h>

void *psre_m073_alloc(uint64_t bytes) {
    if (!bytes) {
        return 0;
    }
    uint64_t pages = (bytes + PSRE_PAGE_SIZE - 1u) / PSRE_PAGE_SIZE;
    uint64_t phys = pmm_alloc_contiguous_pages(pages, ~0ull);
    if (!phys) {
        return 0;
    }
    return (void *)(uintptr_t)(memory_map_hhdm_offset() + phys);
}

void psre_m073_free(void *block, uint64_t bytes) {
    if (!block || !bytes) {
        return;
    }
    uint64_t pages = (bytes + PSRE_PAGE_SIZE - 1u) / PSRE_PAGE_SIZE;
    (void)pmm_free_contiguous_pages((uint64_t)(uintptr_t)block - memory_map_hhdm_offset(), pages);
}

static bool task_registered;

static void scan_task(void *context) {
    (void)context;
    if (psre_scan_busy()) {
        (void)psre_scan_step(3u); /* about 30 ms of work, then the GUI and input get their turn */
    }
}

void psre_scan_schedule(void) {
    if (task_registered) {
        return;
    }
    psre_m050_task_id_t id;
    task_registered = psre_m050_register(scan_task, 0, 1u, &id);
    if (!task_registered) {
        serial_write("[M073] No event-loop slot: the scan runs only while 'scan status' is polled.\n");
    }
}

static const char *base_name(const char *path) {
    const char *b = path;
    for (const char *p = path; p && *p; ++p) {
        if (*p == '/' || *p == '\\') {
            b = p + 1;
        }
    }
    return b;
}

void psre_scan_initialize(void) {
    psre_sigdb_reset();
    const struct limine_module_response *r = psre_module_request.response;
    uint64_t count = r ? r->module_count : 0u;
    uint32_t used = 0;
    for (uint64_t i = 0; i < count; ++i) {
        const struct limine_file *f = r->modules[i];
        if (!f || !f->address || !f->path) {
            continue;
        }
        const char *name = base_name(f->path);
        if (psre_sigdb_add_source(name, (const char *)f->address, f->size, true)) {
            ++used;
        }
    }
    serial_write("[M073] Malware scanner ready: ");
    char b[12];
    uint32_t n = 0, v = used;
    do {
        b[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v && n < sizeof(b));
    while (n) {
        serial_write_char(b[--n]);
    }
    serial_write(" signature file(s) from boot modules (database is built on the first scan).\n");
}
