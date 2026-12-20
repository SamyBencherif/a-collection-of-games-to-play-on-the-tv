#include "launcher.h"
#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__aarch64__)
enum { OUR_MACHINE = 183 };
#else
enum { OUR_MACHINE = 62 };
#endif

static void hash(uint64_t *h, const void *p, size_t n) {
    for (const unsigned char *b = p; n--; b++) *h = (*h ^ *b) * 1099511628211u;
}
static void hash_file(uint64_t *h, const char *path) {
    struct stat st;
    if (stat(path, &st)) return;
    hash(h, &st.st_mtim, sizeof st.st_mtim);
    hash(h, &st.st_size, sizeof st.st_size);
}

uint64_t apps_signature(const char *root, bool *present) {
    uint64_t total = 14695981039346656037u;
    DIR *d = opendir(root);
    *present = d != NULL;
    if (!d) return 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.') continue;
        uint64_t h = 14695981039346656037u;
        char p[2048];
        hash(&h, e->d_name, strlen(e->d_name));
        snprintf(p, sizeof p, "%s/%s", root, e->d_name);
        hash_file(&h, p);
        snprintf(p, sizeof p, "%s/%s/app.conf", root, e->d_name);
        hash_file(&h, p);
        total += h;                                  /* independent of directory order */
    }
    closedir(d);
    return total;
}

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    for (char *e = s + strlen(s); e > s && isspace((unsigned char)e[-1]);) *--e = 0;
    return s;
}

/* First word of a command line, honouring quotes. Returns where the rest begins. */
static const char *first_word(const char *s, char *out, size_t n) {
    size_t i = 0;
    char q = 0;
    for (; *s && (q || !isspace((unsigned char)*s)); s++) {
        if (q ? *s == q : (*s == '"' || *s == '\'')) { q = q ? 0 : *s; continue; }
        if (*s == '\\' && s[1] && q != '\'') s++;
        if (i + 1 < n) out[i++] = *s;
    }
    out[i] = 0;
    return s;
}

static bool in_path(const char *cmd) {
    const char *path = getenv("PATH");
    char buf[4096], p[5000], *save = NULL;
    snprintf(buf, sizeof buf, "%s", path ? path : "/usr/local/bin:/usr/bin:/bin:/usr/games");
    for (char *d = strtok_r(buf, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
        snprintf(p, sizeof p, "%s/%s", d, cmd);
        if (!access(p, X_OK)) return true;
    }
    return false;
}

static void check_run(App *a) {
    char word[1024], path[2100];
    struct stat st;
    if (!a->run[0]) {
        snprintf(a->problem, sizeof a->problem, "app.conf has no \"run\" line, so there is nothing to start.");
        return;
    }
    const char *rest = first_word(a->run, word, sizeof word);
    if (word[0] == '/') snprintf(path, sizeof path, "%s", word);
    else snprintf(path, sizeof path, "%s/%s", a->dir, word);
    if (stat(path, &st) || !S_ISREG(st.st_mode)) {
        if (!strchr(word, '/') && in_path(word)) return;     /* a program installed on the Pi */
        snprintf(a->problem, sizeof a->problem, "The program \"%.200s\" named in app.conf was not found in this folder.", word);
        return;
    }
    unsigned char m[20] = {0};
    FILE *f = fopen(path, "rb");
    size_t got = f ? fread(m, 1, sizeof m, f) : 0;
    if (f) fclose(f);
    if (got == sizeof m && !memcmp(m, "\x7f" "ELF", 4)) {
        int mach = m[18] | m[19] << 8;
        if (mach != OUR_MACHINE && !(OUR_MACHINE == 183 && mach == 40)) {
            snprintf(a->problem, sizeof a->problem, "This program was built for %s. The Orange Pi needs a Linux ARM64 version.",
                     mach == 62 ? "Intel/AMD PCs (x86-64)" : mach == 3 ? "32-bit PCs (x86)" : "a different processor");
            return;
        }
    } else if (got > 1 && m[0] == 'M' && m[1] == 'Z') {
        snprintf(a->problem, sizeof a->problem, "This is a Windows program. The Orange Pi needs a Linux ARM64 version.");
        return;
    }
    if (access(path, X_OK)) {
        snprintf(a->problem, sizeof a->problem, "\"%.200s\" is not marked as executable (chmod +x).", word);
        return;
    }
    if (word[0] != '/' && strncmp(word, "./", 2)) {           /* let people write run = game.sh */
        char quoted[2048], *o = quoted;
        for (char *s = word; *s && o < quoted + sizeof quoted - 6; s++) {
            if (*s == '\'') { memcpy(o, "'\\''", 4); o += 4; } else *o++ = *s;
        }
        *o = 0;
        char full[5000];
        int n = snprintf(full, sizeof full, "./'%s'%s", quoted, rest);
        if (n < (int)sizeof a->run) memcpy(a->run, full, n + 1);
        else snprintf(a->problem, sizeof a->problem, "The \"run\" line in app.conf is too long.");
    }
}

static void load_one(const char *root, const char *id, App *a) {
    char path[2400], line[4096], image[512] = "";
    memset(a, 0, sizeof *a);
    snprintf(a->id, sizeof a->id, "%s", id);
    snprintf(a->name, sizeof a->name, "%s", id);
    snprintf(a->dir, sizeof a->dir, "%s/%s", root, id);
    uint64_t h = 14695981039346656037u;
    hash(&h, id, strlen(id));
    static const uint32_t tints[] = { 0xb4553a, 0x2f7d6b, 0x3f64a8, 0x9a7a24, 0x86497f, 0x4d7a3a };
    a->tint = tints[(h >> 20) % 6];

    snprintf(path, sizeof path, "%s/app.conf", a->dir);
    FILE *f = fopen(path, "r");
    if (!f) {
        snprintf(a->problem, sizeof a->problem, "This folder has no app.conf file. See the README on the drive for what to put in it.");
        return;
    }
    while (fgets(line, sizeof line, f)) {
        char *s = line;
        if (!strncmp(s, "\xef\xbb\xbf", 3)) s += 3;
        s = trim(s);
        char *eq = strchr(s, '=');
        if (!*s || *s == '#' || !eq) continue;
        *eq = 0;
        char *k = trim(s), *v = trim(eq + 1);
        if (!strcasecmp(k, "name") && *v) snprintf(a->name, sizeof a->name, "%s", v);
        else if (!strcasecmp(k, "description")) snprintf(a->desc, sizeof a->desc, "%s", v);
        else if (!strcasecmp(k, "run")) snprintf(a->run, sizeof a->run, "%s", v);
        else if (!strcasecmp(k, "image")) snprintf(image, sizeof image, "%s", v);
        else if (!strcasecmp(k, "display")) {
            if (!strcasecmp(v, "x11")) a->mode = MODE_X11;
            else if (!strcasecmp(v, "kms")) a->mode = MODE_KMS;
            else if (!strcasecmp(v, "terminal")) a->mode = MODE_TERMINAL;
            else if (strcasecmp(v, "auto"))
                snprintf(a->note, sizeof a->note, "Unknown display setting \"%.40s\" in app.conf; using auto.", v);
        }
    }
    fclose(f);
    check_run(a);

    if (image[0]) {
        snprintf(path, sizeof path, "%s/%s", a->dir, image);
        if (!load_cover(path, &a->cover, COVER_W, COVER_H, &a->tint))
            snprintf(a->note, sizeof a->note, "Could not read the image \"%.200s\". Use a PNG or JPG file.", image);
    } else {
        static const char *usual[] = { "cover.png", "cover.jpg", "icon.png", "icon.jpg" };
        for (int i = 0; i < 4 && !a->cover.px; i++) {
            snprintf(path, sizeof path, "%s/%s", a->dir, usual[i]);
            if (!access(path, R_OK)) load_cover(path, &a->cover, COVER_W, COVER_H, &a->tint);
        }
    }
}

static int by_name(const void *a, const void *b) {
    int c = strcasecmp(((const App *)a)->name, ((const App *)b)->name);
    return c ? c : strcmp(((const App *)a)->id, ((const App *)b)->id);
}

void apps_free(AppList *l) {
    for (int i = 0; i < l->n; i++) free(l->v[i].cover.px);
    free(l->v);
    memset(l, 0, sizeof *l);
}

void apps_load(const char *root, AppList *l) {
    apps_free(l);
    l->sig = apps_signature(root, &l->present);
    DIR *d = opendir(root);
    if (!d) return;
    for (struct dirent *e; (e = readdir(d));) {
        char p[2048];
        struct stat st;
        if (e->d_name[0] == '.') continue;
        snprintf(p, sizeof p, "%s/%s", root, e->d_name);
        if (stat(p, &st) || !S_ISDIR(st.st_mode)) continue;
        l->v = realloc(l->v, (l->n + 1) * sizeof *l->v);
        load_one(root, e->d_name, &l->v[l->n++]);
    }
    closedir(d);
    if (l->n) qsort(l->v, l->n, sizeof *l->v, by_name);
}
