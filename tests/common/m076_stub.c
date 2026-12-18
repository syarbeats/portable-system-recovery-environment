/* M076 copy & paste stub for GUI tests that do not exercise it: an empty clipboard, nothing writable. */
#include <psre/m076/copy.h>
#include <stddef.h>

static psre_copy_status_t status;

bool psre_clip_set(const char *const *paths, uint32_t count) {
    (void)paths;
    (void)count;
    return false;
}

void psre_clip_clear(void) {
}

uint32_t psre_clip_count(void) {
    return 0;
}

const char *psre_clip_path(uint32_t index) {
    (void)index;
    return NULL;
}

char psre_clip_source_letter(void) {
    return 0;
}

bool psre_copy_target_ok(char reason[96]) {
    const char *s = "not available in this test";
    unsigned i = 0;
    for (; s[i] && i < 95u; ++i) {
        reason[i] = s[i];
    }
    reason[i] = 0;
    return false;
}

bool psre_copy_paste(const char *dest_dir) {
    (void)dest_dir;
    return false;
}

bool psre_copy_mkdir(const char *dir, const char *name, char created[128]) {
    (void)dir;
    (void)name;
    created[0] = 0;
    return false;
}

bool psre_copy_delete(const char *const *paths, uint32_t count, uint32_t *deleted) {
    (void)paths;
    (void)count;
    *deleted = 0;
    return false;
}

bool psre_copy_step(uint32_t budget_ticks) {
    (void)budget_ticks;
    return false;
}

bool psre_copy_busy(void) {
    return false;
}

void psre_copy_cancel(void) {
}

const psre_copy_status_t *psre_copy_get_status(void) {
    return &status;
}

bool psre_copy_command(const char *cmd, const char *args) {
    (void)cmd;
    (void)args;
    return false;
}
