#ifndef PSRE_M073_HEUR_H
#define PSRE_M073_HEUR_H
/*
 * M073 - Heuristic checks of the malware scanner. They look at where a file is, what it is called and what
 * it really contains, and at autostart entries (registry Run keys, Winlogon, scheduled tasks, hosts file).
 * A heuristic hit means "worth a look", not "infected": severity says how unusual it is.
 */
#include <stdbool.h>
#include <stdint.h>
#include <psre/m073/pe.h>

typedef enum {
    PSRE_SEV_NONE = 0,
    PSRE_SEV_INFO,   /* listed for review (e.g. every autostart entry) */
    PSRE_SEV_LOW,    /* unusual, often legitimate */
    PSRE_SEV_MEDIUM, /* typical of malware, sometimes legitimate */
    PSRE_SEV_HIGH    /* almost never legitimate, or a known-malware signature */
} psre_severity_t;

#define PSRE_HEUR_NAME_MAX   48u
#define PSRE_HEUR_DETAIL_MAX 160u

typedef struct {
    psre_severity_t severity;
    char name[PSRE_HEUR_NAME_MAX];     /* e.g. "PSRE.Heur.DoubleExtension" */
    char detail[PSRE_HEUR_DETAIL_MAX]; /* one line for the user */
} psre_heur_hit_t;

/* Checks a file by path and name only. path is the full display path ("C:\Users\..."); returns true on a hit.
 */
bool psre_heur_check_name(const char *path, uint64_t size, psre_heur_hit_t *hit);
/* Checks a file's content (head = the first bytes read, may be the whole file; pe may be 0). */
bool psre_heur_check_content(const char *path, const uint8_t *head, uint64_t head_len, uint64_t size,
                             const psre_pe_info_t *pe, psre_heur_hit_t *hit);
/* Rates a command line from an autostart location. Returns the severity and a short reason. */
psre_severity_t psre_heur_check_command(const char *command, char reason[PSRE_HEUR_DETAIL_MAX]);

/* True for paths in the folders a quick scan reads file content in (scheduled tasks, hosts file). */
bool psre_heur_is_task_file(const char *path);
bool psre_heur_is_hosts_file(const char *path);
/* Scheduled task XML (UTF-16LE or UTF-8): rates the <Command> + <Arguments> it runs. */
bool psre_heur_check_task(const char *path, const uint8_t *data, uint64_t length, psre_heur_hit_t *hit);
/* hosts file: reports entries that redirect well-known security, update, bank or search sites. */
bool psre_heur_check_hosts(const uint8_t *data, uint64_t length, psre_heur_hit_t *hit);

/* Helpers shared with the scanner. */
bool psre_heur_executable_ext(const char *name); /* .exe .scr .com .pif .bat .cmd .vbs .js .ps1 .hta ... */
const char *psre_severity_name(psre_severity_t s);
#endif
