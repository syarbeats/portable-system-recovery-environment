#ifndef PSRE_M076_COPY_H
#define PSRE_M076_COPY_H
/*
 * M076 - Copy and paste for the File Explorer (and the terminal).
 *
 * Copy puts paths of the mounted drive on the clipboard. Paste writes them into a folder of a USB stick
 * formatted FAT32 (the only kind of drive PSRE writes to; the PC's own disks stay read-only). Folders are
 * copied with everything in them. The paste runs in the background: it mounts the source drive for
 * reading, writes through the FAT32 writer (M075) to the stick, then mounts the stick again so the
 * Explorer shows the result. Existing files are never replaced: a name that exists gets " (2)"; a pasted
 * folder is merged into a folder of the same name (pasting on the same stick makes a new " (2)" folder).
 * New folder and Delete work on the stick only.
 */
#include <stdbool.h>
#include <stdint.h>
#include <psre/m006/fs.h>

#define PSRE_CLIP_MAX_ITEMS 64u
#define PSRE_COPY_PATH_MAX  256u

typedef enum {
    PSRE_COPY_IDLE = 0,
    PSRE_COPY_COUNTING, /* adding up what will be copied */
    PSRE_COPY_COPYING,
    PSRE_COPY_DONE,
    PSRE_COPY_CANCELLED,
    PSRE_COPY_FAILED
} psre_copy_state_t;

typedef struct {
    psre_copy_state_t state;
    uint64_t total_bytes, done_bytes;
    uint32_t total_files, done_files, folders;
    uint32_t skipped; /* unreadable or larger than 4 GiB */
    uint32_t renamed; /* got " (2)" because the name existed */
    uint64_t start_ticks, end_ticks;
    uint32_t changes; /* bumped whenever the stick's contents changed (Explorer refreshes) */
    char current[PSRE_COPY_PATH_MAX];
    char message[160];
} psre_copy_status_t;

/* ---- clipboard ----------------------------------------------------------- */
/* Copies: remembers paths ("/Users/bob/file.txt") of the mounted drive. */
bool psre_clip_set(const char *const *paths, uint32_t count);
void psre_clip_clear(void);
uint32_t psre_clip_count(void);
const char *psre_clip_path(uint32_t index);
char psre_clip_source_letter(void); /* drive letter the clipboard came from, 0 if unknown */

/* ---- target drive -------------------------------------------------------- */
/* True if the mounted drive can be written: a USB stick, FAT32, not write-protected. */
bool psre_copy_target_ok(char reason[96]);
/* Starts pasting the clipboard into dest_dir of the mounted (USB FAT32) drive. */
bool psre_copy_paste(const char *dest_dir);
/* New folder in dir; created receives the name used. */
bool psre_copy_mkdir(const char *dir, const char *name, char created[128]);
/* Deletes files or folders (with everything in them) on the mounted USB FAT32 drive. */
bool psre_copy_delete(const char *const *paths, uint32_t count, uint32_t *deleted);

/* Saving one new file onto the open USB stick (FAT32) piece by piece, e.g. a download (M078). The name
   gets " (2)" if it exists. end(true) keeps it, end(false) removes what was written. */
bool psre_copy_save_begin(const char *path, char saved_as[PSRE_COPY_PATH_MAX]);
bool psre_copy_save_write(const void *data, uint32_t length);
bool psre_copy_save_end(bool keep);

bool psre_copy_step(uint32_t budget_ticks);
bool psre_copy_busy(void);
void psre_copy_cancel(void);
const psre_copy_status_t *psre_copy_get_status(void);

/* Terminal: "copy PATH...", "paste [DIR]", "mkdir PATH", "del PATH", "clip". False for other commands. */
bool psre_copy_command(const char *cmd, const char *args);
#endif
