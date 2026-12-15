/*
 * M073 scan engine, end to end on the host: a sample "infected Windows" drive (make_samples.py) is served by
 * fakefs.c through the same file system calls the kernel uses, and every scan mode is checked against the
 * findings the sample generator expects.
 * usage: test_scan DRIVE_DIR SIGNATURE_DIR EXPECTED_FILE
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <psre/m073/scan.h>
#include <psre/m073/sigdb.h>

void fakefs_set_root(const char *dir);
void fakefs_unmount(void);
void fakefs_bump_generation(void);
extern int fakefs_fail_reads;

static uint64_t ticks;
static char serial_log[1 << 20];
static size_t serial_len;
static unsigned schedules;

uint64_t psre_pit_ticks(void) {
    return ticks += 1u; /* every call is one 10 ms tick: steps stay short */
}

void serial_write_char(char c) {
    if (serial_len + 1u < sizeof(serial_log)) {
        serial_log[serial_len++] = c;
        serial_log[serial_len] = 0;
    }
}

void serial_write(const char *s) {
    while (*s) {
        serial_write_char(*s++);
    }
}

void *psre_m073_alloc(uint64_t bytes) {
    return malloc(bytes);
}

void psre_m073_free(void *block, uint64_t bytes) {
    (void)bytes;
    free(block);
}

void psre_scan_schedule(void) {
    ++schedules;
}

/* ---- expected findings ---------------------------------------------------- */

#define MAX_LINES 64

typedef struct {
    char line[MAX_LINES][600];
    int n;
} list_t;

static list_t expected;

static void load_expected(const char *path) {
    FILE *f = fopen(path, "r");
    assert(f);
    while (expected.n < MAX_LINES && fgets(expected.line[expected.n], 600, f)) {
        expected.line[expected.n][strcspn(expected.line[expected.n], "\n")] = 0;
        ++expected.n;
    }
    fclose(f);
}

static int cmp(const void *a, const void *b) {
    return strcmp((const char *)a, (const char *)b);
}

/* expected findings, without the lines whose text contains any of the excluded words */
static void expected_without(list_t *out, const char *const *exclude) {
    out->n = 0;
    for (int i = 0; i < expected.n; ++i) {
        bool skip = false;
        for (int k = 0; exclude && exclude[k]; ++k) {
            skip = skip || strstr(expected.line[i], exclude[k]);
        }
        if (!skip) {
            strcpy(out->line[out->n++], expected.line[i]);
        }
    }
    qsort(out->line, (size_t)out->n, sizeof(out->line[0]), cmp);
}

static void actual(list_t *out) {
    out->n = 0;
    for (uint32_t i = 0; i < psre_scan_finding_count() && out->n < MAX_LINES; ++i) {
        const psre_scan_finding_t *f = psre_scan_get_finding(i);
        snprintf(out->line[out->n++], 600, "%s\t%s\t%s", psre_severity_name(f->severity), f->name, f->path);
    }
    qsort(out->line, (size_t)out->n, sizeof(out->line[0]), cmp);
}

static void check_equal(const list_t *want, const char *what) {
    list_t got;
    actual(&got);
    bool same = got.n == want->n;
    for (int i = 0; same && i < got.n; ++i) {
        same = strcmp(got.line[i], want->line[i]) == 0;
    }
    if (!same) {
        fprintf(stderr, "%s: findings differ\n--- expected (%d)\n", what, want->n);
        for (int i = 0; i < want->n; ++i) {
            fprintf(stderr, "  %s\n", want->line[i]);
        }
        fprintf(stderr, "--- got (%d)\n", got.n);
        for (int i = 0; i < got.n; ++i) {
            fprintf(stderr, "  %s\n", got.line[i]);
        }
        abort();
    }
}

static void run_to_end(void) {
    int guard = 0;
    while (psre_scan_step(3) && ++guard < 1000000) {
    }
    assert(!psre_scan_busy());
}

/* ---- tests ---------------------------------------------------------------- */

int main(int argc, char **argv) {
    assert(argc == 4);
    const char *drive = argv[1], *sigs = argv[2];
    load_expected(argv[3]);
    assert(expected.n >= 20);
    char cmd[4096];
    snprintf(cmd, sizeof(cmd), "mkdir -p '%s/PSRE-Signatures' && cp '%s'/* '%s/PSRE-Signatures/'", drive,
             sigs, drive);
    assert(system(cmd) == 0);
    fakefs_set_root(drive);
    psre_sigdb_reset();
    list_t want;

    /* before any scan */
    assert(psre_scan_get_status()->state == PSRE_SCAN_IDLE && !psre_scan_busy());
    assert(psre_scan_get_status()->max_content == PSRE_SCAN_DEFAULT_MAX_CONTENT);

    /* 1. full scan with only the built-in signatures: everything except the test signatures */
    static const char *const no_test_sigs[] = {"PSRE.Test.", 0};
    assert(psre_scan_start(PSRE_SCAN_FULL, 0, false));
    assert(schedules == 1u && psre_scan_busy());
    assert(!psre_scan_start(PSRE_SCAN_QUICK, 0, false)); /* one scan at a time */
    run_to_end();
    const psre_scan_status_t *st = psre_scan_get_status();
    assert(st->state == PSRE_SCAN_DONE && st->drive == 'C' && st->drives_done == 1u);
    assert(st->files == 26u && st->folders == 30u && st->errors == 0u && st->unreadable == 0u);
    assert(st->skipped_large == 1u); /* big.bin: 20 MiB > 16 MiB */
    expected_without(&want, no_test_sigs);
    /* without its test signature, the dropper in Temp is only a "program in a temporary folder" */
    strcpy(want.line[want.n++],
           "Low\tPSRE.Heur.ExecutableInTemp\tC:\\Users\\bob\\AppData\\Local\\Temp\\dropper.exe");
    qsort(want.line, (size_t)want.n, sizeof(want.line[0]), cmp);
    check_equal(&want, "full scan, built-in signatures");
    assert(strstr(serial_log, "[SCAN] High  Eicar-Test-Signature  C:\\Users\\bob\\Downloads\\eicar.com"));
    const psre_scan_finding_t *f = 0;
    for (uint32_t i = 0; i < psre_scan_finding_count(); ++i) {
        if (strcmp(psre_scan_get_finding(i)->name, "Eicar-Test-Signature") == 0) {
            f = psre_scan_get_finding(i);
        }
    }
    assert(f && f->kind == PSRE_FIND_SIGNATURE && f->size == 68u && f->has_sha256 && f->sha256[0] == 0x27 &&
           f->sha256[31] == 0x0f);

    /* 2. load the test signatures from the drive (a folder: every signature file in it) */
    serial_len = 0;
    assert(psre_scan_command("load C:\\PSRE-Signatures"));
    assert(strstr(serial_log, "Loaded \\PSRE-Signatures\\psre-test.ndb"));
    const psre_sigdb_stats_t *db = psre_sigdb_get_stats();
    assert(db->built && db->patterns == 2u && db->allow_hashes == 1u && db->unsupported == 1u);
    assert(!psre_scan_load_signatures("/nope"));
    assert(!psre_scan_load_signatures("/autorun.inf")); /* not a signature file type */

    /* 3. full scan with them: exactly the expected list (allowed.exe is on the allow list) */
    assert(psre_scan_start(PSRE_SCAN_FULL, 0, false));
    run_to_end();
    expected_without(&want, 0);
    check_equal(&want, "full scan, test signatures");
    for (uint32_t i = 0; i < psre_scan_finding_count(); ++i) {
        assert(!strstr(psre_scan_get_finding(i)->path, "allowed.exe"));
    }

    /* 4. quick scan: the same minus Program Files (not a quick-scan location) */
    static const char *const not_quick[] = {"Program Files", 0};
    assert(psre_scan_start(PSRE_SCAN_QUICK, 0, false));
    run_to_end();
    expected_without(&want, not_quick);
    check_equal(&want, "quick scan");
    assert(psre_scan_get_status()->files < 26u); /* it did not read everything */

    /* 5. folder scans */
    assert(psre_scan_start(PSRE_SCAN_FOLDER, "C:\\Users\\bob\\Downloads", false));
    run_to_end();
    assert(psre_scan_finding_count() == 5u && psre_scan_get_status()->folders == 1u);
    assert(
        psre_scan_start(PSRE_SCAN_FOLDER, "/users/BOB/appdata/local/temp/dropper.exe", false)); /* one file */
    run_to_end();
    assert(psre_scan_finding_count() == 1u &&
           strcmp(psre_scan_get_finding(0)->name, "PSRE.Test.Dropper") == 0);
    assert(psre_scan_start(PSRE_SCAN_FOLDER, "\\No\\Such\\Folder", false));
    run_to_end();
    assert(psre_scan_get_status()->state == PSRE_SCAN_DONE && psre_scan_get_status()->errors == 1u &&
           strstr(psre_scan_get_status()->message, "Folder not found"));
    assert(!psre_scan_start(PSRE_SCAN_FOLDER, "D:\\Users", false)); /* no drive D: */
    assert(strstr(psre_scan_get_status()->message, "No drive with that letter"));

    /* 6. all drives (the fake PC has one: C:) */
    assert(psre_scan_start(PSRE_SCAN_QUICK, 0, true));
    run_to_end();
    assert(psre_scan_get_status()->drives_total == 1u && psre_scan_get_status()->drives_done == 1u);
    expected_without(&want, not_quick);
    check_equal(&want, "quick scan, all drives");

    /* 7. a small content limit: big files are still matched by exact-size hashes */
    psre_scan_set_max_content(1);
    assert(psre_scan_get_status()->max_content == 1024u * 1024u); /* clamped to 1 MiB */
    assert(psre_scan_start(PSRE_SCAN_FOLDER, "C:\\Users\\bob\\AppData\\Local\\Temp", false));
    run_to_end();
    assert(psre_scan_finding_count() == 2u && psre_scan_get_status()->skipped_large == 1u);
    psre_scan_set_max_content(PSRE_SCAN_DEFAULT_MAX_CONTENT);

    /* 8. cancel, and a drive change while scanning */
    assert(psre_scan_start(PSRE_SCAN_FULL, 0, false));
    assert(psre_scan_step(1));
    psre_scan_cancel();
    assert(!psre_scan_busy() && psre_scan_get_status()->state == PSRE_SCAN_CANCELLED);
    assert(psre_scan_start(PSRE_SCAN_FULL, 0, false));
    for (int i = 0; i < 20; ++i) {
        (void)psre_scan_step(1);
    }
    fakefs_bump_generation(); /* someone mounted another volume */
    run_to_end();
    assert(psre_scan_get_status()->state == PSRE_SCAN_CANCELLED &&
           strstr(psre_scan_get_status()->message, "drive was changed"));

    /* 9. unreadable files: counted, name checks still reported */
    fakefs_fail_reads = 1;
    assert(psre_scan_start(PSRE_SCAN_FOLDER, "C:\\Users\\bob\\Downloads", false));
    run_to_end();
    st = psre_scan_get_status();
    assert(st->unreadable >= 5u && st->state == PSRE_SCAN_DONE);
    bool double_ext = false;
    for (uint32_t i = 0; i < psre_scan_finding_count(); ++i) {
        double_ext = double_ext || strcmp(psre_scan_get_finding(i)->name, "PSRE.Heur.DoubleExtension") == 0;
    }
    assert(double_ext);
    fakefs_fail_reads = 0;

    /* 10. commands */
    serial_len = 0;
    assert(psre_scan_command("help") && strstr(serial_log, "scan quick [all]"));
    assert(psre_scan_command("") && psre_scan_command("status") && strstr(serial_log, "Scan finished"));
    assert(psre_scan_command("results all") && psre_scan_command("results high") && psre_scan_command("db"));
    assert(strstr(serial_log, "psre-test.hsb (loaded): 1 signatures"));
    serial_len = 0;
    assert(psre_scan_command("maxsize 0") && strstr(serial_log, "usage"));
    assert(psre_scan_command("maxsize 64") && psre_scan_get_status()->max_content == 64u * 1024u * 1024u);
    assert(psre_scan_command("stop") && strstr(serial_log, "No scan is running"));
    assert(psre_scan_command("folder") && strstr(serial_log, "usage: scan folder"));
    assert(!psre_scan_command("bogus"));
    serial_len = 0;
    assert(psre_scan_command("quick") && strstr(serial_log, "Scan started"));
    serial_len = 0;
    assert(psre_scan_command("full") && strstr(serial_log, "already running"));
    run_to_end();

    /* 11. nothing mounted */
    fakefs_set_root("");
    fakefs_unmount();
    assert(!psre_scan_start(PSRE_SCAN_QUICK, 0, false));
    assert(psre_scan_get_status()->state == PSRE_SCAN_FAILED &&
           strstr(psre_scan_get_status()->message, "No drive is mounted"));
    assert(!psre_scan_load_signatures("/x.hdb"));

    puts("M073 scan engine tests passed");
    return 0;
}
