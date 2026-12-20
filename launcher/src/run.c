#include "launcher.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

enum { HOLD_MS = 1500, GRACE_S = 3 };

void run_init(void) {
    prctl(PR_SET_CHILD_SUBREAPER, 1);               /* so nothing an app starts can outlive it */
    signal(SIGTTOU, SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
}

static const char *find_x(void) {
    static const char *c[] = { "/usr/bin/X", "/usr/bin/Xorg", "/usr/lib/xorg/Xorg" };
    for (int i = 0; i < 3; i++) if (!access(c[i], X_OK)) return c[i];
    return NULL;
}

/* Signals every process below us, except the subtree rooted at `keep`. Returns how many there were. */
static int kill_descendants(int sig, pid_t keep1, pid_t keep2) {
    static struct { int pid, ppid; bool ours; } p[8192];
    int n = 0, hit = 0;
    DIR *d = opendir("/proc");
    if (!d) return 0;
    for (struct dirent *e; (e = readdir(d)) && n < 8192;) {
        char path[300], s[512];
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        snprintf(path, sizeof path, "/proc/%s/stat", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        size_t len = fread(s, 1, sizeof s - 1, f);
        fclose(f);
        s[len] = 0;
        char *r = strrchr(s, ')'), st;
        int pp;
        if (!r || sscanf(r + 1, " %c %d", &st, &pp) != 2 || st == 'Z') continue;
        p[n].pid = atoi(e->d_name); p[n].ppid = pp; p[n].ours = false; n++;
    }
    closedir(d);
    int me = getpid();
    for (bool more = true; more;) {
        more = false;
        for (int i = 0; i < n; i++) {
            if (p[i].ours || p[i].pid == keep1 || p[i].pid == keep2) continue;
            bool child = p[i].ppid == me;
            for (int j = 0; j < n && !child; j++) child = p[j].ours && p[j].pid == p[i].ppid;
            if (child) p[i].ours = more = true;
        }
    }
    for (int i = 0; i < n; i++)
        if (p[i].ours) { hit++; kill(p[i].pid, sig); }
    return hit;
}

static void reap(void) { while (waitpid(-1, NULL, WNOHANG) > 0) {} }

static void stop_all(pid_t keep1, pid_t keep2) {
    double end = now() + GRACE_S;
    kill_descendants(SIGTERM, keep1, keep2);
    kill_descendants(SIGCONT, keep1, keep2);
    while (now() < end && kill_descendants(0, keep1, keep2)) { reap(); usleep(50000); }
    for (int i = 0; i < 20 && kill_descendants(SIGKILL, keep1, keep2); i++) { reap(); usleep(50000); }
    reap();
}

static pid_t spawn(const char *cmd, const char *cwd, int out, bool terminal, const char *const argv[]) {
    pid_t pid = fork();
    if (pid) return pid;
    prctl(PR_SET_PDEATHSIG, SIGKILL);                /* if the launcher dies, free the screen for its restart */
    if (!argv) {                                     /* an app: give it its own process group */
        setpgid(0, 0);
        if (terminal) tcsetpgrp(0, getpid());
        if (cwd && chdir(cwd)) { dprintf(out, "cannot open folder %s: %s\n", cwd, strerror(errno)); _exit(126); }
    }
    if (terminal) {                                  /* our own output goes to the system log, not the TV */
        int tty = open("/dev/tty", O_RDWR);
        if (tty >= 0) { dup2(tty, 0); dup2(tty, 1); dup2(tty, 2); if (tty > 2) close(tty); }
    } else {
        int null = open("/dev/null", O_RDONLY);
        dup2(out, 1); dup2(out, 2);
        if (!argv) dup2(null, 0);                    /* X needs the real console as its input */
    }
    signal(SIGTTOU, SIG_DFL);
    signal(SIGPIPE, SIG_DFL);
    if (argv) execv(argv[0], (char *const *)argv);
    else execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
    perror("could not start");
    _exit(127);
}

static bool have(const char *lib) {
    static const char *dirs[] = { "/usr/lib/aarch64-linux-gnu", "/lib/aarch64-linux-gnu", "/usr/lib", "/usr/lib/x86_64-linux-gnu", "/usr/bin", "/bin" };
    char p[300];
    for (int i = 0; i < 6; i++) { snprintf(p, sizeof p, "%s/%s", dirs[i], lib); if (!access(p, F_OK)) return true; }
    return false;
}

/* Starts an empty X server on our screen. Returns its pid, or 0. */
static pid_t start_x(const char *x, int log, pid_t *wm) {
    int p[2];
    char fdno[16], num[16] = "";
    if (pipe(p)) return 0;
    fcntl(p[0], F_SETFD, FD_CLOEXEC);
    snprintf(fdno, sizeof fdno, "%d", p[1]);
    const char *argv[] = { x, "-displayfd", fdno, "vt1", "-keeptty", "-nolisten", "tcp", "-s", "0", "-dpms", "-noreset", NULL };
    pid_t pid = spawn(NULL, NULL, log, false, argv);
    close(p[1]);
    struct pollfd pf = { .fd = p[0], .events = POLLIN };
    size_t n = 0;
    double end = now() + 20;
    while (now() < end && n + 1 < sizeof num && !strchr(num, '\n')) {
        if (poll(&pf, 1, 500) <= 0) continue;
        ssize_t r = read(p[0], num + n, sizeof num - 1 - n);
        if (r <= 0) break;
        n += r; num[n] = 0;
    }
    close(p[0]);
    if (!isdigit((unsigned char)num[0])) { stop_all(0, 0); return 0; }
    char disp[32];
    snprintf(disp, sizeof disp, ":%d", atoi(num));
    setenv("DISPLAY", disp, 1);
    /* Most programs can only go fullscreen when a window manager is running */
    static const char *wms[][4] = { { "/usr/bin/openbox" }, { "/usr/bin/matchbox-window-manager", "-use_titlebar", "no" },
                                    { "/usr/bin/xfwm4", "--compositor=off" }, { "/usr/bin/marco", "--no-composite" }, { "/usr/bin/metacity" } };
    *wm = 0;
    for (int i = 0; i < 5 && !*wm; i++)
        if (!access(wms[i][0], X_OK)) { *wm = spawn(NULL, NULL, log, false, wms[i]); usleep(700000); }
    return pid;
}

static void log_tail(const char *path, char *out, size_t n) {
    char b[16384];
    FILE *f = fopen(path, "r");
    out[0] = 0;
    if (!f) return;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, size > (long)sizeof b - 1 ? size - (long)sizeof b + 1 : 0, SEEK_SET);
    size_t len = fread(b, 1, sizeof b - 1, f);
    fclose(f);
    while (len && isspace((unsigned char)b[len - 1])) len--;
    b[len] = 0;
    char *s = b + len;
    for (int lines = 0; s > b && (s[-1] != '\n' || ++lines < 6); s--) {}
    for (char *c = s; *c; c++) if ((unsigned char)*c < 32 && *c != '\n') *c = ' ';
    size_t left = strlen(s);
    if (left > n - 1) s += left - (n - 1);           /* the end matters most */
    memcpy(out, s, strlen(s) + 1);
}

void run_app(const App *a, const char *drive, RunResult *r) {
    char path[2300], tail[2048];
    const char *x = a->mode == MODE_AUTO || a->mode == MODE_X11 ? find_x() : NULL;
    bool terminal = a->mode == MODE_TERMINAL;
    memset(r, 0, sizeof *r);

    /* Keep the log on the drive, where it can be read on a PC; fall back to /tmp */
    snprintf(path, sizeof path, "%s/launcher/logs", drive);
    mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/launcher/logs/%s.log", drive, a->id);
    int log = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_APPEND, 0644);
    bool on_drive = log >= 0;
    if (!on_drive) {
        snprintf(path, sizeof path, "/tmp/pi-launcher-%d.log", (int)getuid());
        log = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_APPEND | O_NOFOLLOW, 0600);
    }
    if (log < 0) log = open("/dev/null", O_WRONLY | O_CLOEXEC);

    if (a->mode == MODE_X11 && !x) {
        r->failed = true;
        snprintf(r->title, sizeof r->title, "%s needs a desktop system", a->name);
        snprintf(r->body, sizeof r->body, "This app is set to display = x11, but Xorg is not installed on the Pi. Use a desktop image.");
        close(log);
        return;
    }
    /* AppImages mount themselves with FUSE 2, which an offline Pi may not have */
    if (!have("libfuse.so.2")) setenv("APPIMAGE_EXTRACT_AND_RUN", "1", 1);

    pid_t xpid = 0, wm = 0;
    struct termios tio;
    bool have_tio = !tcgetattr(0, &tio);
    if (x && !(xpid = start_x(x, log, &wm))) {
        r->failed = true;
        snprintf(r->title, sizeof r->title, "The graphics server did not start");
        log_tail(path, tail, sizeof tail);
        snprintf(r->body, sizeof r->body, "%s", tail);
        unsetenv("DISPLAY");
        close(log);
        return;
    }
    if (terminal) {
        ioctl(0, 0x4B3A /* KDSETMODE */, 0 /* KD_TEXT */);
        int tty = open("/dev/tty", O_RDWR | O_CLOEXEC);
        struct winsize ws = {0};
        if (tty >= 0) {
            if (write(tty, "\033c", 2) < 0) {}
            /* Standard console text is tiny on a TV: double it where the system can */
            if (!ioctl(tty, TIOCGWINSZ, &ws) && ws.ws_col > 130 && system("setfont -d </dev/tty >/dev/null 2>&1")) {}
            close(tty);
        }
    }

    pid_t app = spawn(a->run, a->dir, log, terminal, NULL);
    int status = 0;
    bool stopped = false, done = app < 0;
    double held = 0;
    input_pressed();
    while (!done) {
        input_poll(100);
        pid_t p;
        int st;
        while ((p = waitpid(-1, &st, WNOHANG)) > 0)
            if (p == app) { status = st; done = true; }
        bool combo = (input_held() & (IN_START | IN_SELECT)) == (IN_START | IN_SELECT);
        if (!combo) held = 0;
        else if (!held) held = now();
        else if (now() - held > HOLD_MS / 1000.0 && !done) { stopped = done = true; }
        if (xpid && !done && kill(xpid, 0)) done = true;
    }
    stop_all(xpid, wm);                              /* the app first, so it can save and quit cleanly */
    if (xpid) stop_all(0, 0);
    unsetenv("DISPLAY");
    if (terminal) tcsetpgrp(0, getpgrp());
    if (have_tio) tcsetattr(0, TCSANOW, &tio);
    close(log);

    if (!stopped && status) {
        r->failed = true;
        snprintf(r->title, sizeof r->title, "%s stopped with an error", a->name);
        if (terminal) tail[0] = 0; else log_tail(path, tail, sizeof tail);
        char why[64];
        if (WIFSIGNALED(status)) snprintf(why, sizeof why, "It crashed (%s).", strsignal(WTERMSIG(status)));
        else snprintf(why, sizeof why, "It ended with code %d.", WEXITSTATUS(status));
        if (on_drive && !terminal)
            snprintf(r->body, sizeof r->body, "%s The full log is on the drive in launcher/logs/%s.log\n\n%s", why, a->id, tail);
        else snprintf(r->body, sizeof r->body, "%s\n\n%s", why, tail);
    }
}

void power(bool reboot) {
    char cmd[200];
    const char *verb = reboot ? "reboot" : "poweroff";
    snprintf(cmd, sizeof cmd, "sync; sudo -n /usr/bin/systemctl %s || systemctl %s", verb, verb);
    if (system(cmd)) fprintf(stderr, "could not %s\n", verb);
}
