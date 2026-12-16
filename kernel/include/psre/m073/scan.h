#ifndef PSRE_M073_SCAN_H
#define PSRE_M073_SCAN_H
/*
 * M073 - Offline malware scanner.
 *
 * Scans the host PC's drives (FAT32/NTFS, read-only) while Windows is not running:
 *   - whole-file MD5 / SHA-1 / SHA-256 signatures, PE section hashes and byte patterns (ClamAV formats,
 *     see sigdb.h; EICAR built in, more from boot modules or files loaded at run time),
 *   - heuristics on names, locations and content (heur.h),
 *   - autostart entries: registry Run/RunOnce keys (machine and every user), Winlogon Shell/Userinit,
 *     Image File Execution Options debuggers, scheduled tasks, Startup folders, hosts file.
 * Nothing on the scanned drive is ever changed: results are listed (GUI, terminal, serial console).
 *
 * The scan runs in small steps (psre_scan_step) from the M050 event loop, so the GUI stays responsive.
 */
#include <stdbool.h>
#include <stdint.h>
#include <psre/m073/heur.h>

#define PSRE_SCAN_PATH_MAX            400u
#define PSRE_SCAN_MAX_FINDINGS        1000u
#define PSRE_SCAN_DEFAULT_MAX_CONTENT (16u * 1024u * 1024u)

typedef enum {
    PSRE_SCAN_QUICK = 0,
    PSRE_SCAN_FULL,
    PSRE_SCAN_FOLDER
} psre_scan_mode_t;

typedef enum {
    PSRE_SCAN_IDLE = 0,
    PSRE_SCAN_LOADING, /* building the signature database */
    PSRE_SCAN_RUNNING,
    PSRE_SCAN_DONE,
    PSRE_SCAN_CANCELLED,
    PSRE_SCAN_FAILED
} psre_scan_state_t;

typedef enum {
    PSRE_FIND_SIGNATURE = 0,
    PSRE_FIND_HEURISTIC,
    PSRE_FIND_AUTOSTART
} psre_find_kind_t;

typedef struct {
    psre_severity_t severity;
    psre_find_kind_t kind;
    char name[64];                 /* signature or heuristic name */
    char path[PSRE_SCAN_PATH_MAX]; /* file path, or registry location for autostart entries */
    char detail[PSRE_HEUR_DETAIL_MAX];
    uint64_t size;
    bool has_sha256;
    uint8_t sha256[32];
} psre_scan_finding_t;

typedef struct {
    psre_scan_state_t state;
    psre_scan_mode_t mode;
    bool all_drives;
    uint64_t files, folders, bytes;
    uint64_t skipped_large;     /* only checked by name/hash: larger than the content limit */
    uint64_t unreadable;        /* encrypted, compressed or damaged files */
    uint64_t errors;            /* folders that could not be listed */
    uint32_t findings, dropped; /* dropped: findings beyond PSRE_SCAN_MAX_FINDINGS */
    uint32_t by_severity[5];
    uint32_t drives_total, drives_done;
    char drive; /* letter being scanned */
    uint64_t start_ticks, end_ticks;
    uint64_t max_content; /* bytes of a file read for pattern and heuristic checks */
    char current[PSRE_SCAN_PATH_MAX];
    char message[160];
} psre_scan_status_t;

/* Registers signature files passed as boot modules (limine.conf module_path) and prepares the scanner. */
void psre_scan_initialize(void);
/* Starts a scan. folder is used by PSRE_SCAN_FOLDER ("C:\Users\bob" or "/Users/bob" on the mounted drive).
   all_drives: every internal drive with a letter (the mounted drive is restored afterwards). */
bool psre_scan_start(psre_scan_mode_t mode, const char *folder, bool all_drives);
void psre_scan_cancel(void);
/* Does up to budget_ticks (10 ms each) of work. Returns true while the scan is still busy. */
bool psre_scan_step(uint32_t budget_ticks);
bool psre_scan_busy(void);
const psre_scan_status_t *psre_scan_get_status(void);
uint32_t psre_scan_finding_count(void);
const psre_scan_finding_t *psre_scan_get_finding(uint32_t index);

/* Loads a signature file, or every signature file in a folder, from the mounted drive. */
bool psre_scan_load_signatures(const char *path);
void psre_scan_set_max_content(uint64_t bytes);

/* Serial/terminal output. */
void psre_scan_report_status(void);
void psre_scan_report_findings(psre_severity_t minimum);
void psre_scan_report_database(void);
/* Handles "scan ..." commands (see the help text); returns false for an unknown sub-command. */
bool psre_scan_command(const char *args);
#endif
