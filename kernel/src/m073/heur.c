/* M073 - Heuristic checks (see psre/m073/heur.h). */
#include <psre/m073/heur.h>

#define PATH_MAX_LOWER 512u

/* ---- string helpers ------------------------------------------------------- */

static uint32_t slen(const char *s) {
    uint32_t n = 0;
    while (s && s[n]) {
        ++n;
    }
    return n;
}

static char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static void to_lower(const char *s, char *out, uint32_t cap) {
    uint32_t i = 0;
    for (; s && s[i] && i + 1u < cap; ++i) {
        out[i] = lower(s[i]);
    }
    out[i] = 0;
}

static bool contains(const char *hay, const char *needle) {
    uint32_t n = slen(needle);
    if (!n) {
        return true;
    }
    for (uint32_t i = 0; hay[i]; ++i) {
        uint32_t k = 0;
        while (k < n && hay[i + k] && hay[i + k] == needle[k]) {
            ++k;
        }
        if (k == n) {
            return true;
        }
    }
    return false;
}

static bool starts_with(const char *s, const char *prefix) {
    while (*prefix) {
        if (*s++ != *prefix++) {
            return false;
        }
    }
    return true;
}

static bool equal(const char *a, const char *b) {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

static void copy(char *out, uint32_t cap, const char *s) {
    uint32_t i = 0;
    for (; s && s[i] && i + 1u < cap; ++i) {
        out[i] = s[i];
    }
    out[i] = 0;
}

static void append(char *out, uint32_t cap, const char *s) {
    uint32_t n = slen(out);
    for (uint32_t i = 0; s && s[i] && n + 1u < cap; ++i) {
        out[n++] = s[i];
    }
    out[n] = 0;
}

static bool in_list(const char *word, const char *const *list) {
    for (uint32_t i = 0; list[i]; ++i) {
        if (equal(word, list[i])) {
            return true;
        }
    }
    return false;
}

/* File name part of a lower-case path. */
static const char *base_name(const char *path) {
    const char *b = path;
    for (const char *p = path; *p; ++p) {
        if (*p == '\\' || *p == '/') {
            b = p + 1;
        }
    }
    return b;
}

/* Extension (without the dot) of a name, or "" */
static const char *extension(const char *name) {
    const char *dot = 0;
    for (const char *p = name; *p; ++p) {
        if (*p == '.') {
            dot = p;
        }
    }
    return dot ? dot + 1 : "";
}

static void set_hit(psre_heur_hit_t *hit, psre_severity_t sev, const char *name, const char *detail) {
    hit->severity = sev;
    copy(hit->name, sizeof(hit->name), name);
    copy(hit->detail, sizeof(hit->detail), detail);
}

static const char *const exec_ext[] = {"exe", "scr", "com", "pif", "bat", "cmd", "vbs", "vbe", "js",  "jse",
                                       "wsf", "wsh", "ps1", "hta", "msi", "cpl", "jar", "lnk", "dll", 0};
static const char *const script_or_program[] = {"exe", "scr", "com", "pif", "bat", "cmd", "vbs", "vbe", "js",
                                                "jse", "wsf", "wsh", "ps1", "hta", "cpl", "jar", 0};
static const char *const doc_ext[] = {"pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx", "txt",  "rtf",
                                      "odt", "jpg", "jpeg", "png", "gif",  "bmp", "mp3",  "mp4",  "avi",
                                      "mov", "wav", "zip",  "rar", "7z",   "csv", "htm",  "html", 0};

bool psre_heur_executable_ext(const char *name) {
    char low[96];
    to_lower(name, low, sizeof(low));
    return in_list(extension(low), exec_ext);
}

const char *psre_severity_name(psre_severity_t s) {
    switch (s) {
        case PSRE_SEV_INFO:
            return "Info";
        case PSRE_SEV_LOW:
            return "Low";
        case PSRE_SEV_MEDIUM:
            return "Medium";
        case PSRE_SEV_HIGH:
            return "High";
        default:
            return "-";
    }
}

/* ---- name and location ---------------------------------------------------- */

/* True if path (lower case) is a file directly inside folder (no deeper '\'). */
static bool directly_in(const char *path, const char *folder) {
    uint32_t n = slen(folder);
    for (uint32_t i = 0; path[i]; ++i) {
        uint32_t k = 0;
        while (k < n && path[i + k] == folder[k]) {
            ++k;
        }
        if (k == n) {
            const char *rest = path + i + n;
            for (; *rest; ++rest) {
                if (*rest == '\\') {
                    return false;
                }
            }
            return true;
        }
    }
    return false;
}

bool psre_heur_check_name(const char *path, uint64_t size, psre_heur_hit_t *hit) {
    (void)size;
    char p[PATH_MAX_LOWER];
    to_lower(path, p, sizeof(p));
    const char *name = base_name(p);
    const char *ext = extension(name);
    char detail[PSRE_HEUR_DETAIL_MAX];

    /* "invoice.pdf.exe" and "photo.jpg      .scr" */
    if (in_list(ext, script_or_program)) {
        uint32_t len = slen(name), elen = slen(ext);
        uint32_t spaces = 0;
        for (int32_t i = (int32_t)(len - elen) - 2; i >= 0 && name[i] == ' '; --i) {
            ++spaces;
        }
        if (spaces >= 4u) {
            copy(detail, sizeof(detail), "Many spaces hide the real extension .");
            append(detail, sizeof(detail), ext);
            set_hit(hit, PSRE_SEV_HIGH, "PSRE.Heur.HiddenExtension", detail);
            return true;
        }
        if (len > elen + 1u) {
            char before[96];
            uint32_t end = len - elen - 1u, start = end;
            while (start > 0 && name[start - 1u] != '.') {
                --start;
            }
            if (start > 0 && end - start < sizeof(before)) {
                for (uint32_t i = start; i < end; ++i) {
                    before[i - start] = name[i];
                }
                before[end - start] = 0;
                if (in_list(before, doc_ext)) {
                    copy(detail, sizeof(detail), "Double extension: looks like a .");
                    append(detail, sizeof(detail), before);
                    append(detail, sizeof(detail), " file but is a .");
                    append(detail, sizeof(detail), ext);
                    set_hit(hit, PSRE_SEV_HIGH, "PSRE.Heur.DoubleExtension", detail);
                    return true;
                }
            }
        }
    }
    if (contains(p, "\\start menu\\programs\\startup\\")) {
        if (equal(name, "desktop.ini")) {
            return false;
        }
        if (in_list(ext, script_or_program)) {
            set_hit(hit, PSRE_SEV_MEDIUM, "PSRE.Heur.StartupProgram",
                    "Program or script in a Startup folder: runs at every sign-in");
        } else {
            set_hit(hit, PSRE_SEV_INFO, "PSRE.Autostart.StartupFolder",
                    "Item in a Startup folder: runs at every sign-in");
        }
        return true;
    }
    if (in_list(ext, script_or_program)) {
        if (contains(p, "\\users\\public\\")) {
            set_hit(hit, PSRE_SEV_MEDIUM, "PSRE.Heur.ExecutableInPublic",
                    "Program or script in the shared Public user folder");
            return true;
        }
        if (directly_in(p, "\\appdata\\roaming\\") || directly_in(p, "\\appdata\\local\\") ||
            (p[1] == ':' && directly_in(p + 2, "\\programdata\\"))) {
            set_hit(hit, PSRE_SEV_MEDIUM, "PSRE.Heur.ExecutableInAppDataRoot",
                    "Program or script stored loose in AppData/ProgramData (installers use subfolders)");
            return true;
        }
        if (contains(p, "\\appdata\\local\\temp\\") || contains(p, "\\windows\\temp\\")) {
            set_hit(hit, PSRE_SEV_LOW, "PSRE.Heur.ExecutableInTemp",
                    "Program or script in a temporary folder");
            return true;
        }
        if (contains(p, "\\$recycle.bin\\")) {
            set_hit(hit, PSRE_SEV_LOW, "PSRE.Heur.ExecutableInRecycleBin",
                    "Program or script in the Recycle Bin");
            return true;
        }
    }
    return false;
}

/* ---- content -------------------------------------------------------------- */

static bool find_ci(const uint8_t *d, uint64_t n, const char *needle) {
    uint32_t m = slen(needle);
    for (uint64_t i = 0; i + m <= n; ++i) {
        uint32_t k = 0;
        while (k < m && lower((char)d[i + k]) == needle[k]) {
            ++k;
        }
        if (k == m) {
            return true;
        }
    }
    return false;
}

bool psre_heur_check_content(const char *path, const uint8_t *head, uint64_t head_len, uint64_t size,
                             const psre_pe_info_t *pe, psre_heur_hit_t *hit) {
    (void)size;
    char p[PATH_MAX_LOWER];
    to_lower(path, p, sizeof(p));
    const char *name = base_name(p);
    const char *ext = extension(name);
    char detail[PSRE_HEUR_DETAIL_MAX];
    if (pe && pe->is_pe && in_list(ext, doc_ext)) {
        copy(detail, sizeof(detail), "Windows program disguised as a .");
        append(detail, sizeof(detail), ext);
        append(detail, sizeof(detail), " file");
        set_hit(hit, PSRE_SEV_HIGH, "PSRE.Heur.DisguisedExecutable", detail);
        return true;
    }
    if (equal(name, "autorun.inf") && p[1] == ':' && p[2] == '\\' && !contains(p + 3, "\\")) {
        if (find_ci(head, head_len, "open=") || find_ci(head, head_len, "shellexecute=") ||
            find_ci(head, head_len, "shell\\")) {
            set_hit(hit, PSRE_SEV_MEDIUM, "PSRE.Heur.AutorunInf",
                    "autorun.inf in the drive root starts a program (USB worm technique)");
            return true;
        }
    }
    if (pe && pe->is_pe) {
        bool ep_outside = !pe->entry_in_section && pe->entry_rva && !pe->sections_truncated && !pe->dll;
        bool odd_count = pe->section_count == 0 || pe->section_count > 96u;
        if (ep_outside || odd_count || pe->wx_section || pe->upx) {
            copy(detail, sizeof(detail), "Unusual program structure:");
            if (ep_outside) {
                append(detail, sizeof(detail), " entry point outside all sections;");
            }
            if (odd_count) {
                append(detail, sizeof(detail), " abnormal section count;");
            }
            if (pe->wx_section) {
                append(detail, sizeof(detail), " writable+executable section;");
            }
            if (pe->upx) {
                append(detail, sizeof(detail), " UPX-packed;");
            }
            set_hit(hit, (ep_outside || odd_count) ? PSRE_SEV_MEDIUM : PSRE_SEV_LOW, "PSRE.Heur.SuspiciousPE",
                    detail);
            return true;
        }
    }
    return false;
}

/* ---- commands (Run keys, scheduled tasks) -------------------------------- */

psre_severity_t psre_heur_check_command(const char *command, char reason[PSRE_HEUR_DETAIL_MAX]) {
    char c[PATH_MAX_LOWER];
    to_lower(command, c, sizeof(c));
    reason[0] = 0;
    bool ps = contains(c, "powershell") || contains(c, "pwsh");
    if (ps &&
        (contains(c, " -enc") || contains(c, " -e ") || contains(c, " -ec ") ||
         contains(c, "frombase64string") || contains(c, "downloadstring") || contains(c, "downloadfile") ||
         contains(c, "iex ") || contains(c, "iex(") || contains(c, "invoke-expression") ||
         contains(c, "-w hidden") || contains(c, "-windowstyle hidden"))) {
        copy(reason, PSRE_HEUR_DETAIL_MAX, "hidden or encoded PowerShell");
        return PSRE_SEV_HIGH;
    }
    if (contains(c, "mshta") &&
        (contains(c, "http") || contains(c, "javascript:") || contains(c, "vbscript:"))) {
        copy(reason, PSRE_HEUR_DETAIL_MAX, "mshta runs a remote or inline script");
        return PSRE_SEV_HIGH;
    }
    if (contains(c, "regsvr32") && (contains(c, "/i:http") || contains(c, "scrobj"))) {
        copy(reason, PSRE_HEUR_DETAIL_MAX, "regsvr32 script-let trick");
        return PSRE_SEV_HIGH;
    }
    if (contains(c, "certutil") && (contains(c, "urlcache") || contains(c, "-decode"))) {
        copy(reason, PSRE_HEUR_DETAIL_MAX, "certutil used as a downloader/decoder");
        return PSRE_SEV_HIGH;
    }
    if (contains(c, "bitsadmin") && contains(c, "/transfer")) {
        copy(reason, PSRE_HEUR_DETAIL_MAX, "bitsadmin download");
        return PSRE_SEV_MEDIUM;
    }
    if ((contains(c, "wscript") || contains(c, "cscript")) &&
        (contains(c, ".js") || contains(c, ".vbs") || contains(c, ".jse") || contains(c, ".vbe"))) {
        copy(reason, PSRE_HEUR_DETAIL_MAX, "script started by Windows Script Host");
        return PSRE_SEV_MEDIUM;
    }
    if (contains(c, "\\appdata\\local\\temp\\") || contains(c, "%temp%") ||
        contains(c, "\\windows\\temp\\")) {
        copy(reason, PSRE_HEUR_DETAIL_MAX, "starts a program from a temporary folder");
        return PSRE_SEV_MEDIUM;
    }
    if (contains(c, "\\users\\public\\")) {
        copy(reason, PSRE_HEUR_DETAIL_MAX, "starts a program from the Public user folder");
        return PSRE_SEV_MEDIUM;
    }
    if (contains(c, "rundll32") && (contains(c, "\\appdata\\") || contains(c, "\\programdata\\") ||
                                    contains(c, "\\temp\\") || contains(c, "javascript:"))) {
        copy(reason, PSRE_HEUR_DETAIL_MAX, "rundll32 loads a DLL from a user-writable folder");
        return PSRE_SEV_MEDIUM;
    }
    /* program file stored loose in AppData\Roaming, AppData\Local or ProgramData */
    const char *roots[] = {"\\appdata\\roaming\\", "\\appdata\\local\\", ":\\programdata\\", "%appdata%\\",
                           0};
    for (uint32_t r = 0; roots[r]; ++r) {
        const char *at = 0;
        uint32_t n = slen(roots[r]);
        for (uint32_t i = 0; c[i] && !at; ++i) {
            uint32_t k = 0;
            while (k < n && c[i + k] == roots[r][k]) {
                ++k;
            }
            if (k == n) {
                at = c + i + n;
            }
        }
        if (at) {
            bool sub = false;
            for (const char *q = at; *q && *q != ' ' && *q != '"'; ++q) {
                if (*q == '\\') {
                    sub = true;
                }
            }
            if (!sub && contains(at, ".exe")) {
                copy(reason, PSRE_HEUR_DETAIL_MAX, "starts a program stored loose in AppData/ProgramData");
                return PSRE_SEV_MEDIUM;
            }
        }
    }
    return PSRE_SEV_INFO;
}

/* ---- scheduled tasks ------------------------------------------------------ */

bool psre_heur_is_task_file(const char *path) {
    char p[PATH_MAX_LOWER];
    to_lower(path, p, sizeof(p));
    return contains(p, "\\windows\\system32\\tasks\\");
}

bool psre_heur_is_hosts_file(const char *path) {
    char p[PATH_MAX_LOWER];
    to_lower(path, p, sizeof(p));
    return p[1] == ':' && equal(p + 2, "\\windows\\system32\\drivers\\etc\\hosts");
}

/* Copies the text between <tag> and </tag> (ASCII, already narrowed) into out. */
static bool xml_text(const char *x, uint32_t n, const char *tag, char *out, uint32_t cap) {
    char open[32], close[32];
    copy(open, sizeof(open), "<");
    append(open, sizeof(open), tag);
    append(open, sizeof(open), ">");
    copy(close, sizeof(close), "</");
    append(close, sizeof(close), tag);
    append(close, sizeof(close), ">");
    uint32_t ol = slen(open), cl = slen(close);
    for (uint32_t i = 0; i + ol <= n; ++i) {
        uint32_t k = 0;
        while (k < ol && lower(x[i + k]) == lower(open[k])) {
            ++k;
        }
        if (k != ol) {
            continue;
        }
        uint32_t s = i + ol, o = 0;
        for (uint32_t j = s; j + cl <= n; ++j) {
            uint32_t m = 0;
            while (m < cl && lower(x[j + m]) == lower(close[m])) {
                ++m;
            }
            if (m == cl) {
                out[o] = 0;
                return true;
            }
            if (o + 1u < cap) {
                out[o++] = x[j];
            }
        }
        return false;
    }
    return false;
}

bool psre_heur_check_task(const char *path, const uint8_t *data, uint64_t length, psre_heur_hit_t *hit) {
    static char text[16384];
    uint32_t n = 0;
    bool utf16 = length >= 2u && data[0] == 0xFF && data[1] == 0xFE;
    for (uint64_t i = utf16 ? 2u : 0u; i < length && n + 1u < sizeof(text); i += utf16 ? 2u : 1u) {
        uint8_t ch = data[i];
        if (utf16 && i + 1u < length && data[i + 1u]) {
            ch = '?';
        }
        text[n++] =
            (char)(ch >= 0x20 && ch < 0x7F ? ch : (ch == '\t' || ch == '\n' || ch == '\r' ? ' ' : '?'));
    }
    text[n] = 0;
    char cmd[256], args[256], line[PATH_MAX_LOWER];
    if (!xml_text(text, n, "Command", cmd, sizeof(cmd))) {
        return false;
    }
    if (!xml_text(text, n, "Arguments", args, sizeof(args))) {
        args[0] = 0;
    }
    copy(line, sizeof(line), cmd);
    append(line, sizeof(line), " ");
    append(line, sizeof(line), args);
    char reason[PSRE_HEUR_DETAIL_MAX];
    psre_severity_t sev = psre_heur_check_command(line, reason);
    if (sev < PSRE_SEV_MEDIUM) {
        return false;
    }
    char detail[PSRE_HEUR_DETAIL_MAX];
    copy(detail, sizeof(detail), "Scheduled task ");
    append(detail, sizeof(detail), reason);
    append(detail, sizeof(detail), ": ");
    append(detail, sizeof(detail), line);
    (void)path;
    set_hit(hit, sev, "PSRE.Autostart.ScheduledTask", detail);
    return true;
}

/* ---- hosts file ----------------------------------------------------------- */

bool psre_heur_check_hosts(const uint8_t *d, uint64_t n, psre_heur_hit_t *hit) {
    static const char *const watched[] = {"microsoft",    "windowsupdate",
                                          "windows.com",  "live.com",
                                          "office.com",   "google",
                                          "facebook",     "paypal",
                                          "bank",         "avast",
                                          "avg.com",      "kaspersky",
                                          "eset",         "mcafee",
                                          "symantec",     "norton",
                                          "malwarebytes", "bitdefender",
                                          "sophos",       "trendmicro",
                                          "f-secure",     "virustotal",
                                          "clamav",       "apple.com",
                                          "amazon",       0};
    uint32_t hits = 0;
    char first[96] = {0};
    uint64_t pos = 0;
    while (pos < n) {
        char line[256];
        uint32_t l = 0;
        while (pos < n && d[pos] != '\n') {
            if (l + 1u < sizeof(line)) {
                line[l++] = lower((char)d[pos]);
            }
            ++pos;
        }
        ++pos;
        line[l] = 0;
        for (uint32_t i = 0; i < l; ++i) {
            if (line[i] == '#') {
                line[i] = 0;
                break;
            }
        }
        /* skip the address, then look at every host name */
        uint32_t i = 0;
        while (line[i] == ' ' || line[i] == '\t') {
            ++i;
        }
        while (line[i] && line[i] != ' ' && line[i] != '\t') {
            ++i;
        }
        while (line[i]) {
            while (line[i] == ' ' || line[i] == '\t' || line[i] == '\r') {
                ++i;
            }
            char host[96];
            uint32_t h = 0;
            while (line[i] && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') {
                if (h + 1u < sizeof(host)) {
                    host[h++] = line[i];
                }
                ++i;
            }
            host[h] = 0;
            if (!h || equal(host, "localhost") || starts_with(host, "localhost.")) {
                continue;
            }
            for (uint32_t w = 0; watched[w]; ++w) {
                if (contains(host, watched[w])) {
                    if (!hits) {
                        copy(first, sizeof(first), host);
                    }
                    ++hits;
                    break;
                }
            }
        }
    }
    if (!hits) {
        return false;
    }
    char detail[PSRE_HEUR_DETAIL_MAX];
    copy(detail, sizeof(detail), "hosts file redirects well-known sites (e.g. ");
    append(detail, sizeof(detail), first);
    append(detail, sizeof(detail), ")");
    set_hit(hit, PSRE_SEV_MEDIUM, "PSRE.Heur.HostsRedirect", detail);
    return true;
}
