// ubhost --check [--quick]: the library's host contract, checked
//
// Each case runs a few times after a warm-up run, between two snapshots
// of everything a run could leave changed in its host: mappings,
// descriptors, threads, signal dispositions and the thread's mask,
// process group and session, directory, umask, limits, environment,
// the terminal's mode and foreground group, and the programs it started
// (each must be gone, with its group, but those a terminal case leaves
// running on purpose). A difference fails the case, as does a status,
// output or time other than the case expects. The terminal cases
// (UB_TERMINAL) each run in a child that leads a fresh pty's session, as
// a terminal's host would (termchild). Included by ubhost.c.
// This is free and unencumbered software released into the public domain.
#include <dirent.h>
#include <limits.h>
#include <poll.h>
#include <stdarg.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#if __linux__
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif
#if __APPLE__
#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/mach_vm.h>
#endif

// Confinement, as a host may confine itself before ub_new: writes only
// beneath the directories wdirs names (comma-separated), reads anywhere
// but beneath hidden, if any. The process's programs inherit it.
// Linux: Landlock, with its ABI declared here (linux/landlock.h), and
// hidden left out by granting reads on each of its ancestors' other
// entries, so its ancestors can't be listed. macOS: Seatbelt.
#if __linux__
enum {
    LL_EXECUTE = 1<<0, LL_WRITE_FILE = 1<<1, LL_READ_FILE = 1<<2,
    LL_READ_DIR = 1<<3, LL_REMOVE_DIR = 1<<4, LL_REMOVE_FILE = 1<<5,
    LL_MAKE_CHAR = 1<<6, LL_MAKE_DIR = 1<<7, LL_MAKE_REG = 1<<8,
    LL_MAKE_SOCK = 1<<9, LL_MAKE_FIFO = 1<<10, LL_MAKE_BLOCK = 1<<11,
    LL_MAKE_SYM = 1<<12, LL_REFER = 1<<13, LL_TRUNCATE = 1<<14,
    LL_READ  = LL_READ_FILE|LL_READ_DIR,
    LL_WRITE = LL_WRITE_FILE|LL_REMOVE_DIR|LL_REMOVE_FILE|LL_MAKE_CHAR|
               LL_MAKE_DIR|LL_MAKE_REG|LL_MAKE_SOCK|LL_MAKE_FIFO|
               LL_MAKE_BLOCK|LL_MAKE_SYM|LL_REFER|LL_TRUNCATE,
};
#ifndef SYS_landlock_create_ruleset
#  define SYS_landlock_create_ruleset 444
#  define SYS_landlock_add_rule       445
#  define SYS_landlock_restrict_self  446
#endif
struct llbeneath {
    uint64_t allowed;
    int32_t  parent;
} __attribute__((packed));

static int lladd(int rs, char const *path, uint64_t allowed, uint64_t handled)
{
    struct llbeneath b = {0};
    b.parent = open(path, O_PATH|O_CLOEXEC);
    if (b.parent < 0) return errno==ENOENT || errno==EACCES ? 0 : -1;
    struct stat st;
    if (fstat(b.parent, &st)) {
        close(b.parent);
        return -1;
    }
    b.allowed = allowed & handled;
    if (!S_ISDIR(st.st_mode)) {
        // a file takes only a file's rights
        b.allowed &= LL_EXECUTE|LL_WRITE_FILE|LL_READ_FILE|LL_TRUNCATE;
    }
    int r = b.allowed ? (int)syscall(SYS_landlock_add_rule, rs, 1, &b, 0) : 0;
    close(b.parent);
    return r;
}

// Reads on every entry of dir but skip, and of each directory leading to
// it (dir's own entries, a level at a time)
static int llsiblings(int rs, char const *hidden, uint64_t handled)
{
    char dir[PATH_MAX] = "/";
    char const *p = hidden + 1;
    for (;;) {
        char const *e = strchr(p, '/');
        size_t len = e ? (size_t)(e-p) : strlen(p);
        DIR *d = opendir(dir);
        if (!d) return -1;
        for (struct dirent *de; (de = readdir(d));) {
            if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
            if (strlen(de->d_name)==len && !strncmp(de->d_name, p, len)) continue;
            char path[PATH_MAX+256];
            snprintf(path, sizeof(path), "%s%s%s", dir, *dir&&dir[strlen(dir)-1]=='/' ? "" : "/",
                     de->d_name);
            if (lladd(rs, path, LL_READ, handled)) {
                closedir(d);
                return -1;
            }
        }
        closedir(d);
        if (!e) return 0;
        size_t dl = strlen(dir);
        snprintf(dir+dl, sizeof(dir)-dl, "%s%.*s", dl>1 ? "/" : "", (int)len, p);
        p = e + 1;
    }
}

static int confine(char const *wdirs, char const *hidden)
{
    int abi = (int)syscall(SYS_landlock_create_ruleset, 0, 0, 1);
    if (abi < 1) {
        fprintf(stderr, "ubhost: no Landlock: %s\n", strerror(errno));
        return -1;
    }
    uint64_t handled = LL_READ|LL_WRITE;
    if (abi < 2) handled &= ~(uint64_t)LL_REFER;
    if (abi < 3) handled &= ~(uint64_t)LL_TRUNCATE;
    uint64_t attr = handled;  // landlock_ruleset_attr's first field
    int rs = (int)syscall(SYS_landlock_create_ruleset, &attr, sizeof(attr), 0);
    if (rs < 0) return -1;
    int bad = hidden ? llsiblings(rs, hidden, handled) : lladd(rs, "/", LL_READ, handled);
    char buf[4096];
    snprintf(buf, sizeof(buf), "%s", wdirs);
    for (char *w = strtok(buf, ","); w && !bad; w = strtok(0, ",")) {
        bad = lladd(rs, w, LL_READ|LL_WRITE, handled);
    }
    if (bad || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
            syscall(SYS_landlock_restrict_self, rs, 0)) {
        fprintf(stderr, "ubhost: confining: %s\n", strerror(errno));
        close(rs);
        return -1;
    }
    close(rs);
    return 0;
}
#elif __APPLE__
int sandbox_init(char const *profile, uint64_t flags, char **err);

static int confine(char const *wdirs, char const *hidden)
{
    static char prof[8192];
    int n = snprintf(prof, sizeof(prof),
                     "(version 1)(allow default)(deny file-write* (require-all");
    char buf[4096];
    snprintf(buf, sizeof(buf), "%s", wdirs);
    for (char *w = strtok(buf, ","); w; w = strtok(0, ",")) {
        char real[PATH_MAX];
        n += snprintf(prof+n, sizeof(prof)-n, " (require-not (subpath \"%s\"))",
                      realpath(w, real) ? real : w);
    }
    n += snprintf(prof+n, sizeof(prof)-n, "))");
    if (hidden) {
        char real[PATH_MAX];
        n += snprintf(prof+n, sizeof(prof)-n, "(deny file-read* (subpath \"%s\"))",
                      realpath(hidden, real) ? real : hidden);
    }
    char *err = 0;
    if (n>=(int)sizeof(prof) || sandbox_init(prof, 0, &err)) {
        fprintf(stderr, "ubhost: confining: %s\n", err ? err : "profile too long");
        return -1;
    }
    return 0;
}
#endif

// Built with AddressSanitizer: its quarantine holds freed blocks back,
// so the allocator maps more with each case whatever allocates, and
// snapshots would differ. This host keeps none (ASAN_OPTIONS overrides).
#if defined(__has_feature)
#  if __has_feature(address_sanitizer)
#    define UBCHECK_ASAN 1
#  endif
#endif
#if __SANITIZE_ADDRESS__ || UBCHECK_ASAN
const char *__asan_default_options(void);
const char *__asan_default_options(void) { return "quarantine_size_mb=0"; }
#  define FORKSCALE 4  // macOS forks an ASan process in ~60 ms
#else
#  define FORKSCALE 1
#endif

typedef struct {
    char  *buf;
    size_t len, cap;
} Snap;

static void snapf(Snap *s, char const *fmt, ...)
{
    va_list ap;
    for (;;) {
        va_start(ap, fmt);
        int n = vsnprintf(s->buf+s->len, s->cap-s->len, fmt, ap);
        va_end(ap);
        if (n>=0 && (size_t)n < s->cap-s->len) {
            s->len += (size_t)n;
            return;
        }
        s->cap = s->cap ? s->cap*2 : 1<<16;
        s->buf = realloc(s->buf, s->cap);
    }
}

// The host's own spawn lock, shared with every run (ub_config's
// spawnlock): its own programs start under it.
static pthread_mutex_t hostlock = PTHREAD_MUTEX_INITIALIZER;

// A host pipe, close-on-exec before any program of the host's or of a
// run's could inherit it, as the contract asks
static int hostpipe(int p[2])
{
    #if __linux__
    return pipe2(p, O_CLOEXEC);
    #else
    pthread_mutex_lock(&hostlock);
    int r = pipe(p);
    if (!r) {
        fcntl(p[0], F_SETFD, FD_CLOEXEC);
        fcntl(p[1], F_SETFD, FD_CLOEXEC);
    }
    pthread_mutex_unlock(&hostlock);
    return r;
    #endif
}

static void spawnlock(void *user, int lock)
{
    (void)user;
    if (lock) pthread_mutex_lock(&hostlock);
    else pthread_mutex_unlock(&hostlock);
}

static int  nkids;
static long kids[1<<14];

// The programs the child hook said are no longer the run's (live 0),
// the latest last
enum { NENDED = 64 };
static long ended[NENDED];
static int  nended;

static void onchild(void *user, int64_t pid, int live)
{
    (void)user;
    if (live && nkids < (int)(sizeof(kids)/sizeof(*kids))) kids[nkids++] = (long)pid;
    if (!live) ended[nended++ % NENDED] = (long)pid;
}

static int hasended(long pid)
{
    int n = nended<NENDED ? nended : NENDED;
    for (int i = 0; i < n; i++) {
        if (ended[i] == pid) return 1;
    }
    return 0;
}

static void snapshot(Snap *s)
{
    s->len = 0;
    #if __linux__
    FILE *f = fopen("/proc/self/maps", "r");
    char line[512];
    while (f && fgets(line, sizeof(line), f)) {
        if (!strstr(line, "[stack]")) snapf(s, "map %s", line);
    }
    if (f) fclose(f);
    DIR *d = opendir("/proc/self/task");
    int nthreads = 0;
    for (struct dirent *e; d && (e = readdir(d));) nthreads += e->d_name[0] != '.';
    if (d) closedir(d);
    snapf(s, "threads %d\n", nthreads);
    #elif __APPLE__
    // malloc carves its regions from untagged no-access reservations of
    // its own, growing once per size class whoever allocates (libSystem
    // inside posix_spawn): those are left out, and the total of every
    // region kept, which any mapping left behind changes. Under ASan its
    // allocator and shadow (VM_MEMORY_SANITIZER) grow the same way, and
    // are left out of both.
    mach_vm_address_t addr = 0;
    unsigned long long total = 0;
    for (;;) {
        mach_vm_size_t size  = 0;
        natural_t      depth = 0;
        vm_region_submap_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
        if (mach_vm_region_recurse(mach_task_self(), &addr, &size, &depth,
                                   (vm_region_recurse_info_t)&info, &count)) break;
        if (info.user_tag == VM_MEMORY_SANITIZER) {
            addr += size;
            continue;
        }
        total += size;
        int mallocs = info.user_tag>=VM_MEMORY_MALLOC &&
                      info.user_tag<=VM_MEMORY_MALLOC_PROB_GUARD;
        if (!mallocs && (info.user_tag || info.protection)) {
            snapf(s, "map %llx %llx %d %u\n", (unsigned long long)addr,
                  (unsigned long long)size, info.protection, info.user_tag);
        }
        addr += size;
    }
    snapf(s, "mapped %llx\n", total);
    thread_act_array_t threads;
    mach_msg_type_number_t nthreads = 0;
    if (!task_threads(mach_task_self(), &threads, &nthreads)) {
        for (mach_msg_type_number_t i = 0; i < nthreads; i++) {
            mach_port_deallocate(mach_task_self(), threads[i]);
        }
        vm_deallocate(mach_task_self(), (vm_address_t)threads,
                      nthreads*sizeof(*threads));
    }
    snapf(s, "threads %d\n", (int)nthreads);
    #endif
    for (int fd = 0; fd < 1024; fd++) {
        struct stat st;
        if (fstat(fd, &st)) continue;
        snapf(s, "fd %d %lld %lld %d %d\n", fd, (long long)st.st_dev,
              (long long)st.st_ino, fcntl(fd, F_GETFD), fcntl(fd, F_GETFL));
    }
    for (int sig = 1; sig < 32; sig++) {
        struct sigaction sa;
        if (sigaction(sig, 0, &sa)) continue;
        snapf(s, "sig %d %p %x\n", sig, (void *)sa.sa_handler, sa.sa_flags);
    }
    sigset_t mask;
    pthread_sigmask(SIG_SETMASK, 0, &mask);
    for (int sig = 1; sig < 32; sig++) {
        if (sigismember(&mask, sig)) snapf(s, "blocked %d\n", sig);
    }
    snapf(s, "pgrp %ld sid %ld\n", (long)getpgrp(), (long)getsid(0));
    struct termios tio;
    if (!tcgetattr(0, &tio)) {
        snapf(s, "termios %lx %lx %lx %lx %lx %lx", (unsigned long)tio.c_iflag,
              (unsigned long)tio.c_oflag, (unsigned long)tio.c_cflag,
              (unsigned long)tio.c_lflag, (unsigned long)cfgetispeed(&tio),
              (unsigned long)cfgetospeed(&tio));
        for (int i = 0; i < NCCS; i++) snapf(s, " %x", tio.c_cc[i]);
        snapf(s, "\ntcpgrp %ld\n", (long)tcgetpgrp(0));
    }
    char cwd[4096];
    snapf(s, "cwd %s\n", getcwd(cwd, sizeof(cwd)) ? cwd : "?");
    mode_t um = umask(022);
    umask(um);
    snapf(s, "umask %o\n", (int)um);
    for (int r = 0; r < RLIM_NLIMITS; r++) {
        struct rlimit rl;
        if (!getrlimit(r, &rl)) {
            snapf(s, "rlimit %d %llu %llu\n", r, (unsigned long long)rl.rlim_cur,
                  (unsigned long long)rl.rlim_max);
        }
    }
    extern char **environ;
    unsigned long long h = 1469598103934665603ull;
    for (char **e = environ; *e; e++) {
        for (char *c = *e; *c; c++) h = (h ^ (unsigned char)*c) * 1099511628211ull;
    }
    snapf(s, "environ %llx\n", h);
}

// Terminal mode leaves programs the shell killed (kill 0, a hangup) to
// end on their own, buried for any later call of the library to reap:
// the terminal cases reap them here.
static int reapkids;

// Programs a terminal case leaves running on purpose (leftover)
static long leftpids[8];
static int  nleft;

// Every program a run started is gone, and its group with it.
static int kidsgone(char *why, size_t len)
{
    #if __linux__
    // Orphans of programs, reparented here (a subreaper). Killed ones
    // are zombies, whose groups still answer kill(-pgid, 0): reap them.
    // A living one is an escape.
    DIR *d = opendir("/proc");
    for (struct dirent *e; d && (e = readdir(d));) {
        char path[300], buf[512];
        snprintf(path, sizeof(path), "/proc/%s/stat", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        size_t n = fread(buf, 1, sizeof(buf)-1, f);
        fclose(f);
        buf[n] = 0;
        char *p = strrchr(buf, ')');
        long ppid = 0;
        char state;
        if (p && sscanf(p+1, " %c %ld", &state, &ppid)==2 && ppid==getpid()) {
            int left = 0;
            for (int i = 0; i < nleft; i++) left |= leftpids[i] == atol(e->d_name);
            if (left) continue;
            if (state == 'Z') {
                waitpid(atoi(e->d_name), 0, 0);
                continue;
            }
            snprintf(why, len, "escaped: pid %.20s (%c)", e->d_name, state);
            closedir(d);
            return 0;
        }
    }
    if (d) closedir(d);
    #endif
    for (int i = 0; i < nkids; i++) {
        if (reapkids) waitpid((pid_t)kids[i], 0, WNOHANG);
        int alive = !kill((pid_t)kids[i], 0) || errno!=ESRCH;
        int group = !kill(-(pid_t)kids[i], 0) || errno!=ESRCH;
        if (alive || group) {
            snprintf(why, len, "program %ld %s", kids[i], alive ? "alive" : "group alive");
            return 0;
        }
    }
    nkids = 0;
    return 1;
}

static double nowsec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec/1e9;
}

// 1 if the snapshots match, else 0, and why: their first line that differs
static int snapsame(Snap const *x, Snap const *y, char const *what, char *why, size_t len)
{
    if (x->len==y->len && (!x->len || !memcmp(x->buf, y->buf, x->len))) return 1;
    char const *a = x->len ? x->buf : "", *b = y->len ? y->buf : "";
    while (*a && *a==*b) {
        char const *na = strchr(a, '\n'), *nb = strchr(b, '\n');
        if (!na || !nb || na-a!=nb-b || memcmp(a, b, (size_t)(na-a))) break;
        a = na+1;
        b = nb+1;
    }
    char const *e = strchr(a, '\n'), *f = strchr(b, '\n');
    snprintf(why, len, "%s: %.*s, now %.*s", what, e ? (int)(e-a) : 40, a,
             f ? (int)(f-b) : 40, b);
    return 0;
}

enum { ANY = 1<<30 };

// The hooks a case installs (Case.hooks), each logging its calls to
// static storage, since snapshots compare the heap's mappings
// H_HELD, with H_TRACE and H_EXIT: the exit hook logs "held N", how
// many of the programs traced to their END are still zombies, kept so
// that their groups' ids cannot be reused before the run ends
enum { H_EXIT = 1<<0, H_ACCESS = 1<<1, H_SPAWN = 1<<2, H_TRACE = 1<<3,
       H_ALL = H_EXIT|H_ACCESS|H_SPAWN|H_TRACE, H_HELD = 1<<4 };

static long long endpids[256];  // H_HELD: the programs traced to an END
static int       nendpids;

static char   hooklog[1<<16];
static size_t hooklen;
static int    nexits;      // the exit hook's calls in a case's run
static int    exitstatus;  // and the status it was last given

static void logf_(char const *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(hooklog+hooklen, sizeof(hooklog)-hooklen, fmt, ap);
    va_end(ap);
    if (n > 0) hooklen += (size_t)n<sizeof(hooklog)-hooklen ? (size_t)n : sizeof(hooklog)-1-hooklen;
}

// The state the exit hook was last given, to start a second run from
static char        exitcwd[4096];
static char        exitenvbuf[1<<16];
static char const *exitenv[1024];

static void onexit(void *user, ub_exit const *x)
{
    (void)user;
    nexits++;
    exitstatus = x->status;
    logf_("EXIT %d pwd=%s cwd=%s\n", x->status, x->pwd ? x->pwd : "-", x->cwd ? x->cwd : "-");
    if (nendpids) {
        int held = 0;
        for (int i = 0; i < nendpids; i++) {
            siginfo_t si = {0};
            held += !waitid(P_PID, (id_t)endpids[i], &si, WEXITED|WNOHANG|WNOWAIT) &&
                    si.si_pid==(pid_t)endpids[i];
        }
        logf_("held %d\n", held);
    }
    snprintf(exitcwd, sizeof(exitcwd), "%s", x->cwd ? x->cwd : "");
    size_t len = 0;
    int    n   = 0;
    for (char const *const *e = x->env; *e; e++) {
        if (!strncmp(*e, "UBX_", 4) || !strncmp(*e, "PWD=", 4) ||
                !strncmp(*e, "BASH_FUNC_", 10)) {
            logf_("env %s\n", *e);
        }
        size_t elen = strlen(*e) + 1;
        if (n<(int)(sizeof(exitenv)/sizeof(*exitenv))-1 && elen<=sizeof(exitenvbuf)-len) {
            exitenv[n++] = memcpy(exitenvbuf+len, *e, elen);
            len += elen;
        } else {
            logf_("env: truncated\n");
        }
    }
    exitenv[n] = 0;
    if (!x->delta) logf_("delta unknown\n");
    for (char const *const *e = x->delta; e && *e; e++) logf_("delta %s\n", *e);
}

// The cases' directory, $T in their environment, and the run's TMPDIR,
// as the access hook's log shows them
static char tdir[256];
static char const *tmpdir;

static struct Case const *curcase;  // whose access hook rules apply
static int  ndenied;                // the refusals in its run
static char reasonbuf[1024];

typedef struct Case {
    char const *name;
    char const *script;
    int         status;     // or ANY
    char const *out;        // a substring the output must hold, or null
    double      maxsec;     // 0: no limit
    int         stopms;     // >0: stop it after so many ms; <0: send
                            // stopsig every -stopms ms, as a host
                            // forwards a signal that keeps coming
    int         stopsig;    // 0: ub_cancel, else ub_signal's sig
    ptrdiff_t   memlimit;
    int         fds;
    int64_t     pid;
    int         ignchld;    // SIGCHLD set to SIG_IGN for the run
    int         hostfd;     // pass a host pipe as std[1], read end closed
    char const *opt;        // an option before -c, or null
    char const *notout;     // a substring the output must not hold, or null
    int         hooks;      // H_*
    char const *log;        // a substring the hooks' log must hold, or null
    char const *log2;       // and another, or null
    int         logn;       // >0: and so many times
    char const *nolog;      // a substring the log must not hold, or null
    char const *rerun;      // then this script, from the state the exit
                            // hook was given: its status and output count
    char const *deny;       // a hook refuses an access or a program whose
                            // log line holds this ("OPEN wct $T/w"), or null
    int         denyret;    // returning this; 0: -UB_EACCES
    char const *reason;     // with this reason (%d: the refusal's count)
    int         wrap;       // the spawn hook wraps each program in
                            // "ubhost --wrap" (2: by a relative path)
    int         baseenv;    // run with only PATH, UBX_KEEP=k, UBX_CHG=c,
                            // UBX_GONE=g, UBX_UNX=u, BASH_ENV=$T/benv
    char const *envx;       // and this entry too, or null ("$T" at its
                            // end expanded)
    int         linger;     // ub_config.linger
    int         pty;        // std[0] a fresh pty's slave, and --norc
    int         flags;      // ub_config.flags
    int         closed;     // bit i: std[i] UB_CLOSED
} Case;

static int extraflags;  // or'd into every case's ub_config.flags

// An access as a log line, "WHY OP flags path", with "+S" after WHY
// for one the startup files make, T and TMPDIR shown as $T and $TMP;
// refused if the case's rule says so
static int onaccess(void *user, ub_access const *a, char const **reason)
{
    (void)user;
    static char const *const ops[] = {"?", "OPEN", "STAT", "READLINK", "LIST", "TEMPFILE"};
    static char const *const whys[] = {
        "OTHER", "REDIRECT", "SOURCE", "SCRIPT", "COMMAND", "CHDIR", "CDPATH",
        "TEST", "GLOB", "COMPLETE", "HISTORY", "HEREDOC", "BUILTIN", "CONFIG",
    };
    char const *op  = a->op>0 && a->op<6 ? ops[a->op] : "?";
    int         w   = a->why & 0xff;
    char const *why = w < (int)(sizeof(whys)/sizeof(*whys)) ? whys[w] : "?";
    char const *s   = a->why & UB_STARTUP ? "+S" : "";
    char fl[9], *p = fl;
    for (int i = 0; i < 8; i++) {
        if (a->flags & 1<<i) *p++ = "rwctaxne"[i];
    }
    if (p == fl) *p++ = '-';
    *p = 0;
    static char line[8192];  // not on the run's stack
    size_t tlen = strlen(tdir), mlen = strlen(tmpdir);
    // the longer of the two (TMPDIR may be under $T)
    if (!strncmp(a->path, tmpdir, mlen) && (mlen>tlen || strncmp(a->path, tdir, tlen))) {
        snprintf(line, sizeof(line), "%s%s %s %s $TMP%s\n", why, s, op, fl, a->path+mlen);
    } else if (!strncmp(a->path, tdir, tlen)) {
        snprintf(line, sizeof(line), "%s%s %s %s $T%s\n", why, s, op, fl, a->path+tlen);
    } else {
        snprintf(line, sizeof(line), "%s%s %s %s %s\n", why, s, op, fl, a->path);
    }
    logf_("%s", line);
    Case const *c = curcase;
    if (!c->deny || !strstr(line, c->deny)) return 0;
    ndenied++;
    if (c->reason) {
        snprintf(reasonbuf, sizeof(reasonbuf), c->reason, ndenied);
        *reason = reasonbuf;
    }
    return c->denyret ? c->denyret : -UB_EACCES;
}

// A simple command as log lines: "S<id> b|f|p argv" as it starts, with
// "+" after the id if in a subshell (a level other than $$, TRACEPID),
// T shown as $T; "E<id> status" as it ends, with " p" if a
// program's
enum { TRACEPID = 4242 };

static void ontrace(void *user, ub_trace const *t)
{
    (void)user;
    if (t->phase == UB_TRACE_END) {
        logf_("E%lld %d%s\n", (long long)t->id, t->status, t->pid ? " p" : "");
        if (t->pid && (curcase->hooks & H_HELD) && nendpids<256) endpids[nendpids++] = t->pid;
        return;
    }
    static char const kinds[] = "?bfp";
    logf_("S%lld%s %c", (long long)t->id, t->level==TRACEPID ? "" : "+",
          kinds[t->kind>0 && t->kind<4 ? t->kind : 0]);
    size_t tlen = strlen(tdir);
    for (int i = 0; i < t->argc; i++) {
        char const *a = t->argv[i];
        if (tlen && !strncmp(a, tdir, tlen)) {
            logf_(" $T%s", a+tlen);
        } else {
            logf_(" %s", a);
        }
    }
    logf_("\n");
}

static char self[4096];  // this program (check)

// A program as a log line, "P<trace> name"; refused or wrapped if the
// case's rule says so
static int onspawn(void *user, ub_spawn *s)
{
    (void)user;
    char const *name = strrchr(s->path, '/');
    static char line[4200];  // not on the run's stack
    snprintf(line, sizeof(line), "P%lld %s\n", (long long)s->trace, name ? name+1 : s->path);
    logf_("%s", line);
    Case const *c = curcase;
    if (c->deny && strstr(line, c->deny)) {
        ndenied++;
        if (c->reason) {
            snprintf(reasonbuf, sizeof(reasonbuf), c->reason, ndenied);
            s->reason = reasonbuf;
        }
        return c->denyret ? c->denyret : -UB_EACCES;
    }
    static char const *wrapabs[] = {self, "--wrap", 0};
    static char const *wraprel[] = {"ubhost", "--wrap", 0};
    if (c->wrap) s->wrap = c->wrap==2 ? wraprel : wrapabs;
    return 0;
}

typedef struct {
    ub_os *os;
    int    ms;
    int    sig;
    int    done;
} Stopper;

static void *stopper(void *arg)
{
    Stopper *s = arg;
    while (s->ms<0 && !__atomic_load_n(&s->done, __ATOMIC_ACQUIRE)) {
        ub_signal(s->os, s->sig);
        usleep((useconds_t)-s->ms*1000);
    }
    if (s->ms < 0) return 0;
    for (int i = 0; i < s->ms && !__atomic_load_n(&s->done, __ATOMIC_ACQUIRE); i++) {
        usleep(1000);
    }
    if (!__atomic_load_n(&s->done, __ATOMIC_ACQUIRE)) {
        if (s->sig) ub_signal(s->os, s->sig);
        else ub_cancel(s->os);
    }
    return 0;
}

static char outpath[256];

// One run of a case: its status, output in out.
static int runcase(Case const *c, char *out, size_t outlen, double *secs)
{
    ub_config cfg = {0};
    cfg.spawnlock = spawnlock;
    cfg.child    = onchild;
    cfg.memlimit = c->memlimit;
    cfg.fds      = c->fds;
    cfg.linger   = c->linger;
    cfg.flags    = c->flags | extraflags;
    if (c->hooks & H_EXIT) cfg.exit = onexit;
    if (c->hooks & H_ACCESS) cfg.access = onaccess;
    if (c->hooks & H_SPAWN) cfg.spawn = onspawn;
    if (c->hooks & H_TRACE) cfg.trace = ontrace;
    curcase = c;
    ndenied = 0;
    hooklen    = 0;
    hooklog[0] = 0;
    nexits     = 0;
    nendpids   = 0;
    ub_os *os = ub_new(&cfg);
    if (!os) return -9999;
    int fd = open(outpath, O_RDWR|O_CREAT|O_TRUNC|O_CLOEXEC, 0600);
    char const *argv[6] = {"bash"};
    int argc = 1;
    if (c->pty) argv[argc++] = "--norc";  // not this user's ~/.bashrc
    if (c->opt) argv[argc++] = c->opt;
    argv[argc++] = "-c";
    argv[argc++] = c->script;
    // A terminal that no process takes as its controlling one
    int ptm = -1, pts = -1;
    if (c->pty) {
        ptm = posix_openpt(O_RDWR|O_NOCTTY);
        if (ptm>=0 && !grantpt(ptm) && !unlockpt(ptm)) {
            pts = open(ptsname(ptm), O_RDWR|O_NOCTTY|O_CLOEXEC);
        }
        fcntl(ptm, F_SETFD, FD_CLOEXEC);
    }
    ub_cmd cmd = {0};
    cmd.argc   = argc;
    cmd.argv   = argv;
    cmd.std[0] = c->pty ? pts : -1;
    cmd.std[1] = fd;
    cmd.std[2] = fd;
    cmd.pid    = c->pid ? c->pid : c->hooks & H_TRACE ? TRACEPID : 0;
    static char envpath[4200], envbash[300], envx[600];
    static char const *baseenv[8];
    if (c->baseenv) {
        snprintf(envpath, sizeof(envpath), "PATH=%s", getenv("PATH") ? getenv("PATH") : "");
        snprintf(envbash, sizeof(envbash), "BASH_ENV=%s/benv", tdir);
        char const *x = c->envx;
        char const *t = x ? strstr(x, "$T") : 0;
        if (t) {
            snprintf(envx, sizeof(envx), "%.*s%s%s", (int)(t-x), x, tdir, t+2);
            x = envx;
        }
        char const *v[] = {envpath, "UBX_KEEP=k", "UBX_CHG=c", "UBX_GONE=g", "UBX_UNX=u",
                           envbash, x, 0};
        memcpy(baseenv, v, sizeof(v));
        cmd.env = baseenv;
    }
    for (int i = 0; i < 3; i++) {
        if (c->closed & 1<<i) cmd.std[i] = UB_CLOSED;
    }
    int p[2] = {-1, -1};
    if (c->hostfd && !hostpipe(p)) {
        close(p[0]);
        cmd.std[1] = p[1];
    }
    struct sigaction old, ign = {0};
    ign.sa_handler = SIG_IGN;
    if (c->ignchld) sigaction(SIGCHLD, &ign, &old);
    Stopper s = {os, c->stopms, c->stopsig, 0};
    pthread_t t;
    if (c->stopms) pthread_create(&t, 0, stopper, &s);
    double t0 = nowsec();
    int r = ub_run(os, &cmd);
    if (c->rerun && r>=0 && nexits==1) {
        // A second run, as a host starts the next from the first's end
        char const *argv2[] = {"bash", "-c", c->rerun, 0};
        cmd.argc = 3;
        cmd.argv = argv2;
        cmd.cwd  = exitcwd[0] ? exitcwd : 0;
        cmd.env  = exitenv;
        r = ub_run(os, &cmd);
    }
    *secs = nowsec() - t0;
    if (c->stopms) {
        __atomic_store_n(&s.done, 1, __ATOMIC_RELEASE);
        pthread_join(t, 0);
    }
    if (c->ignchld) sigaction(SIGCHLD, &old, 0);
    if (p[1] >= 0) close(p[1]);
    if (pts >= 0) close(pts);
    if (ptm >= 0) close(ptm);
    ub_free(os);
    ssize_t n = pread(fd, out, outlen-1, 0);
    out[n<0 ? 0 : n] = 0;
    close(fd);
    return r;
}

static Snap before, after;

// How many times the hooks' log holds s
static int logcount(char const *s)
{
    int n = 0;
    for (char const *p = hooklog; (p = strstr(p, s)); p++) n++;
    return n;
}

static int checkcase(Case const *c, int reps)
{
    char   out[1<<14], why[256] = "";
    double secs;
    runcase(c, out, sizeof(out), &secs);  // warm-up
    for (double until = nowsec()+1; !kidsgone(why, sizeof(why)) && nowsec()<until;) {
        usleep(1000);
    }
    why[0] = 0;
    snapshot(&before);
    int ok = 1;
    for (int i = 0; i<reps && ok; i++) {
        int r = runcase(c, out, sizeof(out), &secs);
        if (c->status!=ANY && r!=c->status) {
            snprintf(why, sizeof(why), "status %d, not %d", r, c->status);
            ok = 0;
        } else if (c->out && !strstr(out, c->out)) {
            snprintf(why, sizeof(why), "output lacks \"%s\"", c->out);
            ok = 0;
        } else if (c->notout && strstr(out, c->notout)) {
            snprintf(why, sizeof(why), "output holds \"%s\"", c->notout);
            ok = 0;
        } else if ((c->hooks & H_EXIT) && nexits!=(r<0 ? 0 : c->rerun ? 2 : 1)) {
            snprintf(why, sizeof(why), "exit hook called %d times", nexits);
            ok = 0;
        } else if ((c->hooks & H_EXIT) && r>=0 && exitstatus!=r) {
            snprintf(why, sizeof(why), "exit hook given %d", exitstatus);
            ok = 0;
        } else if (c->log && (c->logn ? logcount(c->log)!=c->logn : !logcount(c->log))) {
            snprintf(why, sizeof(why), "log holds \"%s\" %d times", c->log, logcount(c->log));
            ok = 0;
        } else if (c->log2 && !logcount(c->log2)) {
            snprintf(why, sizeof(why), "log lacks \"%s\"", c->log2);
            ok = 0;
        } else if (c->nolog && logcount(c->nolog)) {
            snprintf(why, sizeof(why), "log holds \"%s\"", c->nolog);
            ok = 0;
        } else if (c->maxsec && secs>c->maxsec) {
            snprintf(why, sizeof(why), "took %.3fs, over %.3fs", secs, c->maxsec);
            ok = 0;
        }
        if (ok) {
            // A killed program may take a moment to be reapable
            double until = nowsec() + 1;
            while (!(ok = kidsgone(why, sizeof(why))) && nowsec()<until) usleep(1000);
        }
    }
    if (ok) {
        snapshot(&after);
        ok = snapsame(&before, &after, "host changed at", why, sizeof(why));
    }
    printf("%s %-28s %.3fs%s%s\n", ok ? "PASS" : "FAIL", c->name, secs,
           ok ? "" : ": ", ok ? "" : why);
    if (!ok && out[0]) printf("     output: %.300s\n", out);
    if (!ok && hooklen) printf("     log: %.600s\n", hooklog);
    return ok;
}

// Runs on many threads at once, outputs compared byte for byte, while a
// host thread spawns programs of its own and closes each run's write
// end as soon as its run returns.
static char const concurrent[] =
    "x=$(seq 50 | sort -rn | head -3); echo $x; (echo sub) | cat\n"
    "cat <<E\nhere\nE\n"
    "f=/tmp/ubcheck.f.$$; echo f > $f; read y < $f; rm $f; echo $y\n"
    "{ echo bg; } & wait; for i in 1 2 3; do echo $i; done | tr '\\n' ' '; echo\n";
static char const concurrentout[] = "50 49 48\nsub\nhere\nf\nbg\n1 2 3 \n";
static int concfails;

static void *concworker(void *arg)
{
    int reps = *(int *)arg;
    ub_config cfg = {0};
    cfg.spawnlock = spawnlock;
    ub_os *os = ub_new(&cfg);
    for (int i = 0; i < reps; i++) {
        int p[2];
        if (hostpipe(p)) continue;
        char const *argv[] = {"bash", "-c", concurrent, 0};
        ub_cmd c = {0};
        c.argc   = 3;
        c.argv   = argv;
        c.std[0] = -1;
        c.std[1] = p[1];
        c.std[2] = p[1];
        int r = ub_run(os, &c);
        close(p[1]);  // the run's own copy is gone: EOF now
        char buf[4096];
        size_t n = 0;
        for (ssize_t k; (k = read(p[0], buf+n, sizeof(buf)-1-n)) > 0;) n += (size_t)k;
        buf[n] = 0;
        close(p[0]);
        if (r || strcmp(buf, concurrentout)) {
            __atomic_add_fetch(&concfails, 1, __ATOMIC_RELAXED);
            fprintf(stderr, "concurrent: status %d, output:\n%s", r, buf);
        }
    }
    ub_free(os);
    return 0;
}

static char self[4096];  // this program, for --fds

// ubhost --fds: exit with the lowest descriptor above 2 it inherited
// (less 100), or 0.
static int inheritedfds(void)
{
    for (int fd = 3; fd < 1024; fd++) {
        if (fcntl(fd, F_GETFD) >= 0) {
            #if __linux__
            char path[32], name[256];
            snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
            ssize_t n = readlink(path, name, sizeof(name)-1);
            name[n<0 ? 0 : n] = 0;
            fprintf(stderr, "inherited fd %d: %s\n", fd, name);
            #endif
            return 100 + (fd<100 ? fd : 99);
        }
    }
    return 0;
}

static void *hostspawner(void *arg)
{
    int *stop = arg;
    while (!__atomic_load_n(stop, __ATOMIC_ACQUIRE)) {
        pthread_mutex_lock(&hostlock);
        pid_t pid = fork();
        if (!pid) {
            // Every descriptor it inherits, which must be none of a run's
            execl(self, self, "--fds", (char *)0);
            _exit(99);
        }
        pthread_mutex_unlock(&hostlock);
        int status;
        waitpid(pid, &status, 0);
        if (WIFEXITED(status) && WEXITSTATUS(status)) {
            fprintf(stderr, "concurrent: a host program inherited fd %d\n",
                    WEXITSTATUS(status) - 100);
            __atomic_add_fetch(&concfails, 1, __ATOMIC_RELAXED);
        }
    }
    return 0;
}

static int checkconcurrent(int threads, int reps)
{
    char why[256] = "";
    concfails = 0;
    snapshot(&before);
    double t0 = nowsec();
    int stop = 0;
    pthread_t sp, t[64];
    pthread_create(&sp, 0, hostspawner, &stop);
    for (int i = 0; i < threads; i++) pthread_create(t+i, 0, concworker, &reps);
    for (int i = 0; i < threads; i++) pthread_join(t[i], 0);
    __atomic_store_n(&stop, 1, __ATOMIC_RELEASE);
    pthread_join(sp, 0);
    double secs = nowsec() - t0;
    snapshot(&after);
    int ok = !concfails && kidsgone(why, sizeof(why));
    // Thread stacks may stay cached: compare all but the mappings
    char *a = strstr(before.buf, "\nfd "), *b = strstr(after.buf, "\nfd ");
    if (ok && (!a || !b || strcmp(a, b))) {
        ok = 0;
        while (a && b && *a && *a==*b) {
            char *na = strchr(a+1, '\n'), *nb = strchr(b+1, '\n');
            if (!na || !nb || na-a!=nb-b || memcmp(a, b, (size_t)(na-a))) break;
            a = na;
            b = nb;
        }
        char *e = a ? strchr(a+1, '\n') : 0;
        char *f = b ? strchr(b+1, '\n') : 0;
        snprintf(why, sizeof(why), "host changed at:%.*s, now:%.*s", e ? (int)(e-a) : 40,
                 a ? a : "", f ? (int)(f-b) : 40, b ? b : "");
    }
    printf("%s %-28s %.3fs%s%s\n", ok ? "PASS" : "FAIL", "concurrent runs", secs,
           ok ? "" : ": ", ok ? "" : concfails ? "outputs differ" : why);
    return ok;
}

// The terminal cases. Each runs in a child of the check's that leads a
// fresh pty's session, its group in front, the pty its descriptors 0-2,
// as Prospero's terminal tab: "ubhost --term-case N" (re-executed, as
// the check has threads by then), which blocks every signal and
// forwards each plainly from a sigwait thread, and runs the case with
// UB_TERMINAL, std 0-2, and its own pid. The check's side pumps the
// pty's master: it drains the output, and plays the case's steps
// against each run: keys once some output shows, resizes, a cancel. A
// run's output is what the master read between the run's start and a
// marker the child writes once it returns.
//
// Over a pipe (fd 3) the child says "C" as each run is about to start,
// and waits on the other (fd 4) for "g"; "E status ok secs why" once it
// returned and the marker is out, after which "x" ends that run's
// control thread; and at last "D ok why" for the snapshots. Meanwhile
// "c" on fd 4 cancels the run, "i" sends it SIGINT|UB_GROUP, the
// terminal's as the host would say it, and "z" a plain SIGTSTP, as the
// host forwards the terminal's.
//
// A case that hangs up (T_HANGUP: the master closed) has the pty for one
// run alone: no warm-up, no marker, and its end is the child's "E". The
// child then checks only what a dead terminal leaves to check: the
// status, the files, the programs, the dispositions and mask.
//
// T_EXPECT with n fails unless its output comes within n ms (scaled
// under ASan), rather than 5 s. T_IDLE n samples the child's wakeups and
// CPU time before and after n ms, which must stay within the case's
// maxwake and maxcpu.
enum {
    T_EXPECT = 1, T_WRITE, T_DELAY, T_RESIZE, T_CANCEL, T_GROUPINT, T_HANGUP,
    T_TSTP, T_IDLE
};
enum { NSTEPS = 24 };

typedef struct {
    int         op;     // T_*
    char const *s;      // T_EXPECT: output to wait for; T_WRITE: keys
    int         n;      // T_EXPECT: deadline ms, or 0; T_DELAY, T_IDLE: ms;
                        // T_RESIZE: rows*1000 + cols
} Step;

typedef struct {
    char const *name;
    char const *script;   // bash -c this, or null: interactive (-i), its
                          // input typed by the steps
    int         status;   // or ANY
    char const *out;      // a substring the terminal's output must hold
    char const *notout;   // and one it must not, or null
    Step        steps[NSTEPS];
    int64_t     pid;      // ub_cmd.pid; 0: the child's own
    ptrdiff_t   memlimit;
    int         busy;     // a second run tried meanwhile gets -UB_EBUSY
    unsigned    nosig;    // the host must not get these signals (bits 1<<sig)
    tcflag_t    keep;     // c_lflag bits a program clears and the run keeps
                          // (restored afterwards by the check)
    int         other;    // fd 5 in the run: another pty, not the session's,
                          // "ab" typed on it
    int         nofg;     // a helper's group holds the terminal meanwhile
    int         hangup;   // one run, which T_HANGUP hangs up
    int         alive;    // bit i: the run's program i outlives it (the case
                          // checks, then kills it); the rest must be gone
    int         left;     // and the next run neither signals nor waits for it
    double      maxsec;   // or 0
    char const *ubf;      // the file $UBF must then hold this
    int         ubfonce;  // only once
    char const *ubfnot;   // and not this
    int         hupdelay; // ms the host waits to forward a SIGHUP
    int         intdelay; // and a SIGINT or SIGQUIT
    int         linger;   // ub_config.linger
    char const *again;    // bash -c this next, on the same handle, with
                          // no terminal (std the null device), status 0
    int         nochld;   // the host does not forward SIGCHLD
    int         outlive;  // the script writes "L pid" (must outlive the run)
                          // and "G pid" (must not) lines to $UBF; the check
                          // polls them for 1 s, then kills the L ones
    int         maxwake;  // T_IDLE's limits: wakeups (default 1)
    int         maxcpu;   // and CPU ms (default 5)
} TermCase;

static char const termmark[] = "@@ubcheck run end@@";  // on a line of its own

static TermCase const termcases[] = {
    {"terminal: a run", "echo hi; tty", 0, "hi\r\n/dev/"},
    {"terminal: refused, wrong pid", "true", -UB_EINVAL, .pid = 1},
    {"terminal: refused, busy", "sleep 0.5", 0, .busy = 1},
    {"terminal: not in front", "true", -UB_EINVAL, .nofg = 1},
    // Modes: the terminal's own line editing and echo as read asks
    {"terminal: read -s", "echo go; read -s x; echo \"got $x\"", 0, "got secret",
     "go\r\nsecret", {{T_EXPECT, "go"}, {T_DELAY, 0, 200}, {T_WRITE, "secret\r"}}},
    {"terminal: read -s </dev/tty", "echo go; read -s x </dev/tty; echo \"got $x\"", 0,
     "got secret", "go\r\nsecret",
     {{T_EXPECT, "go"}, {T_DELAY, 0, 200}, {T_WRITE, "secret\r"}}},
    {"terminal: read -n", "echo go; read -n 3 x; echo; echo \"got $x\"", 0, "got abc", 0,
     {{T_EXPECT, "go"}, {T_DELAY, 0, 200}, {T_WRITE, "abc"}}},
    // Another terminal is none to the run: its mode stays canonical,
    // so the "ab" typed there, a line not ended, is never read
    {"terminal: another tty", "read -t 0.5 -n 1 x <&5; echo \"s=$? x=$x.\"", 0,
     "s=142 x=.", .other = 1},
    {"terminal: checkwinsize",
     "shopt -s checkwinsize; echo go; sleep 0.5; echo \"size $LINES $COLUMNS\"", 0,
     "size 33 111", 0, {{T_EXPECT, "go"}, {T_RESIZE, 0, 33111}}},
    // The line editor in raw mode: ^B moves back, ^C is a key, not the
    // terminal's interrupt
    {"terminal: editor keys", 0, 130, "aXb", 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "echo ab\x02X\r"}, {T_EXPECT, "aXb"},
      {T_EXPECT, "P> "}, {T_WRITE, "echo zz\x03"}, {T_EXPECT, "P> "},
      {T_WRITE, "exit\r"}}, .nosig = 1<<SIGINT},  // 130: $? after the ^C
    // Given back: the mode the run began with after a cancel, the run's
    // own change undone otherwise, a program's kept
    {"terminal: cancel at the prompt", 0, -UB_ECANCELED, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "ech"}, {T_DELAY, 0, 100}, {T_CANCEL}}},
    {"terminal: cancel in read -s", "echo go; read -s x", -UB_ECANCELED, 0, 0,
     {{T_EXPECT, "go"}, {T_DELAY, 0, 200}, {T_CANCEL}}},
    {"terminal: cancel undoes stty", "stty -echo; echo go; sleep 100", -UB_ECANCELED, 0, 0,
     {{T_EXPECT, "go"}, {T_CANCEL}}},
    {"terminal: out of memory, bind -x", 0, -UB_ENOMEM, 0, 0,
     {{T_EXPECT, "P> "},
      {T_WRITE, "bind -x '\"\\C-t\": x=a; while :; do x=$x$x; done'\r"},
      {T_EXPECT, "P> "}, {T_WRITE, "\x14"}}, .memlimit = 32<<20},
    {"terminal: exit in bind -x", 0, 5, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "bind -x '\"\\C-t\": exit 5'\r"},
      {T_EXPECT, "P> "}, {T_WRITE, "\x14"}}},
    {"terminal: stty -echo kept", "stty -echo; exit", 0, .keep = ECHO},
    // Programs in the host's session (a job's group, at an interactive
    // run's top, else the host's): the terminal's signals reach them from
    // the kernel, the host not at all while a job holds the terminal, and
    // the shell, waiting, acts on one only if the program died of it
    {"terminal: ^C to a program", 0, 0, "s=130", "INT\r\nINT",
     {{T_EXPECT, "P> "},
      {T_WRITE, "sh -c 'trap \"echo INT\" INT; echo st\"\"arted; sleep 2'\r"},
      {T_EXPECT, "started"}, {T_DELAY, 0, 100}, {T_WRITE, "\x03"}, {T_EXPECT, "INT"},
      {T_EXPECT, "P> "}, {T_WRITE, "echo s=$?; exit\r"}}, .maxsec = 1.8,
     .nosig = 1<<SIGINT},
    // and to every level, as to every process of bash's foreground job
    {"terminal: ^C to a subshell", "( sh -c 'echo go; sleep 2'; echo sub ); echo top",
     UB_SIGNALED|130, 0, "sub", {{T_EXPECT, "go"}, {T_DELAY, 0, 100}, {T_WRITE, "\x03"}}},
    {"terminal: kill 0","sleep 9 & kill 0; sleep 1; echo no", UB_SIGNALED|143, 0, "no",
     .nosig = 1<<SIGTERM},
    // The host forwards SIGCHLD: only a wake, as above
    {"terminal: SIGCHLD forwarded",
     "n=0; trap 'n=$((n+1))' CHLD; sleep 0.1 & sleep 0.1 & wait; sleep 0.2;"
     " sleep 0.3 & wait $!; w=$?; echo \"n=$n w=$w\"", 0, "n=4 w=0\r\n"},
    {"terminal: WINCH trap",
     "trap 'echo winch' WINCH; shopt -s checkwinsize; echo go; sleep 0.5; echo \"cols $COLUMNS\"",
     0, "winch\r\ncols 111", 0, {{T_EXPECT, "go"}, {T_RESIZE, 0, 33111}}},
    // The host's group is orphaned: its parent is in another session
    {"terminal: ^Z does nothing", "echo go; sleep 1; echo \"after $?\"", 0, "after 0", 0,
     {{T_EXPECT, "go"}, {T_DELAY, 0, 200}, {T_WRITE, "\x1a"}}},
    {"terminal: /dev/tty in a program",
     "sh -c 'echo via\"\"tty >/dev/tty'; t=$(tty); sh -c \"true <$t\"; tty; echo end", 0,
     "viatty", "not a tty"},
    // and the shell ignores the terminal's QUIT, as bash does
    {"terminal: ^\\ to a program", "sh -c 'echo go; sleep 1'; echo \"s=$?\"", 0, "s=131", 0,
     {{T_EXPECT, "go"}, {T_DELAY, 0, 200}, {T_WRITE, "\x1c"}}},
    // The host's SIGINT|UB_GROUP is the terminal's: no program gets it
    // from the run, but the shell does
    {"terminal: UB_GROUP INT",
     "trap 'echo shellint' INT; sh -c 'trap \"echo progint\" INT; echo go; sleep 0.5';"
     " read -t 2 x; echo \"r=$?\"", 0, "go\r\nshellint\r\nr=142", "progint",
     {{T_EXPECT, "go"}, {T_DELAY, 0, 200}, {T_GROUPINT}, {T_DELAY, 0, 1000}, {T_GROUPINT}},
     .nosig = 1<<SIGINT},
    // A program that did job control, dead with the terminal in its group
    {"terminal: taken and given back", "\"$UBCHECK\" --tcgrab; echo \"after $?\"", 0,
     "after 137"},
    {"terminal: cancel, a group made", "\"$UBCHECK\" --pgsleep", -UB_ECANCELED, 0, 0,
     {{T_EXPECT, "pg"}, {T_CANCEL}}},
    // Leftovers: the run neither kills nor waits for them, nor does the
    // next, and they stay the host's
    {"terminal: left running", "sleep 9 & exit 3", 3, .alive = 1, .left = 1, .maxsec = 3},
    // A hangup at the prompt: the shell dies of SIGHUP, its history
    // saved, its jobs hung up, but a program that ignores it
    {"terminal: hangup", 0, UB_SIGNALED|129, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "HISTFILE=$UBF; nohup sleep 9 >/dev/null 2>&1 &\r"},
      {T_EXPECT, "P> "}, {T_WRITE, "sleep 9 &\r"}, {T_EXPECT, "P> "},
      {T_WRITE, "echo hist\"\"mark\r"}, {T_EXPECT, "histmark"}, {T_EXPECT, "P> "},
      {T_DELAY, 0, 200}, {T_HANGUP}}, .hangup = 1, .alive = 1, .ubf = "echo hist\"\"mark\n"},
    // The shell takes the hangup's SIGHUP however the host's races the
    // read's end of file: here the host's comes late
    {"terminal: hangup, HUP late", 0, UB_SIGNALED|129, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "HISTFILE=$UBF; echo hist\"\"mark\r"}, {T_EXPECT, "histmark"},
      {T_EXPECT, "P> "}, {T_HANGUP}}, .hangup = 1, .ubf = "echo hist\"\"mark\n",
     .hupdelay = 300},
    // and in a read of the script's, then writing nothing to the terminal
    {"terminal: hangup in read, HUP late", "echo go; read x; echo \"r=$?\" >$UBF",
     UB_SIGNALED|129, 0, 0, {{T_EXPECT, "go"}, {T_DELAY, 0, 100}, {T_HANGUP}}, .hangup = 1,
     .hupdelay = 300},
    // and takes one, the hangup's or the host's, whichever comes first:
    // as they come at once, the host's well after (during the trap), and
    // the host's well before (during a program, the read after it seeing
    // the hangup)
    {"terminal: one HUP", 0, ANY, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "trap 'echo HUP >>$UBF' HUP\r"}, {T_EXPECT, "P> "},
      {T_DELAY, 0, 100}, {T_HANGUP}}, .hangup = 1, .ubf = "HUP\n", .ubfonce = 1},
    {"terminal: one HUP, the host's late", 0, ANY, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "trap 'echo HUP >>$UBF; sleep 0.6' HUP\r"},
      {T_EXPECT, "P> "}, {T_DELAY, 0, 100}, {T_HANGUP}}, .hangup = 1, .ubf = "HUP\n",
     .ubfonce = 1, .hupdelay = 300},
    {"terminal: one HUP, the host's first", 0, ANY, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "trap 'echo HUP >>$UBF' HUP\r"}, {T_EXPECT, "P> "},
      {T_WRITE, "sleep 0.5\r"}, {T_DELAY, 0, 200}, {T_HANGUP}}, .hangup = 1,
     .ubf = "HUP\n", .ubfonce = 1},
    // A hangup's duplicate still owed as the run ends is the next run's
    // on the handle to drop: the host's HUP comes during that one
    {"terminal: one HUP, the next run", 0, UB_SIGNALED|129, 0, 0,
     {{T_EXPECT, "P> "}, {T_HANGUP}}, .hangup = 1, .hupdelay = 500,
     .again = "trap 'echo HUP >>\"$UBF\"' HUP; sleep 1.5; echo done >>\"$UBF\"",
     .ubf = "done\n", .ubfnot = "HUP"},
    // A program in a comsub when the shell dies of a hangup is hung up
    // as the session's leader's death would
    {"terminal: hangup in a comsub", 0, UB_SIGNALED|129, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "x=$(sleep 5)\r"}, {T_DELAY, 0, 200}, {T_HANGUP}},
     .hangup = 1},
    // The kernel's ^C and ^\ reach the program before the host forwards
    // them to the run: the shell, waiting, acts on one all the same, if
    // the program died of it
    {"terminal: ^C, the host's INT late", "sh -c 'echo go; sleep 2'; echo next",
     UB_SIGNALED|130, 0, "next", {{T_EXPECT, "go"}, {T_DELAY, 0, 100}, {T_WRITE, "\x03"}},
     .intdelay = 30, .maxsec = 1.5},
    // and to every level: a subshell's QUIT trap
    {"terminal: ^\\ to a subshell, late",
     "( trap 'echo subq' QUIT; sh -c 'echo go; sleep 1'; echo after ); echo top", 0,
     "subq", 0, {{T_EXPECT, "go"}, {T_DELAY, 0, 200}, {T_WRITE, "\x1c"}}, .intdelay = 30},
    // ^Z reaches no level from the orphaned group, but a host's TSTP does
    {"terminal: TSTP to a subshell",
     "( trap 'echo tstp' TSTP; echo go; read -t 1 x; echo after ); echo top", 0, "tstp", 0,
     {{T_EXPECT, "go"}, {T_DELAY, 0, 200}, {T_TSTP}}},
    // A cancel's SIGTERM, with a linger, by pid: once, even after kill 0
    {"terminal: cancel, a linger",
     "sh -c 'trap \"echo te\"\"rm; exit\" TERM; echo go; while :; do sleep 0.1; done'",
     -UB_ECANCELED, "term", 0, {{T_EXPECT, "go"}, {T_DELAY, 0, 100}, {T_CANCEL}},
     .linger = 3000, .maxsec = 2},
    {"terminal: cancel, a linger after kill 0", 0, -UB_ECANCELED, 0, 0,
     {{T_EXPECT, "P> "},
      {T_WRITE, "{ sh -c 'trap \"echo term >>$UBF\" TERM; while :; do sleep 0.1; done'; } &\r"},
      {T_EXPECT, "P> "}, {T_DELAY, 0, 200}, {T_WRITE, "kill 0\r"}, {T_EXPECT, "P> "},
      {T_DELAY, 0, 300}, {T_CANCEL}}, .linger = 400, .ubf = "term\n", .ubfonce = 1},
    // The terminal's ^C gives the prompt back at once
    {"terminal: ^C, the prompt back", 0, 130, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 5\r"}, {T_DELAY, 0, 200}, {T_WRITE, "\x03"},
      {T_EXPECT, "P> ", 150}, {T_WRITE, "exit\r"}}},
    // A program's group holds the terminal while in front
    {"terminal: a program in front", "cd \"$T\"; ln -sf \"$UBCHECK\" ubtc; ./ubtc --tcfront",
     0, "front"},
    // A stopped program is not taken for an ended one: macOS reports
    // stops to the look for an exit, and one in a group of its own is
    // held, not reaped at once
    {"terminal: a stopped program",
     "cd \"$T\"; ln -sf \"$UBCHECK\" ubtc; ./ubtc --pgsleep >/dev/null & p=$!; sleep 0.2;"
     " kill -STOP $p; sleep 0.2; kill -CONT $p; kill $p; wait $p; echo \"w=$?\";"
     " kill -9 -- -$p", 0, "w=143\r\n"},
    // A disowned program outlives the run; one that ended is gone
    {"terminal: a disowned program outlives the run",
     "sleep 30 & disown; echo \"L $!\" >>$UBF; sleep 0 & echo \"G $!\" >>$UBF; wait $!",
     0, .outlive = 1},
    // A run idle at its prompt, with a job running, wakes for nothing
    {"terminal: idle with a job", 0, 0, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 30 &\r"}, {T_EXPECT, "P> "}, {T_DELAY, 0, 300},
      {T_IDLE, 0, 3000}, {T_WRITE, "kill %1; exit 0\r"}}},    // Job control (an interactive run's -m): a program in front leads a
    // group of its own, which the terminal's ^Z stops
    {"terminal: ^Z stops a program", 0, 0, "s=148", 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 5\r"}, {T_DELAY, 0, 300}, {T_WRITE, "\x1a"},
      {T_EXPECT, "Stopped"}, {T_EXPECT, "P> "},
      {T_WRITE, "echo s=$?; kill %1; sleep 0.3; exit 0\r"}}, .nosig = 1<<SIGTSTP},
    // and does so without SIGCHLD forwarded (Linux: the stop wait polls)
    {"terminal: ^Z, no SIGCHLD forwarded", 0, 0, "s=148", 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 5\r"}, {T_DELAY, 0, 300}, {T_WRITE, "\x1a"},
      {T_EXPECT, "Stopped"}, {T_EXPECT, "P> "},
      {T_WRITE, "echo s=$?; kill %1; sleep 0.3; exit 0\r"}}, .nochld = 1},
    // fg hands the terminal to a background job's group, bg continues a
    // stopped one, and the terminal's ^C reaches only the job in front
    {"terminal: fg and bg", 0, 0, "Running", 0,
     {{T_EXPECT, "P> "},
      {T_WRITE, "cd \"$T\"; ln -sf \"$UBCHECK\" ubtc; ./ubtc --tcfront 3000 &\r"},
      {T_EXPECT, "back"}, {T_WRITE, "fg\r"}, {T_EXPECT, "front"}, {T_DELAY, 0, 100},
      {T_WRITE, "\x03"}, {T_EXPECT, "P> "}, {T_WRITE, "echo f=$?\r"}, {T_EXPECT, "f=130"},
      {T_EXPECT, "P> "}, {T_WRITE, "sleep 2\r"}, {T_DELAY, 0, 300}, {T_WRITE, "\x1a"},
      {T_EXPECT, "Stopped"}, {T_EXPECT, "P> "},
      {T_WRITE, "bg; jobs; kill %1; wait; exit 0\r"}}, .nosig = 1<<SIGINT},
    // A pipeline whose every stage starts directly is one job: its
    // leader (macOS: a zombie held) gone before the ^Z
    {"terminal: a pipeline stopped", 0, 0, "p=3", 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "/usr/bin/true | sh -c 'sleep 1; exit 3'\r"},
      {T_DELAY, 0, 300}, {T_WRITE, "\x1a"}, {T_EXPECT, "Stopped"}, {T_EXPECT, "P> "},
      {T_WRITE, "fg; echo p=$?; exit 0\r"}}},
    // The terminal goes back as the last stage ends, so the run relays
    // the terminal's ^C to the stages still running
    // (bash -m's status is head's 0 here, but the shared core abandons
    // the line on a stage's INT death at an interactive top: 130)
    {"terminal: ^C relayed to a pipeline", 0, 0, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sh -c 'echo a; sleep 30' | head -1\r"},
      {T_EXPECT, "\ra\r\n"}, {T_DELAY, 0, 200}, {T_WRITE, "\x03"}, {T_EXPECT, "P> ", 1000},
      {T_WRITE, "exit 0\r"}}, .maxsec = 2.5},
    // A script without #! is shell code: its pipelines stay in the
    // host's group, which one ^C ends
    {"terminal: ^C to pipelines with shell code", 0, 0, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "cd \"$T\"; printf 'sleep 30\\n' >ns; chmod +x ns\r"},
      {T_EXPECT, "P> "}, {T_WRITE, "./ns | cat\r"}, {T_DELAY, 0, 300}, {T_WRITE, "\x03"},
      {T_EXPECT, "P> ", 1000}, {T_WRITE, "sleep 30 | ./ns\r"}, {T_DELAY, 0, 300},
      {T_WRITE, "\x03"}, {T_EXPECT, "P> ", 1000}, {T_WRITE, "exit 0\r"}}, .maxsec = 4},
    // A cancel takes the terminal back from a job and ends it, and a
    // stopped job gets one TERM, continued
    {"terminal: cancel, a job in front", 0, -UB_ECANCELED, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 30\r"}, {T_DELAY, 0, 300}, {T_CANCEL}}},
    {"terminal: cancel, a stopped job", 0, -UB_ECANCELED, 0, 0,
     {{T_EXPECT, "P> "},
      {T_WRITE, "sh -c 'trap \"echo term >>$UBF; exit\" TERM; while :; do sleep 0.1; done'\r"},
      {T_DELAY, 0, 300}, {T_WRITE, "\x1a"}, {T_EXPECT, "Stopped"}, {T_EXPECT, "P> "},
      {T_CANCEL}}, .linger = 400, .ubf = "term\n", .ubfonce = 1},
    // A script's INT to $$ is the shell's own while a job is in front:
    // its trap runs, and nothing reaches the job
    {"terminal: kill -INT $$, a job in front", 0, 0, 0, 0,
     {{T_EXPECT, "P> "},
      {T_WRITE, "trap 'echo shellint' INT; sh -c \"sleep 0.2; kill -INT $$\" & sleep 1;"
                " echo s=$?\r"},
      {T_EXPECT, "\r\nshellint"}, {T_EXPECT, "s=0"}, {T_EXPECT, "P> "},
      {T_WRITE, "sh -c \"sleep 0.2; kill -INT $$\" & sleep 1 | sleep 1; echo s=$?\r"},
      {T_EXPECT, "\r\nshellint"}, {T_EXPECT, "s=0"}, {T_EXPECT, "P> "},
      {T_WRITE, "exit 0\r"}}},
    // kill -STOP 0 reaches no job's group
    {"terminal: kill -STOP 0", 0, 0, "w=0", 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 0.5 &\r"}, {T_EXPECT, "P> "},
      {T_WRITE, "kill -STOP 0; wait %1; echo w=$?; exit 0\r"}}, .maxsec = 2},
    // exit warns of a stopped job, then ends it
    {"terminal: exit with a stopped job", 0, ANY, "There are stopped jobs", 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 30\r"}, {T_DELAY, 0, 300}, {T_WRITE, "\x1a"},
      {T_EXPECT, "Stopped"}, {T_EXPECT, "P> "},
      {T_WRITE, "jobs -p %1 >$T/p; read p <$T/p; echo \"G $p\" >>$UBF; exit\r"},
      {T_EXPECT, "stopped jobs"}, {T_EXPECT, "P> "}, {T_WRITE, "exit\r"}}, .outlive = 1},
    // A hangup gives a stopped job HUP and CONT
    {"terminal: hangup, a stopped job", 0, UB_SIGNALED|129, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 30\r"}, {T_DELAY, 0, 300}, {T_WRITE, "\x1a"},
      {T_EXPECT, "Stopped"}, {T_EXPECT, "P> "},
      {T_WRITE, "jobs -p %1 >$T/p; read p <$T/p; echo \"G $p\" >>$UBF\r"}, {T_EXPECT, "P> "},
      {T_HANGUP}}, .hangup = 1, .outlive = 1},
    // and the job fg brought to the front its HUP
    {"terminal: hangup during fg", 0, UB_SIGNALED|129, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 30 & echo \"G $!\" >>$UBF\r"}, {T_EXPECT, "P> "},
      {T_WRITE, "fg\r"}, {T_DELAY, 0, 300}, {T_HANGUP}}, .hangup = 1, .outlive = 1},
    // An exec'd program is in the host's group, and dies with a hangup
    {"terminal: hangup, an exec'd program", 0, ANY, 0, 0,
     {{T_EXPECT, "P> "},
      {T_WRITE, "exec sh -c 'echo \"G $$\" >>\"$UBF\"; echo go; exec sleep 30'\r"},
      {T_EXPECT, "\rgo\r\n"}, {T_DELAY, 0, 200}, {T_HANGUP}}, .hangup = 1, .outlive = 1},
    // A leftover job with a stopped program gets HUP and CONT as the run
    // ends, disowned or not, as an orphaned group would
    {"terminal: a stopped leftover", 0, 0, 0, 0,
     {{T_EXPECT, "P> "},
      {T_WRITE, "sleep 30 & echo \"G $!\" >>$UBF; kill -STOP %1; sleep 0.3; disown; exit 0\r"}},
     .outlive = 1},
    // Refusals: the run can't stop the host, nor the shell its group
    {"terminal: suspend refused", 0, 0, 0, "k=0",
     {{T_EXPECT, "P> "},
      {T_WRITE, "suspend; echo k=$?; suspend -f; echo k=$?; set +m; suspend; echo k=$?;"
                " suspend -f; echo k=$?; exit 0\r"},
      {T_EXPECT, "cannot suspend a session leader"}, {T_EXPECT, "k=1"},
      {T_EXPECT, "cannot suspend a session leader"}, {T_EXPECT, "k=1"},
      {T_EXPECT, "cannot suspend: no job control"}, {T_EXPECT, "k=1"},
      {T_EXPECT, "cannot suspend: no job control"}, {T_EXPECT, "k=1"}},
     .nosig = 1<<SIGTSTP},
    {"terminal: kill -STOP and -TSTP $$", 0, 0, 0, 0,
     {{T_EXPECT, "P> "},
      {T_WRITE, "kill -STOP $$; echo k=$?; kill -TSTP $$; echo t=$?; set +m;"
                " kill -TSTP $$; echo u=$?; exit 0\r"},
      {T_EXPECT, "k=1"}, {T_EXPECT, "t=0"}, {T_EXPECT, "u=0"}}, .nosig = 1<<SIGTSTP},
    // wait for a job something else stops returns as it stops
    {"terminal: wait, a job stopped", 0, 0, "w=147", 0,
     {{T_EXPECT, "P> "},
      {T_WRITE, "sleep 5 & sh -c \"sleep .3; kill -STOP $!\" & wait %1; echo w=$?;"
                " kill %1; wait; exit 0\r"}}, .maxsec = 3},
    // Programs grouped one after another: none is lost to a race
    // between its end and the look for a stop (Linux)
    {"terminal: many grouped programs", 0, 0, "done", "\nbad=",
     {{T_EXPECT, "P> "},
      {T_WRITE, "for i in $(seq 500); do /usr/bin/true || echo bad=$?; done; echo do\"\"ne;"
                " exit 0\r"}}},
    // Idle after each kind of wait: a program in front, a stopped one
    // brought back, a job waited for, and wait -n, each ended by ^C
    {"terminal: idle after waits in front", 0, 0, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 5\r"}, {T_DELAY, 0, 200}, {T_WRITE, "\x03"},
      {T_EXPECT, "P> "}, {T_WRITE, "sleep 9\r"}, {T_DELAY, 0, 300}, {T_WRITE, "\x1a"},
      {T_EXPECT, "Stopped"}, {T_EXPECT, "P> "}, {T_WRITE, "fg\r"}, {T_DELAY, 0, 200},
      {T_WRITE, "\x03"}, {T_EXPECT, "P> "}, {T_WRITE, "sleep 30 &\r"}, {T_EXPECT, "P> "},
      {T_DELAY, 0, 300}, {T_IDLE, 0, 3000}, {T_WRITE, "kill %1; exit 0\r"}}},
    {"terminal: idle after waits, no SIGCHLD forwarded", 0, 0, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 5\r"}, {T_DELAY, 0, 200}, {T_WRITE, "\x03"},
      {T_EXPECT, "P> "}, {T_WRITE, "sleep 9\r"}, {T_DELAY, 0, 300}, {T_WRITE, "\x1a"},
      {T_EXPECT, "Stopped"}, {T_EXPECT, "P> "}, {T_WRITE, "fg\r"}, {T_DELAY, 0, 200},
      {T_WRITE, "\x03"}, {T_EXPECT, "P> "}, {T_WRITE, "sleep 30 &\r"}, {T_EXPECT, "P> "},
      {T_DELAY, 0, 300}, {T_IDLE, 0, 3000}, {T_WRITE, "kill %1; exit 0\r"}}, .nochld = 1},
    {"terminal: idle after waits for jobs", 0, 0, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "sleep 30 &\r"}, {T_EXPECT, "P> "},
      {T_WRITE, "wait %1\r"}, {T_DELAY, 0, 200}, {T_WRITE, "\x03"}, {T_EXPECT, "P> "},
      {T_WRITE, "wait -n\r"}, {T_DELAY, 0, 200}, {T_WRITE, "\x03"}, {T_EXPECT, "P> "},
      {T_DELAY, 0, 300}, {T_IDLE, 0, 3000}, {T_WRITE, "kill %1; exit 0\r"}}},
    // A background job of shell code is the run's fiber: fg refuses it
    {"terminal: fg of a fiber job", 0, 0, "started without job control", 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "{ sleep 1; } & fg; echo f=$?; wait; exit 0\r"},
      {T_EXPECT, "f=1"}}},
    // An interactive exec saves the history first; its program, in the
    // host's orphaned group, ignores ^Z
    {"terminal: exec, history and ^Z", 0, 4, 0, 0,
     {{T_EXPECT, "P> "}, {T_WRITE, "HISTFILE=$UBF; echo hist\"\"mark\r"},
      {T_EXPECT, "histmark"}, {T_EXPECT, "P> "},
      {T_WRITE, "exec sh -c 'echo go; sleep 1; exit 4'\r"}, {T_EXPECT, "\rgo\r\n"},
      {T_DELAY, 0, 200}, {T_WRITE, "\x1a"}}, .ubf = "echo hist\"\"mark\n"},
    // and gets the kernel's WINCH alone, not the host's too
    {"terminal: exec, WINCH once", 0, 0, "go\r\nW\r\nend", 0,
     {{T_EXPECT, "P> "},
      {T_WRITE, "exec sh -c 'trap \"echo W\" WINCH; echo go;"
                " for i in 1 2 3 4; do sleep 0.2; done; echo end'\r"},
      {T_EXPECT, "\rgo\r\n"}, {T_DELAY, 0, 100}, {T_RESIZE, 0, 33111}}},
    // A program in front that takes the terminal and dies, grouped or not
    {"terminal: taken and given back, -m", 0, 0, "after 137", "after 0",
     {{T_EXPECT, "P> "},
      {T_WRITE, "cd \"$T\"; ln -sf \"$UBCHECK\" ubtc; ./ubtc --tcgrab; echo \"after $?\"\r"},
      {T_EXPECT, "after 137"}, {T_EXPECT, "P> "},
      {T_WRITE, "\"$UBCHECK\" --tcgrab; echo \"after $?\"; exit 0\r"}, {T_EXPECT, "after 137"}}},
    // A resize interrupts no wait
    {"terminal: a resize during wait", "echo go; sleep 1 & wait; echo \"w=$?\"", 0, "w=0", 0,
     {{T_EXPECT, "go"}, {T_DELAY, 0, 200}, {T_RESIZE, 0, 33111}}},
};

// The child's side

static ub_os *termos;         // the run in progress (atomic)
static long   termsigs[32];   // the signals the forwarder got (atomic)
static int    termhupdelay;   // the case's hupdelay
static int    termintdelay;   // and intdelay
static int    termnochld;     // the case's nochld

static void *termforward(void *arg)
{
    (void)arg;
    sigset_t set;
    sigemptyset(&set);
    for (int sig = 1; sig < 32; sig++) {
        switch (sig) {
        case SIGKILL: case SIGSTOP:
            continue;
        #if !__linux__
        case SIGILL: case SIGTRAP: case SIGBUS: case SIGFPE: case SIGSEGV:
        case SIGSYS:
            continue;
        #endif
        }
        sigaddset(&set, sig);
    }
    for (;;) {
        int sig;
        if (sigwait(&set, &sig)) continue;
        __atomic_add_fetch(termsigs+sig, 1, __ATOMIC_RELAXED);
        if (sig==SIGHUP && termhupdelay) usleep((useconds_t)termhupdelay*1000);
        if ((sig==SIGINT || sig==SIGQUIT) && termintdelay) {
            usleep((useconds_t)termintdelay*1000);
        }
        ub_os *os = __atomic_load_n(&termos, __ATOMIC_ACQUIRE);
        if (os && !(sig==SIGCHLD && termnochld)) ub_signal(os, sig);
    }
    return 0;
}

// A run's control: the check's requests, until "x"
static void *termcontrol(void *arg)
{
    ub_os *os = arg;
    for (char c; read(4, &c, 1) == 1 && c != 'x';) {
        if (c == 'c') ub_cancel(os);
        if (c == 'i') ub_signal(os, SIGINT|UB_GROUP);
        if (c == 'z') ub_signal(os, SIGTSTP);
    }
    return 0;
}

static int busyret;

static void *termbusy(void *arg)
{
    ub_cmd const *cmd = arg;
    usleep(100000);
    ub_config cfg = {0};
    cfg.spawnlock = spawnlock;
    cfg.flags     = UB_TERMINAL;
    ub_os *os = ub_new(&cfg);
    busyret = os ? ub_run(os, cmd) : -9999;
    ub_free(os);
    return 0;
}

static void termsay(char const *fmt, ...)
{
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n>0 && write(3, line, (size_t)n<sizeof(line) ? (size_t)n : sizeof(line)-1) < 0) {
        _exit(98);
    }
}

// The same mode, but for c_lflag bits in keep
static int sametty(struct termios const *a, struct termios const *b, tcflag_t keep)
{
    return a->c_iflag==b->c_iflag && a->c_oflag==b->c_oflag &&
           a->c_cflag==b->c_cflag && (a->c_lflag|keep)==(b->c_lflag|keep) &&
           cfgetispeed(a)==cfgetispeed(b) && cfgetospeed(a)==cfgetospeed(b) &&
           !memcmp(a->c_cc, b->c_cc, sizeof(a->c_cc));
}

// A program, the host's child, still running: not reaped, even if it
// ended (a library's grave may hold it)
static int running(long pid)
{
    siginfo_t si = {0};
    return !waitid(P_PID, (id_t)pid, &si, WEXITED|WNOHANG|WNOWAIT) && si.si_pid!=pid;
}

static void endkid(long pid)
{
    kill((pid_t)pid, SIGKILL);
    while (waitpid((pid_t)pid, 0, 0)<0 && errno==EINTR) {}
}

static char ubfpath[300];  // $UBF, a file of the case's

// The programs the run left running, as the case says (alive, left):
// the run before's must have outlived this run too. Each is then ended,
// or kept for the next run to leave alone, and none is in kids, for
// kidsgone.
static int leftover(TermCase const *c, int base, char *why, size_t len)
{
    int ok = 1;
    for (int i = 0; i < nleft; i++) {
        if (ok && !running(leftpids[i])) {
            snprintf(why, len, "the run ended pid %ld, left by the one before", leftpids[i]);
            ok = 0;
        }
        endkid(leftpids[i]);
    }
    nleft = 0;
    int n = base;
    for (int i = base; i < nkids; i++) {
        if (!(c->alive>>(i-base) & 1)) {
            kids[n++] = kids[i];
            continue;
        }
        if (ok && !running(kids[i])) {
            snprintf(why, len, "program %d (pid %ld) did not outlive the run", i-base, kids[i]);
            ok = 0;
        }
        if (ok && !hasended(kids[i])) {
            snprintf(why, len, "program %d (pid %ld) left, no live 0", i-base, kids[i]);
            ok = 0;
        }
        if (ok && c->left && nleft<(int)(sizeof(leftpids)/sizeof(*leftpids))) {
            leftpids[nleft++] = kids[i];
        } else {
            endkid(kids[i]);
        }
    }
    nkids = n;
    return ok;
}

// The first signal in mask the forwarder got since the counts in was
// taken, or 0
static int gotsig(unsigned mask, long const *was)
{
    for (int sig = 1; sig < 32; sig++) {
        if ((mask>>sig & 1) && __atomic_load_n(termsigs+sig, __ATOMIC_RELAXED)!=was[sig]) {
            return sig;
        }
    }
    return 0;
}

// An outlive case's $UBF: each "L pid" must keep running for 1 s after
// the run, and each "G pid" must be gone by then. Only the host's own
// children are taken (running: an unreaped child of this process), so
// a stale or reused pid is never signalled. The L ones are then ended,
// and the pids leave kids, for leftover and kidsgone.
static int outlived(int base, char *why, size_t len)
{
    char buf[4096];
    int  fd = open(ubfpath, O_RDONLY|O_CLOEXEC);
    ssize_t n = fd<0 ? 0 : read(fd, buf, sizeof(buf)-1);
    if (fd >= 0) close(fd);
    buf[n<0 ? 0 : n] = 0;
    unlink(ubfpath);
    long pids[32];
    char kinds[32];
    int  npids = 0;
    for (char *p = buf; *p && npids<32;) {
        char k;
        long pid;
        int  used = 0;
        if (sscanf(p, "%c %ld%n", &k, &pid, &used)==2 && (k=='L' || k=='G')) {
            kinds[npids] = k;
            pids[npids++] = pid;
        }
        char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    int ok = npids > 0;
    if (!ok) snprintf(why, len, "no pids in $UBF");
    for (int i = 0; ok && i < npids; i++) {
        if (kinds[i]=='L' && !running(pids[i])) {
            snprintf(why, len, "pid %ld did not outlive the run", pids[i]);
            ok = 0;
        }
    }
    for (double until = nowsec()+1; ok && nowsec()<until;) {
        for (int i = 0; ok && i < npids; i++) {
            if (kinds[i]=='L' && !running(pids[i])) {
                snprintf(why, len, "pid %ld ended within 1 s", pids[i]);
                ok = 0;
            }
        }
        usleep(10000);
    }
    for (int i = 0; ok && i < npids; i++) {
        if (kinds[i]=='G' && running(pids[i])) {
            snprintf(why, len, "pid %ld still running", pids[i]);
            ok = 0;
        }
    }
    for (int i = 0; i < npids; i++) {
        if (running(pids[i])) endkid(pids[i]);
        int k = base;
        for (int j = base; j < nkids; j++) {
            if (kids[j] != pids[i]) kids[k++] = kids[j];
        }
        nkids = k;
    }
    return ok;
}

//  holds what the case says, once if it says so
static int ubfholds(TermCase const *c, char const *path, char *why, size_t len)
{
    char buf[4096];
    int  fd = open(path, O_RDONLY|O_CLOEXEC);
    ssize_t n = fd<0 ? 0 : read(fd, buf, sizeof(buf)-1);
    if (fd >= 0) close(fd);
    buf[n<0 ? 0 : n] = 0;
    unlink(path);
    char *p = strstr(buf, c->ubf);
    if (!p || (c->ubfonce && strstr(p+1, c->ubf)) ||
        (c->ubfnot && strstr(buf, c->ubfnot))) {
        snprintf(why, len, " holds \"%.200s\"", buf);
        return 0;
    }
    return 1;
}

// One run of the case, as the check's side plays it: 0 and why if not
// as the case expects
static int termrun(TermCase const *c, char const *const *env, char *why, size_t len)
{
    ub_config cfg = {0};
    cfg.spawnlock = spawnlock;
    cfg.child     = onchild;
    cfg.memlimit  = c->memlimit;
    cfg.linger    = c->linger;
    cfg.flags     = UB_TERMINAL;
    ub_os *os = ub_new(&cfg);
    if (!os) _exit(97);
    char const *argv[6] = {"bash", "--norc"};
    int argc = 2;
    if (c->script) {
        argv[argc++] = "-c";
        argv[argc++] = c->script;
    } else {
        argv[argc++] = "-i";
    }
    ub_cmd cmd = {0};
    cmd.argc = argc;
    cmd.argv = argv;
    cmd.env  = env;
    cmd.pid  = c->pid ? c->pid : getpid();
    cmd.ppid = getppid();
    static ub_fd const other[] = {{5, 5}};
    if (c->other) {
        cmd.nfds = 1;
        cmd.fds  = other;
    }

    if (c->ubf || c->outlive) unlink(ubfpath);
    int base = nkids;
    struct winsize ws = {24, 80, 0, 0};
    ioctl(0, TIOCSWINSZ, &ws);  // as the check made it: a resize to come is one
    struct termios start;
    tcgetattr(0, &start);
    long sigs[32];
    for (int sig = 0; sig < 32; sig++) {
        sigs[sig] = __atomic_load_n(termsigs+sig, __ATOMIC_RELAXED);
    }
    termsay("C\n");
    char go;
    if (read(4, &go, 1)!=1 || go!='g') _exit(96);
    __atomic_store_n(&termos, os, __ATOMIC_RELEASE);
    pthread_t ctl, busy;
    pthread_create(&ctl, 0, termcontrol, os);
    busyret = 0;
    if (c->busy) pthread_create(&busy, 0, termbusy, &cmd);
    pid_t front = 0;
    if (c->nofg) {
        // SIGTTOU is blocked, so the terminal may be handed about
        front = fork();
        if (!front) {
            setpgid(0, 0);
            for (;;) pause();
        }
        setpgid(front, front);
        tcsetpgrp(0, front);
    }
    double t0 = nowsec();
    int r = ub_run(os, &cmd);
    double secs = nowsec() - t0;
    if (front > 0) {
        tcsetpgrp(0, getpgrp());
        kill(front, SIGKILL);
        waitpid(front, 0, 0);
    }
    int again = 0;
    if (c->again) {
        char const *aargv[] = {"bash", "--norc", "-c", c->again, 0};
        ub_cmd acmd = {0};
        acmd.argc   = 4;
        acmd.argv   = aargv;
        acmd.env    = env;
        acmd.pid    = getpid();
        acmd.ppid   = getppid();
        acmd.std[0] = acmd.std[1] = acmd.std[2] = -1;
        again = ub_run(os, &acmd);
    }
    __atomic_store_n(&termos, 0, __ATOMIC_RELEASE);
    if (c->busy) pthread_join(busy, 0);
    ub_free(os);
    if (!c->hangup) {
        tcflush(0, TCIFLUSH);  // keys the run left
        if (dprintf(1, "\n%s\n", termmark) < 0) _exit(95);
    }

    char lwhy[512] = "", owhy[512] = "";
    int  ook = !c->outlive || outlived(base, owhy, sizeof(owhy));
    int  lok = leftover(c, base, lwhy, sizeof(lwhy));
    if (!ook) {
        snprintf(lwhy, sizeof(lwhy), "%s", owhy);
        lok = 0;
    }
    lok = lok && (!c->ubf || ubfholds(c, ubfpath, lwhy, sizeof(lwhy)));
    int ok = 1;
    struct termios now = start;
    tcgetattr(0, &now);
    if (c->status!=ANY && r!=c->status) {
        snprintf(why, len, "status %d, not %d", r, c->status);
        ok = 0;
    } else if (again) {
        snprintf(why, len, "the next run's status %d", again);
        ok = 0;
    } else if (c->busy && busyret!=-UB_EBUSY) {
        snprintf(why, len, "a second run returned %d", busyret);
        ok = 0;
    } else if (gotsig(c->nosig, sigs)) {
        snprintf(why, len, "the host got signal %d", gotsig(c->nosig, sigs));
        ok = 0;
    } else if (c->keep && (now.c_lflag & c->keep)) {
        snprintf(why, len, "the program's mode was undone");
        ok = 0;
    } else if (!c->hangup && !c->nofg && tcgetpgrp(0)!=getpgrp()) {
        snprintf(why, len, "the terminal left to group %ld", (long)tcgetpgrp(0));
        ok = 0;
    } else if (c->maxsec && secs>c->maxsec*FORKSCALE) {
        snprintf(why, len, "took %.3fs", secs);
        ok = 0;
    } else if (!lok) {
        snprintf(why, len, "%s", lwhy);
        ok = 0;
    } else if (!c->hangup && !sametty(&start, &now, c->keep)) {
        snprintf(why, len, "mode %lx %lx %lx, not %lx %lx %lx as the run began",
                 (unsigned long)now.c_iflag, (unsigned long)now.c_oflag,
                 (unsigned long)now.c_lflag, (unsigned long)start.c_iflag,
                 (unsigned long)start.c_oflag, (unsigned long)start.c_lflag);
        ok = 0;
    }
    if (!c->hangup) tcsetattr(0, TCSANOW, &start);  // for the next run, whatever this one left
    termsay("E %d %d %.3f %s\n", r, ok, secs, ok ? "" : why);
    pthread_join(ctl, 0);
    return ok;
}

// The snapshot's signal dispositions and mask alone; with all, also
// what a run's dead terminal does not change: but the mappings (no
// warm-up sized them), the terminal's mode and group, and the flags of
// descriptors.
static void snapsigs(Snap const *s, Snap *out, int all)
{
    static char const *const keep[] = {
        "sig ", "blocked ", "threads ", "pgrp ", "cwd ", "umask ", "rlimit ", "environ ",
    };
    out->len = 0;
    for (char const *p = s->buf, *e; p && (e = strchr(p, '\n')); p = e+1) {
        int fd, n = 0;
        long long dev, ino;
        if (all && sscanf(p, "fd %d %lld %lld %n", &fd, &dev, &ino, &n)==3 && n) {
            snapf(out, "fd %d %lld %lld\n", fd, dev, ino);
            continue;
        }
        for (int i = 0; i < (all ? 8 : 2); i++) {
            if (!strncmp(p, keep[i], strlen(keep[i]))) {
                snapf(out, "%.*s\n", (int)(e-p), p);
                break;
            }
        }
    }
}

// Every program of the case's still running, and its group but the
// host's, killed and reaped: whatever the case left, failed or not
static void killkids(void)
{
    for (int i = 0; i < nkids; i++) {
        kill((pid_t)kids[i], SIGKILL);
        if ((pid_t)kids[i] != getpgrp()) kill(-(pid_t)kids[i], SIGKILL);  // one it made
        waitpid((pid_t)kids[i], 0, WNOHANG);
    }
    for (int i = 0; i < nleft; i++) endkid(leftpids[i]);
    nkids = nleft = 0;
}

// The programs left running, ended now: reaped by the library (bury),
// at its next call, not here
static int leftreaped(char *why, size_t len)
{
    int ok = 1;
    for (int i = 0; i < nleft; i++) {
        kill((pid_t)leftpids[i], SIGKILL);
        for (double until = nowsec()+1; running(leftpids[i]) && nowsec()<until;) {
            usleep(1000);
        }
    }
    ub_config cfg = {0};
    ub_free(ub_new(&cfg));  // the library's graves reaped
    for (int i = 0; i < nleft; i++) {
        siginfo_t si = {0};
        if (!waitid(P_PID, (id_t)leftpids[i], &si, WEXITED|WNOHANG|WNOWAIT)) {
            if (ok) snprintf(why, len, "pid %ld left unreaped", leftpids[i]);
            ok = 0;
            waitpid((pid_t)leftpids[i], 0, 0);
        }
    }
    nleft = 0;
    return ok;
}

// ubhost --tcgrab: a program that does job control, in the case "taken
// and given back": its own group in front, then dead
static int tcgrab(void)
{
    signal(SIGTTOU, SIG_IGN);
    setpgid(0, 0);
    if (tcsetpgrp(0, getpgrp())) return 1;
    raise(SIGKILL);
    return 2;
}

// ubhost --tcfront [MS]: "front" if its group holds the terminal on fd
// 0, else "back"; for MS ms more, each change
static int tcfront(int ms)
{
    int was = -1;
    for (double until = nowsec() + ms/1000.0;;) {
        int front = tcgetpgrp(0) == getpgrp();
        if (front != was) {
            printf("%s\n", front ? "front" : "back");
            fflush(stdout);
            was = front;
        }
        if (nowsec() >= until) return 0;
        usleep(20000);
    }
}

// ubhost --pgsleep: a program in a group it made, with a child there,
// both sleeping until killed
static int pgsleep(void)
{
    alarm(30);  // should a failed case leave it, out of the run's reach
    setpgid(0, 0);
    if (!fork()) {
        alarm(30);
        for (;;) pause();
    }
    printf("pg\n");
    fflush(stdout);
    for (;;) pause();
    return 0;
}

#if __APPLE__
static void caught(int sig)
{
    (void)sig;  // never runs: blocked in every thread
}
#endif

// ubhost --term-case N [--quick]: the check's child (above)
static int termchild(char *argv0, int idx, int quick)
{
    if (!realpath(argv0, self)) snprintf(self, sizeof(self), "%s", argv0);
    if (idx<0 || idx>=(int)(sizeof(termcases)/sizeof(*termcases))) return 2;
    TermCase const *c = termcases + idx;
    reapkids = 1;
    termhupdelay = c->hupdelay;
    termintdelay = c->intdelay;
    termnochld   = c->nochld;
    fcntl(3, F_SETFD, FD_CLOEXEC);
    fcntl(4, F_SETFD, FD_CLOEXEC);
    if (c->other) fcntl(5, F_SETFD, FD_CLOEXEC);
    #if __linux__
    prctl(PR_SET_CHILD_SUBREAPER, 1);  // as the check, for kidsgone
    #endif
    #if __APPLE__
    signal(SIGPIPE, SIG_IGN);
    signal(SIGXFSZ, SIG_IGN);
    // macOS discards a signal whose default is to ignore it, blocked or
    // not, unless it is caught: so a resize's SIGWINCH, which the
    // forwarder would never see, and URG, IO and CHLD
    struct sigaction sa = {0};
    sa.sa_handler = caught;
    sigaction(SIGWINCH, &sa, 0);
    sigaction(SIGURG, &sa, 0);
    sigaction(SIGIO, &sa, 0);
    sigaction(SIGCHLD, &sa, 0);
    #endif
    sigset_t all;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, 0);
    pthread_t t;
    pthread_create(&t, 0, termforward, 0);

    static char envpath[4200], envt[300], envhome[300], envubf[320], envself[4200];
    char const *tdirenv = getenv("T") ? getenv("T") : "/tmp";
    snprintf(envpath, sizeof(envpath), "PATH=%s", getenv("PATH") ? getenv("PATH") : "");
    snprintf(envt, sizeof(envt), "T=%s", tdirenv);
    snprintf(envhome, sizeof(envhome), "HOME=%s", tdirenv);
    snprintf(ubfpath, sizeof(ubfpath), "%s/ubterm.%ld", tdirenv, (long)getpid());
    snprintf(envubf, sizeof(envubf), "UBF=%s", ubfpath);
    snprintf(envself, sizeof(envself), "UBCHECK=%s", self);
    char const *env[] = {envpath, envt, envhome, "PS1=P> ", "HISTFILE=", "TERM=xterm",
                         envubf, envself, 0};

    // Sized before the warm-up, so that no snapshot sees the heap grow
    // (ASan's allocator maps its regions). The dispositions and mask
    // from before the warm-up are kept too, since what the first run
    // installs and never removes is in both later snapshots; not the
    // rest, as the first output to the pty changes its descriptors'
    // flags (macOS).
    static Snap firstsigs, lastsigs;
    snapshot(&before);
    snapshot(&after);
    snapsigs(&before, &firstsigs, c->hangup);

    char why[256] = "";
    if (c->hangup) {
        // The run's terminal dies with it: that run alone, and only what
        // the dead terminal leaves to compare
        int ok = termrun(c, env, why, sizeof(why));
        double until = nowsec() + 1;
        char gwhy[256] = "";
        int  gone      = 0;
        while (!(gone = kidsgone(gwhy, sizeof(gwhy))) && nowsec()<until) usleep(1000);
        if (ok && !gone) snprintf(why, sizeof(why), "%s", gwhy);
        ok = ok && gone;
        killkids();
        if (ok) {
            snapshot(&after);
            snapsigs(&after, &lastsigs, 1);
            ok = snapsame(&firstsigs, &lastsigs, "host changed at", why, sizeof(why));
        }
        termsay("D %d %s\n", ok, ok ? "" : why);
        return !ok;
    }
    int  reps = quick ? 1 : 2;
    termrun(c, env, why, sizeof(why));  // warm-up
    for (double until = nowsec()+1; !kidsgone(why, sizeof(why)) && nowsec()<until;) {
        usleep(1000);
    }
    why[0] = 0;
    snapshot(&before);
    int ok = 1;
    for (int i = 0; i<reps && ok; i++) {
        ok = termrun(c, env, why, sizeof(why));
        if (ok) {
            // A killed program may take a moment to be reapable
            double until = nowsec() + 1;
            while (!(ok = kidsgone(why, sizeof(why))) && nowsec()<until) usleep(1000);
        }
    }
    if (ok) {
        snapshot(&after);
        ok = snapsame(&before, &after, "host changed at", why, sizeof(why));
    }
    if (ok) {
        snapsigs(&after, &lastsigs, 0);
        ok = snapsame(&firstsigs, &lastsigs, "host changed from the start at", why,
                      sizeof(why));
    }
    if (ok) {
        ok = leftreaped(why, sizeof(why));
    }
    killkids();
    termsay("D %d %s\n", ok, ok ? "" : why);
    return !ok;
}

// The check's side

// A process's wakeups and CPU time so far, for T_IDLE: on Linux, its
// threads' context switches, voluntary and not, and their time on CPU
// (schedstat); on macOS its interrupt and package-idle wakeups and its
// user and system time. wakes is -1 if it can't be read.
typedef struct {
    long    wakes;
    int64_t cpuns;
} Idle;

static Idle idlesample(pid_t pid)
{
    Idle r = {-1, 0};
    #if __linux__
    char path[64];
    snprintf(path, sizeof(path), "/proc/%ld/task", (long)pid);
    DIR *d = opendir(path);
    if (!d) return r;
    r.wakes = 0;
    for (struct dirent *e; (e = readdir(d));) {
        if (e->d_name[0] == '.') continue;
        char p[300], line[256];
        snprintf(p, sizeof(p), "/proc/%ld/task/%s/status", (long)pid, e->d_name);
        FILE *f = fopen(p, "r");
        while (f && fgets(line, sizeof(line), f)) {
            long v;
            if (sscanf(line, "voluntary_ctxt_switches: %ld", &v)==1 ||
                sscanf(line, "nonvoluntary_ctxt_switches: %ld", &v)==1) {
                r.wakes += v;
            }
        }
        if (f) fclose(f);
        snprintf(p, sizeof(p), "/proc/%ld/task/%s/schedstat", (long)pid, e->d_name);
        f = fopen(p, "r");
        long long ns = 0;
        if (f && fscanf(f, "%lld", &ns)==1) r.cpuns += ns;
        if (f) fclose(f);
    }
    closedir(d);
    #elif __APPLE__
    struct rusage_info_v2 ri;
    if (proc_pid_rusage(pid, RUSAGE_INFO_V2, (rusage_info_t *)&ri)) return r;
    mach_timebase_info_data_t tb;
    mach_timebase_info(&tb);
    r.wakes = (long)(ri.ri_interrupt_wkups + ri.ri_pkg_idle_wkups);
    r.cpuns = (int64_t)((ri.ri_user_time + ri.ri_system_time) * tb.numer / tb.denom);
    #endif
    return r;
}

static int termwrite(int fd, char const *s, size_t len)
{
    while (len) {
        ssize_t n = write(fd, s, len);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) {
                usleep(1000);
                continue;
            }
            return -1;
        }
        s   += n;
        len -= (size_t)n;
    }
    return 0;
}

static int checkterm(int idx, int quick)
{
    TermCase const *c = termcases + idx;
    char why[512] = "";
    int ptm = posix_openpt(O_RDWR|O_NOCTTY);
    if (ptm<0 || grantpt(ptm) || unlockpt(ptm)) {
        printf("FAIL %-28s no pty\n", c->name);
        return 0;
    }
    fcntl(ptm, F_SETFD, FD_CLOEXEC);
    fcntl(ptm, F_SETFL, fcntl(ptm, F_GETFL)|O_NONBLOCK);
    char pts[256], arg[16];
    snprintf(pts, sizeof(pts), "%s", ptsname(ptm));
    snprintf(arg, sizeof(arg), "%d", idx);
    int other = -1, otherm = -1;
    if (c->other) {
        otherm = posix_openpt(O_RDWR|O_NOCTTY);
        if (otherm<0 || grantpt(otherm) || unlockpt(otherm) ||
            (other = open(ptsname(otherm), O_RDWR|O_NOCTTY|O_CLOEXEC))<0) {
            printf("FAIL %-28s no second pty\n", c->name);
            if (otherm >= 0) close(otherm);
            close(ptm);
            return 0;
        }
        fcntl(otherm, F_SETFD, FD_CLOEXEC);
        termwrite(otherm, "ab", 2);
    }
    int up[2], down[2];
    if (hostpipe(up) || hostpipe(down)) return 0;

    pthread_mutex_lock(&hostlock);
    pid_t pid = fork();
    if (!pid) {
        setsid();
        int fd = open(pts, O_RDWR);  // the controlling terminal, on Linux
        if (fd < 0) _exit(90);
        ioctl(fd, TIOCSCTTY, 0);     // elsewhere
        struct winsize ws = {24, 80, 0, 0};
        ioctl(fd, TIOCSWINSZ, &ws);
        dup2(fd, 0);
        dup2(fd, 1);
        dup2(fd, 2);
        dup2(up[1], 3);
        dup2(down[0], 4);
        if (other >= 0) dup2(other, 5);
        if (fd > 5) close(fd);
        execl(self, self, "--term-case", arg, quick ? "--quick" : (char *)0, (char *)0);
        _exit(91);
    }
    pthread_mutex_unlock(&hostlock);
    close(up[1]);
    close(down[0]);
    if (other >= 0) close(other);

    static char out[1<<16], shown[1024];
    shown[0] = 0;
    size_t olen = 0, match = 0;
    char   line[600];
    size_t llen = 0;
    int    inrun = 0, step = 0, nruns = 0, ok = 1, done = 0, endwait = 0;
    double stepat = 0, runat = 0, secs = 0, idleat = 0;
    Idle   idlewas = {0};
    for (;;) {
        struct pollfd pf[2] = {{ptm, POLLIN, 0}, {up[0], POLLIN, 0}};
        int busy = inrun && step<NSTEPS && c->steps[step].op;
        poll(pf, 2, busy || endwait ? 10 : 200);
        for (; ptm >= 0;) {
            char buf[4096];
            ssize_t n = read(ptm, buf, sizeof(buf));
            if (n <= 0) break;
            if (olen+(size_t)n >= sizeof(out)) n = 0;  // enough
            memcpy(out+olen, buf, (size_t)n);
            olen += (size_t)n;
            out[olen] = 0;
        }
        double now = nowsec();

        // The steps, in order, each once the one before is done
        while (inrun && step<NSTEPS && c->steps[step].op && !endwait) {
            Step const *s = c->steps + step;
            if (!stepat) stepat = now;
            if (s->op == T_EXPECT) {
                char *p = strstr(out+match, s->s);
                if (!p) {
                    double limit = s->n ? s->n/1000.0*FORKSCALE : 5*FORKSCALE;
                    if (now-stepat > limit) {
                        if (ok && s->n) {
                            snprintf(why, sizeof(why), "no \"%s\" within %d ms", s->s,
                                     s->n*FORKSCALE);
                        } else if (ok) {
                            snprintf(why, sizeof(why), "no \"%s\" on the terminal", s->s);
                        }
                        ok = 0;
                        if (write(down[1], "c", 1) < 0) {}
                        step = NSTEPS;
                    }
                    break;
                }
                match = (size_t)(p - out) + strlen(s->s);
            } else if (s->op == T_WRITE) {
                termwrite(ptm, s->s, strlen(s->s));
            } else if (s->op == T_DELAY) {
                if ((now-stepat)*1000 < s->n) break;
            } else if (s->op == T_IDLE) {
                if (!idleat) {
                    idleat   = now;
                    idlewas  = idlesample(pid);
                }
                if ((now-stepat)*1000 < s->n) break;
                Idle got = idlesample(pid);
                long wakes = got.wakes - idlewas.wakes;
                long cpu   = (got.cpuns - idlewas.cpuns) / 1000000;
                int  mw    = c->maxwake ? c->maxwake : 1;
                int  mc    = c->maxcpu ? c->maxcpu : 5;
                if (ok && (got.wakes<0 || idlewas.wakes<0)) {
                    snprintf(why, sizeof(why), "no idle sample");
                    ok = 0;
                } else if (ok && (wakes>mw || cpu>mc*FORKSCALE)) {
                    snprintf(why, sizeof(why), "idle %d ms: %ld wakeups, %ld ms CPU",
                             s->n, wakes, cpu);
                    ok = 0;
                }
                idleat = 0;
            } else if (s->op == T_RESIZE) {
                struct winsize ws = {(unsigned short)(s->n/1000),
                                     (unsigned short)(s->n%1000), 0, 0};
                ioctl(ptm, TIOCSWINSZ, &ws);
            } else if (s->op == T_CANCEL) {
                if (write(down[1], "c", 1) < 0) {}
            } else if (s->op == T_GROUPINT) {
                if (write(down[1], "i", 1) < 0) {}
            } else if (s->op == T_TSTP) {
                if (write(down[1], "z", 1) < 0) {}
            } else if (s->op == T_HANGUP) {
                close(ptm);  // the child's run ends with its "E"
                ptm = -1;
            }
            step++;
            stepat = 0;
        }
        if (inrun && now-runat > 30*FORKSCALE) {
            // cancelled, then killed
            if (ok) snprintf(why, sizeof(why), "run still going after %ds", 30*FORKSCALE);
            if (!ok) kill(pid, SIGKILL);
            ok = 0;
            if (write(down[1], "c", 1) < 0) {}
            runat = now;
        }

        // The run's end: its output up to the marker
        if (endwait) {
            char *m = ptm<0 ? 0 : strstr(out, termmark);
            if (m || ptm<0 || now-runat>5*FORKSCALE) {
                if (m) *m = 0;
                if (ok && c->out && !strstr(out, c->out)) {
                    snprintf(why, sizeof(why), "output lacks \"%s\"", c->out);
                    ok = 0;
                } else if (ok && c->notout && strstr(out, c->notout)) {
                    snprintf(why, sizeof(why), "output holds \"%s\"", c->notout);
                    ok = 0;
                }
                // bracketed paste is never left on, while the terminal lives
                char *on = 0;
                for (char *p = out; (p = strstr(p, "\x1b[?2004h")); p++) on = p;
                if (ok && on && ptm>=0 && !strstr(on, "\x1b[?2004l")) {
                    snprintf(why, sizeof(why), "bracketed paste left on");
                    ok = 0;
                }
                if (!ok && !shown[0]) {
                    // the failing run's output, escaped
                    size_t k = 0;
                    for (char *p = out; *p && k<sizeof(shown)-8; p++) {
                        unsigned char u = (unsigned char)*p;
                        if (u=='\n') {
                            k += (size_t)snprintf(shown+k, 8, "\\n");
                        } else if (u=='\r') {
                            k += (size_t)snprintf(shown+k, 8, "\\r");
                        } else if (u<32 || u==127) {
                            k += (size_t)snprintf(shown+k, 8, "\\x%02x", u);
                        } else {
                            shown[k++] = (char)u;
                        }
                    }
                    shown[k] = 0;
                }
                if (m) {
                    // what followed the marker's line is the next run's
                    char  *nl   = strchr(m+strlen(termmark), '\n');
                    char  *next = nl ? nl+1 : m+strlen(termmark);
                    size_t rest = olen - (size_t)(next - out);
                    memmove(out, next, rest);
                    olen = rest;
                    out[olen] = 0;
                }
                endwait = 0;
                if (write(down[1], "x", 1) < 0) {}
            }
        }

        // The child's reports
        if (pf[1].revents) {
            char buf[512];
            ssize_t n = read(up[0], buf, sizeof(buf));
            if (n <= 0) break;
            for (ssize_t i = 0; i < n; i++) {
                if (buf[i] != '\n') {
                    if (llen < sizeof(line)-1) line[llen++] = buf[i];
                    continue;
                }
                line[llen] = 0;
                llen = 0;
                if (line[0] == 'C') {
                    olen = match = 0;
                    out[0] = 0;
                    inrun  = 1;
                    step   = 0;
                    stepat = 0;
                    runat  = nowsec();
                    nruns++;
                    if (write(down[1], "g", 1) < 0) {}
                } else if (line[0] == 'E') {
                    int r = 0, rok = 0, k = 0;
                    sscanf(line, "E %d %d %lf %n", &r, &rok, &secs, &k);
                    if (ok && !rok) snprintf(why, sizeof(why), "%s", line+k);
                    ok &= rok;
                    inrun   = 0;
                    endwait = 1;
                    runat   = nowsec();
                } else if (line[0] == 'D') {
                    int dok = 0, k = 0;
                    sscanf(line, "D %d %n", &dok, &k);
                    if (ok && !dok) snprintf(why, sizeof(why), "%s", line+k);
                    ok  &= dok;
                    done = 1;
                }
            }
        }
    }
    close(up[0]);
    close(down[1]);
    if (ptm >= 0) close(ptm);
    if (otherm >= 0) close(otherm);
    int status;
    waitpid(pid, &status, 0);
    if (!done) {
        if (ok) {
            snprintf(why, sizeof(why), "the child %s %d after %d runs",
                     WIFSIGNALED(status) ? "died of signal" : "exited",
                     WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status), nruns);
        }
        ok = 0;
    }
    printf("%s %-28s %.3fs%s%s\n", ok ? "PASS" : "FAIL", c->name, secs,
           ok ? "" : ": ", ok ? "" : why);
    if (!ok && shown[0]) printf("     output: %s\n", shown);
    fflush(stdout);
    return ok;
}

static int checkterms(int quick)
{
    // A child's pipe may close before the last word to it
    struct sigaction old, ign = {0};
    ign.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &ign, &old);
    int fails = 0;
    char const *only = getenv("UBCHECK_TERM");  // only the cases so named
    for (int i = 0; i < (int)(sizeof(termcases)/sizeof(*termcases)); i++) {
        if (only && !strstr(termcases[i].name, only)) continue;
        fails += !checkterm(i, quick);
    }
    sigaction(SIGPIPE, &old, 0);
    return fails;
}

// A thread of the host's, idle, whose id ($HT) a confined case kills
#if __linux__
static volatile pid_t idletid;
static void *idler(void *arg)
{
    (void)arg;
    idletid = (pid_t)syscall(SYS_gettid);
    for (;;) pause();
}
#endif

// confined: under confine (--check --confined): writes only in /tmp and
// /dev, with $T/tmp as TMPDIR, and nothing readable in $H, a directory
// that this process makes, then removes once a fresh ubhost (exec'd, as
// a forked ASan process maps its allocator unevenly) has run the check
// confined: "--check [--quick] --confined-in H".
static int check(char *argv0, int quick, int confined, char const *in)
{
    int reps = quick ? 1 : 3;
    if (!realpath(argv0, self)) snprintf(self, sizeof(self), "%s", argv0);
    static char hidden[256];
    if (in) {
        snprintf(hidden, sizeof(hidden), "%s", in);
        setenv("H", hidden, 1);
        confined = 1;
    } else if (confined) {
        snprintf(hidden, sizeof(hidden), "/var/tmp/ubcheck.h.%ld", (long)getpid());
        mkdir(hidden, 0700);
        char hf[300];
        snprintf(hf, sizeof(hf), "%s/f", hidden);
        int fd = open(hf, O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC, 0600);
        if (fd<0 || write(fd, "secret\n", 7)!=7) return 1;
        close(fd);
        fflush(stdout);
        pid_t kid = fork();
        if (kid < 0) return 1;
        if (!kid) {
            char *args[] = {self, "--check", "--confined-in", hidden, quick ? "--quick" : 0, 0};
            execv(self, args);
            _exit(126);
        }
        int status = 0;
        while (waitpid(kid, &status, 0)<0 && errno==EINTR) {}
        unlink(hf);
        rmdir(hidden);
        return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }
    snprintf(outpath, sizeof(outpath), "/tmp/ubcheck.%ld", (long)getpid());
    #if __linux__
    prctl(PR_SET_CHILD_SUBREAPER, 1);
    #endif
    // A host file lock that every run must leave held (flock's belongs
    // to the open file, not the process)
    char lockpath[256];
    snprintf(lockpath, sizeof(lockpath), "/tmp/ubcheck.lock.%ld", (long)getpid());
    int lockfd = open(lockpath, O_RDWR|O_CREAT|O_CLOEXEC, 0600);
    flock(lockfd, LOCK_EX);
    // A host pipe that must stay open and silent
    int sentinel[2];
    if (hostpipe(sentinel)) return 1;

    // The cases' directory, with a file to read, a script to source, one
    // to run without #!, and a directory
    snprintf(tdir, sizeof(tdir), "/tmp/ubcheck.t.%ld", (long)getpid());
    tmpdir = getenv("TMPDIR") && *getenv("TMPDIR") ? getenv("TMPDIR") : "/tmp";
    char tpath[300];
    mkdir(tdir, 0700);
    snprintf(tpath, sizeof(tpath), "%s/d", tdir);
    mkdir(tpath, 0700);
    static char const *const tfiles[][2] = {
        {"f", "data\n"}, {"s", "echo sourced\n"}, {"ns", "echo ns\n"},
        {"sh1", "#!/bin/sh\necho sh1\n"}, {"bi", "#!/nonexistent/interp\n"},
        // the startup file of baseenv's cases
        {"benv", "export UBX_PROF=p; UBX_CHG=prof; [ -z \"$UBX_QUIT\" ] || exit 7\n"
                 "test -e /\n[ -z \"$UBX_SRC\" ] || . \"${BASH_ENV%/*}/s\"\n"},
    };
    for (int i = 0; i < (int)(sizeof(tfiles)/sizeof(*tfiles)); i++) {
        snprintf(tpath, sizeof(tpath), "%s/%s", tdir, tfiles[i][0]);
        int fd = open(tpath, O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC, 0755);
        if (fd<0 || write(fd, tfiles[i][1], strlen(tfiles[i][1]))<0) return 1;
        close(fd);
    }
    setenv("T", tdir, 1);
    if (confined) {
        snprintf(tpath, sizeof(tpath), "%s/tmp", tdir);
        mkdir(tpath, 0700);
        setenv("TMPDIR", tpath, 1);
        tmpdir = getenv("TMPDIR");
        #if __linux__
        pthread_t it;
        pthread_create(&it, 0, idler, 0);
        while (!idletid) usleep(1000);
        char ht[24];
        snprintf(ht, sizeof(ht), "%ld", (long)idletid);
        setenv("HT", ht, 1);
        #endif
        if (confine("/tmp,/dev", hidden)) return 1;
    }

    // Sized once, so that no snapshot sees the host's heap grow
    snapshot(&before);
    snapshot(&after);
    printf("ubhost --check%s%s\n", quick ? " --quick" : "", confined ? " --confined" : "");
    fflush(stdout);
    char f[64], big[64];
    snprintf(f, sizeof(f), "/tmp/ubcheck.out.%ld", (long)getpid());
    snprintf(big, sizeof(big), "/tmp/ubcheck.big.%ld", (long)getpid());
    char procsub[600], tee[600], fsize[600], fifo[600];
    snprintf(procsub, sizeof(procsub), "seq 1000 > >(sort -rn > %s)", f);
    snprintf(tee, sizeof(tee), "exec > >(tee %s >/dev/null); echo hi", f);
    snprintf(fsize, sizeof(fsize),
             "ulimit -f 1; head -c 4096 /dev/zero > %s; echo s=$?; rm -f %s", big, big);
    // A named FIFO's end, which macOS poll never reports (fifoends). The
    // writer opens it itself: an open with no reader would block the run.
    snprintf(fifo, sizeof(fifo),
             "f=/tmp/ubcheck.fifo.%ld; rm -f $f; mkfifo $f; sh -c \"echo a >$f\" & "
             "exec 3<$f; sleep 1 & while read -u3 l; do echo got $l; done; "
             "read -u3 l; echo again $?; cat <&3; read -u3 l; echo cat $?; "
             "exec 3<&-; rm -f $f; echo end", (long)getpid());

    // A reason too long for one record, cut before a character it splits
    char longreason[400], longout[300];
    memset(longreason, 'A', 254);
    snprintf(longreason+254, sizeof(longreason)-254, "\xc3\xa9%050d\nsecond", 0);
    memset(longout, 'A', 254);
    snprintf(longout+254, sizeof(longout)-254, "\n");

    Case cases[] = {
        {"exit status", "exit 3", 3},
        {"kill $$", "kill -TERM $$", UB_SIGNALED|(128+SIGTERM)},
        {"kill -STOP $$ refused", "kill -STOP $$ 2>/dev/null; echo s=$?", 0, "s=1"},
        {"trapped TSTP to $$", "trap 'echo t' TSTP; kill -TSTP $$", 0, "t"},
        {"kill 0", "kill 0; echo no", UB_SIGNALED|(128+SIGTERM)},
        {"kill -0 group and host", "kill -0 0 && kill -0 $PPID && echo ok", 0, "ok"},
        {"kill -64 0", "trap 'echo t' 64; kill -64 0; echo after", 0, "t\nafter"},
        #if __APPLE__
        // Linux's signal 64, which macOS lacks: the executable's status
        {"kill -64 0 untrapped", "kill -64 0; echo no", 128+64},
        #else
        {"kill -64 0 untrapped", "kill -64 0; echo no", UB_SIGNALED|(128+64)},
        #endif
        {"kill -1, host refused",
         "kill -TERM -1 2>/dev/null; echo a=$?; kill $PPID 2>/dev/null; echo b=$?", 0,
         "a=1\nb=1"},
        {"exec", "exec true; echo no", 0},
        {"exec >&-", "exec >&-; echo x 2>/dev/null; true", 0},
        // UB_CLOSED: no descriptor, as bash started with it closed has
        // none (a /dev/null would read empty and take writes)
        {"closed stdin",
         "read x 2>/dev/null; echo r=$?; : 2>/dev/null 3<&0 || echo nodup;"
         " sh -c 'exit 4'; echo s=$?", 0, "r=1\nnodup\ns=4\n", .closed = 1},
        {"closed stdout",
         "echo x 2>/dev/null; echo e=$? >&2; : 2>/dev/null 3>&1 || echo nodup >&2;"
         " sh -c 'exit 4'; echo s=$? >&2", 0, "e=1\nnodup\ns=4\n", .closed = 2},
        {"ulimit -n", "ulimit -n 64; ulimit -n; sh -c 'ulimit -n'", 0, "64\n64"},
        {"ulimit -f", fsize, 0, "s=153"},
        // The mask is the run's alone (the snapshots have the host's):
        // a file made anew gets it, one that exists keeps its mode
        {"umask",
         "umask 077; umask; echo a >$T/m1; touch $T/m2;"
         " (umask 0; echo a >$T/m3; echo b >>$T/m1; touch $T/m4);"
         " ls -l $T/m1 $T/m2 $T/m3 $T/m4 | cut -c1-10; rm $T/m[1-4]", 0,
         "0077\n-rw-------\n-rw-------\n-rw-rw-rw-\n-rw-rw-rw-"},
        // No process groups, so no job control. A script's set -m is
        // inert, but fg works, and set -e goes on. At an interactive
        // top set -m fails, and a background job's input is /dev/null.
        {"set -m",
         "set -e; set -m; set -o monitor; shopt -so monitor; echo s=$?;"
         " case $- in *m*) echo m;; esac; sleep 0.3 & fg; echo ok",
         0, "s=0\nm\nsleep 0.3\nok", .notout = "no job control"},
        {"interactive: set -m",
         "unset HISTFILE; case $- in *m*) echo dash m;; esac; set -m; a=$?;"
         " set -o monitor; b=$?; shopt -so monitor; echo s=$a $b $?;"
         " case $- in *m*) echo dash m;; esac; shopt -po monitor;"
         " (set -m; echo sub=$?)",
         0, "set: no job control\nbash: set: no job control\n"
            "bash: shopt: no job control\ns=1 1 1\nset +o monitor\nsub=0\n",
         .opt = "-i", .notout = "dash m", .pty = 1},
        {"interactive: bg input",
         "unset HISTFILE; tty -s & wait $!; b=$?; tty -s; echo fg=$? bg=$b", 0,
         "fg=0 bg=1\n", .opt = "-i", .pty = 1},
        {"interactive: -m refused", "unset HISTFILE; case $- in *m*) echo dash m;; esac; echo ok",
         0, "no job control in this shell\nok\n", .opt = "-im", .notout = "dash m", .pty = 1},
        {"suspend", "suspend 2>/dev/null; echo s=$?", 0, "s=1"},
        {"title and stty", "printf '\\033]0;x\\007'; stty 2>/dev/null; echo ok", 0, "ok"},
        // UB_TERMINAL with a terminal, but not as its session's leader
        {"terminal: refused, no leader", "true", -UB_EINVAL, .pty = 1, .flags = UB_TERMINAL},
        {"bad pid", "true", -UB_EINVAL, 0, 0, 0, 0, 0, 0, (int64_t)1<<22},
        {"SIGCHLD ignored", "true", -UB_ECHILD, 0, 0, 0, 0, 0, 0, 0, 1},
        // A forwarded SIGCHLD only wakes the run: the core's own CHLD
        // traps, one per child, and no wait interrupted (145)
        {"SIGCHLD forwarded",
         "n=0; trap 'n=$((n+1))' CHLD; sleep 0.1 & sleep 0.1 & wait; sleep 0.2;"
         " sleep 0.3 & wait $!; w=$?; echo \"n=$n w=$w\"", 0, "n=4 w=0\n",
         .stopms = -2, .stopsig = SIGCHLD},
        {"-n: syntax error", "echo ok; if", 2,
         "syntax error: unexpected end of file", .opt = "-n", .notout = "ok\n"},
        {"-n: unexpected token", "case x in esac; echo )", 2,
         "syntax error near unexpected token `)'", .opt = "-n"},
        {"-n: no errors", "echo hi; exit 3", 0, .opt = "-n", .notout = "hi"},
        {"-n: open here-document", "cat <<E\nx", 0,
         "here-document at line 1 delimited by end-of-file", .opt = "-n", .notout = "x\n"},

        {"leftover sleep &", "sleep 100 &", 0, 0, 0.5},
        {"leftover sh -c &", "sh -c 'sleep 100 &'", 0, 0, 0.5},
        {"leftover (sleep &)", "(sleep 100 &)", 0, 0, 0.5},
        {"leftover busy level", "{ while :; do :; done; } &", 0, 0, 0.5},
        {"leftover procsub", ": > >(while :; do sleep 0.01; done)", 0, 0, 1.5},
        {"procsub finishes", procsub, 0, 0, 1.5},
        {"exec into procsub", tee, 0, 0, 1.5},
        {"named FIFO ends", fifo, 0, "got a\nagain 1\ncat 1\nend", 2},
        {"300 programs left", "for i in $(seq 300); do sleep 1000 & done; true; echo done",
         0, "done", 10*FORKSCALE},  // QEMU: 300 emulated starts
        {"SIGPIPE in programs", "{ yes | head -1; echo ${PIPESTATUS[@]}; } & wait", 0,
         "141 0"},
        {"closed host pipe", "echo hi; echo no >&2", UB_SIGNALED|(128+SIGPIPE), 0, 0, 0,
         0, 0, 0, 0, 0, 1},

        {"hard: busy loop", "while :; do :; done", -UB_ECANCELED, 0, 0.35, 100},
        {"hard: arith loop", "while ((1)); do ((1)); done", -UB_ECANCELED, 0, 0.35, 100},
        {"hard: sleep", "sleep 100", -UB_ECANCELED, 0, 0.35, 100},
        {"hard: read", "read x < <(sleep 100)", -UB_ECANCELED, 0, 0.35, 100},
        {"hard: pipeline", "cat /dev/zero | cat >/dev/null", -UB_ECANCELED, 0, 0.35, 100},
        {"hard: trapped loop", "trap 'echo t' TERM; while :; do :; done",
         -UB_ECANCELED, 0, 0.35, 100},
        {"soft: busy loop", "while :; do :; done", UB_SIGNALED|(128+SIGTERM), 0, 1, 100,
         SIGTERM|UB_GROUP},
        {"soft: sleep", "sleep 100", UB_SIGNALED|(128+SIGTERM), 0, 1, 100, SIGTERM|UB_GROUP},
        {"soft: pipeline", "sleep 100 | sleep 100 | cat", UB_SIGNALED|(128+SIGTERM), 0, 1,
         100, SIGTERM|UB_GROUP},
        {"soft: trapped subshell", "( trap 'echo t' TERM; sleep 100 ); sleep 100",
         UB_SIGNALED|(128+SIGTERM), "t", 1, 100, SIGTERM|UB_GROUP},
        {"soft: comsub keeps output", "trap 'echo trapped' TERM; x=$(sleep 0.5; echo hi); echo x=$x",
         0, "trapped\nx=hi", 1.5, 100, SIGTERM},

        {"out of memory", "x=a; while :; do x=$x$x; done", -UB_ENOMEM, "out of memory", 0, 0,
         0, 32<<20},

        {"exit hook", "cd /; export UBX_A=1; UBX_B=2; exit 3", 3, .hooks = H_EXIT,
         .log = "EXIT 3 pwd=/ cwd=/\nenv PWD=/\nenv UBX_A=1\n", .nolog = "UBX_B"},
        {"exit hook: function", "f() { cd /usr; exit 4; }; f; echo no", 4, .notout = "no",
         .hooks = H_EXIT, .log = "EXIT 4 pwd=/usr cwd=/usr\n"},
        {"exit hook: set -e", "set -e; false; echo no", 1, .notout = "no", .hooks = H_EXIT,
         .log = "EXIT 1 "},
        {"exit hook: exit 300", "exit 300", 44, .hooks = H_EXIT, .log = "EXIT 44 "},
        {"exit hook: exec", "cd /; exec true; echo no", 0, .notout = "no", .hooks = H_EXIT,
         .log = "EXIT 0 pwd=/ "},
        {"exit hook: signal", "kill -TERM $$", UB_SIGNALED|(128+SIGTERM), .hooks = H_EXIT},
        {"exit hook: EXIT trap", "trap 'cd /usr; export UBX_T=t' EXIT; cd /", 0,
         .hooks = H_EXIT, .log = "EXIT 0 pwd=/usr cwd=/usr\nenv PWD=/usr\nenv UBX_T=t\n"},
        {"exit hook: PWD reassigned", "cd /usr; PWD=/nowhere", 0, .hooks = H_EXIT,
         .log = "EXIT 0 pwd=/usr cwd=/usr\nenv PWD=/nowhere\n"},
        {"exit hook: export -f", "f() { echo; }; export -f f", 0, .hooks = H_EXIT,
         .log = "env BASH_FUNC_f%%=() {  echo\n}\n"},
        {"exit hook: background", "cd /; sleep 100 & exit 5", 5, 0, 0.5, .hooks = H_EXIT,
         .log = "EXIT 5 pwd=/ "},
        {"exit hook: cancel", "cd /; while :; do :; done", -UB_ECANCELED, 0, 0.35, 100,
         .hooks = H_EXIT},
        {"exit hook: out of memory", "x=a; while :; do x=$x$x; done", -UB_ENOMEM,
         "out of memory", 0, 0, 0, 32<<20, .hooks = H_EXIT},
        // The delta: what the run changed of the exports after its
        // startup files, so not what the profile set (UBX_PROF)
        {"exit hook: delta",
         "UBX_CHG=new; unset UBX_GONE; export -n UBX_UNX; export UBX_NEW=n;"
         " f() { :; }; export -f f; echo $UBX_PROF", 0, "p\n", .hooks = H_EXIT, .baseenv = 1,
         .log = "delta BASH_FUNC_f%%=() {  :\n}\ndelta UBX_CHG=new\ndelta UBX_NEW=n\n"
                "delta UBX_GONE\ndelta UBX_UNX\n", .nolog = "delta UBX_PROF"},
        {"exit hook: no delta", ":", 0, .hooks = H_EXIT, .baseenv = 1, .nolog = "delta"},
        {"exit hook: exit in startup", ":", 7, .hooks = H_EXIT, .baseenv = 1,
         .envx = "UBX_QUIT=1", .log = "delta unknown\n"},
        // linger: a SIGTERM, and time to act on it, before the kill;
        // the wait ends once the programs have
        {"linger: SIGTERM first",
         "sh -c 'trap \"echo term >$T/lg; exit 0\" TERM; while :; do sleep 0.01; done' &"
         " sleep 0.2", 0, "term\n", 2, .hooks = H_EXIT, .linger = 5000,
         .rerun = "cat $T/lg; rm $T/lg"},
        // A group stop's SIGTERM is the stop's one: none again from
        // linger. The shell's trap leaves time for a second to land
        // apart, and the program's trap runs once for each.
        {"linger: one TERM per stop",
         "trap 'sleep 0.1; exit 0' TERM; sh -c 'trap \"echo t >>$T/tc\" TERM;"
         " while :; do sleep 0.01; done' & wait", 0, "1\n", 3, 300,
         SIGTERM|UB_GROUP, .hooks = H_EXIT, .linger = 600,
         .rerun = "wc -l <$T/tc | tr -d ' '; rm -f $T/tc"},
        {"linger: ends at most then",
 "sh -c 'trap \"\" TERM; sleep 100' & sleep 0.2", 0,
         0, 1.5, .linger = 300},
        {"exit hook: next run",

 "cd /usr; export UBX_RT=rt; UBX_LOCAL=x", 0,
         "/usr\nrt\nunset\n", .hooks = H_EXIT,
         .rerun = "pwd; echo $UBX_RT; echo ${UBX_LOCAL-unset}"},

        {"access: >", "echo a > $T/w", 0, .hooks = H_ACCESS, .log = "OPEN wct $T/w\n",
         .logn = 1},
        {"access: >>", "echo a >> $T/w", 0, .hooks = H_ACCESS, .log = "OPEN wca $T/w\n"},
        {"access: <", "read x < $T/f; echo $x", 0, "data", .hooks = H_ACCESS,
         .log = "OPEN r $T/f\n"},
        {"access: <>", "exec 3<> $T/w", 0, .hooks = H_ACCESS, .log = "OPEN rwc $T/w\n"},
        {"access: $(<f)", "x=$(<$T/f); echo $x", 0, "data", .hooks = H_ACCESS,
         .log = "OPEN r $T/f\n"},
        {"access: test", "test -e $T/f && test -h $T/f; true", 0, .hooks = H_ACCESS,
         .log = "STAT - $T/f\n", .log2 = "STAT n $T/f\n"},
        {"access: cd", "cd $T/d && echo ok", 0, "ok", .hooks = H_ACCESS,
         .log = "STAT - $T/d\n"},
        {"access: source", "cd $T; source ./s", 0, "sourced", .hooks = H_ACCESS,
         .log = "OPEN r $T/./s\n"},
        {"access: glob", "cd $T; echo *", 0, "d f ns s", .hooks = H_ACCESS,
         .log = "LIST r $T"},
        {"access: here-document file", "x=$(printf %070000d 0); cat <<E | wc -c\n$x\nE", 0,
         "70001", .hooks = H_ACCESS, .log = "TEMPFILE rwcx $TMP"},
        {"access: script without #!", "$T/ns", 0, "ns", .hooks = H_ACCESS,
         .log = "OPEN r $T/ns\n", .logn = 1},
        {"access: not a program's head", "/bin/echo hi", 0, "hi", .hooks = H_ACCESS,
         .nolog = "OPEN r /bin/echo"},
        {"access: not /dev/null", "sleep 0 & wait", 0, .hooks = H_ACCESS,
         .nolog = "/dev/null"},
        {"access: not the password file", "echo ~root", 0, .hooks = H_ACCESS,
         .nolog = "passwd"},
        {"access: not localtime", "unset TZ; printf '%(%H)T\\n' 0", 0,
         .hooks = H_ACCESS, .nolog = "localtime"},
        // Files the script steers, asked though the shell reads them
        {"steered: BASH_ENV", ":", 0, .hooks = H_ACCESS, .baseenv = 1,
         .log = "CONFIG+S OPEN r $T/benv\n"},
        {"steered: source in BASH_ENV", ":", 0, "sourced", .hooks = H_ACCESS, .baseenv = 1,
         .envx = "UBX_SRC=1", .log = "SOURCE+S OPEN r $T/s\n", .log2 = "CONFIG+S OPEN r $T/benv\n"},
        {"steered: BASH_ENV refused", "echo ${UBX_PROF-unset}", 0, "benv: no env\nunset",
         .hooks = H_ACCESS, .baseenv = 1, .deny = "CONFIG+S OPEN r $T/benv",
         .reason = "no env"},
        {"steered: bind -f's $include", "printf '$include %s\\n' $T/f >$T/rc;"
         " bind -f $T/rc 2>/dev/null; rm $T/rc", 0, .hooks = H_ACCESS,
         .log = "BUILTIN OPEN r $T/rc\n", .log2 = "BUILTIN OPEN r $T/f\n", .logn = 2},
        {"steered: INPUTRC", "INPUTRC=$T/f; bind -p >/dev/null 2>&1", 0, .hooks = H_ACCESS,
         .log = "CONFIG OPEN r $T/f\n"},
        {"steered: HOSTFILE", "HOSTFILE=$T/f; compgen -A hostname", 0, "data",
         .hooks = H_ACCESS, .log = "CONFIG OPEN r $T/f\n"},
        {"steered: HOSTFILE refused", "HOSTFILE=$T/f; compgen -A hostname; echo s=$?", 0,
         "s=", .notout = "data", .hooks = H_ACCESS, .deny = "CONFIG OPEN r $T/f",
         .reason = "no"},
        {"steered: TZ", "TZ=Europe/Paris printf '%(%H)T\\n' 0", 0, .hooks = H_ACCESS,
         .log = "CONFIG STAT - /usr/share/zoneinfo/Europe/Paris\n"},
        {"steered: a #! line", "$T/bi; echo s=$?", 0, "bad interpreter", .hooks = H_ACCESS,
         .log = "COMMAND OPEN r $T/bi\n"},
        {"steered: a #! line refused", "$T/bi; echo s=$?", 0, "s=", .notout = "interp",
         .hooks = H_ACCESS, .deny = "COMMAND OPEN r $T/bi", .reason = "no"},
        {"why: redirection", "echo a > $T/w; x=$(<$T/f)", 0, .hooks = H_ACCESS,
         .log = "REDIRECT OPEN wct $T/w\n", .log2 = "REDIRECT OPEN r $T/f\n"},
        {"why: noclobber", "set -C; echo a >$T/f", 1, .hooks = H_ACCESS,
         .log = "REDIRECT STAT - $T/f\n"},
        {"why: source", "cd $T; source ./s", 0, "sourced", .hooks = H_ACCESS,
         .log = "SOURCE OPEN r $T/./s\n", .log2 = "SOURCE STAT - $T/./s\n"},
        {"why: script", "$T/ns", 0, "ns", .hooks = H_ACCESS,
         .log = "SCRIPT OPEN r $T/ns\n"},
        {"why: command", "type -P sh >/dev/null; sh -c :", 0, .hooks = H_ACCESS,
         .log = "COMMAND STAT - /", .nolog = "OTHER"},
        {"why: cd", "cd $T/d", 0, .hooks = H_ACCESS, .log = "CHDIR STAT - $T/d\n"},
        {"why: CDPATH", "CDPATH=$T; cd d >/dev/null", 0, .hooks = H_ACCESS,
         .log = "CDPATH STAT - $T/d\n", .log2 = "CHDIR STAT - $T/d\n"},
        {"why: cd -P", "cd -P $T/d", 0, .hooks = H_ACCESS, .log = "CDPATH STAT n ", .log2 = "OTHER READLINK n "},
        {"why: pwd -P", "cd $T/d; pwd -P >/dev/null", 0, .hooks = H_ACCESS,
         .log = "OTHER STAT n ", .nolog = "CDPATH"},
        {"why: test", "test -e $T/f; test -r $T/f; [ -w $T/f ]; [[ -x $T/f ]]", 0,
         .hooks = H_ACCESS, .log = "TEST STAT - $T/f\n", .log2 = "TEST STAT w $T/f\n"},
        {"why: test -r, -x", "test -r $T/f; [[ -x $T/d ]]", 0, .hooks = H_ACCESS,
         .log = "TEST STAT r $T/f\n", .log2 = "TEST STAT e $T/d\n"},
        {"why: a marked nofollow stat", "ln -s nowhere $T/dl; [[ -L $T/dl ]] && echo link;"
         " rm $T/dl", 0, "link", .hooks = H_ACCESS, .log = "TEST STAT n $T/dl\n"},
        {"why: glob", "cd $T; echo * >/dev/null; echo d/* >/dev/null", 0, .hooks = H_ACCESS,
         .log = "GLOB LIST r $T/", .log2 = "GLOB LIST r $T/d/\n"},
        {"why: compgen", "compgen -f $T/ >/dev/null; compgen -G \"$T/*\" >/dev/null", 0,
         .hooks = H_ACCESS, .log = "COMPLETE LIST r $T", .log2 = "GLOB LIST r $T"},
        {"why: here-document", "x=$(printf %070000d 0); cat <<E | wc -c\n$x\nE", 0,
         "70001", .hooks = H_ACCESS, .log = "HEREDOC TEMPFILE rwcx $TMP"},
        {"why: history", "set -o history; echo x; history -w $T/h; rm $T/h", 0, "x",
         .hooks = H_ACCESS, .log = "HISTORY OPEN wct $T/h"},
        {"why: bind -f", "bind -f $T/f 2>/dev/null", 0, .hooks = H_ACCESS,
         .log = "BUILTIN OPEN r $T/f\n"},
        {"why: startup files", "test -e /usr", 0, .hooks = H_ACCESS, .baseenv = 1,
         .log = "TEST+S STAT - /\n", .log2 = "TEST STAT - /usr\n"},
        // A host holding cd to its rules, not PATH's: the program in a
        // directory it keeps cd from still runs
        {"why: cd held, PATH not", "printf '#!/bin/sh\\necho ran\\n' >$T/d/p; chmod +x $T/d/p;"
         " PATH=$T/d:$PATH; x=$(p); cd $T/d; echo \"s=$? $x\"; rm $T/d/p", 0, "d: held\ns=1 ran",
         .hooks = H_ACCESS, .deny = "CHDIR STAT - $T/d\n", .reason = "held"},
        // UB_LOUD: a refusal with a reason stops what would go on without
        // the file (a glob as failglob, ending a -c script); one without
        // a reason, or without UB_LOUD, doesn't
        {"loud: glob", "cd $T; echo d/*; echo s=$?", 1, "d/*: held\n", .notout = "s=",
         .hooks = H_ACCESS, .deny = "GLOB LIST r $T/d/\n", .reason = "held", .flags = UB_LOUD},
        {"loud: glob, no reason", "cd $T; echo d/*; echo s=$?", 0, "d/*\ns=0",
         .hooks = H_ACCESS, .deny = "GLOB LIST r $T/d/\n", .flags = UB_LOUD},
        {"loud: glob, not loud", "cd $T; echo d/*; echo s=$?", 0, "d/*\ns=0",
         .notout = "held", .hooks = H_ACCESS, .deny = "GLOB LIST r $T/d/\n", .reason = "held"},
        {"loud: glob, nullglob", "shopt -s nullglob; cd $T; echo d/*; echo s=$?", 1,
         "d/*: held\n", .hooks = H_ACCESS, .deny = "GLOB LIST r $T/d/\n",
         .reason = "held", .flags = UB_LOUD},
        {"loud: not compgen -G", "compgen -G \"$T/d/*\"; echo s=$?", 0, "s=1",
         .notout = "held", .hooks = H_ACCESS, .deny = "GLOB LIST r $T/d/\n",
         .reason = "held", .flags = UB_LOUD},
        {"loud: source's PATH", "cd /; PATH=$T/d:$T; source s; echo s=$?", 0,
         "source: ", .notout = "sourced", .hooks = H_ACCESS, .deny = "SOURCE STAT - $T/d/s\n",
         .reason = "held", .flags = UB_LOUD},
        {"loud: source's PATH, message", "cd /; PATH=$T/d:$T; source s; echo s=$?", 0,
         "d/s: held\ns=1", .hooks = H_ACCESS, .deny = "SOURCE STAT - $T/d/s\n",
         .reason = "held", .flags = UB_LOUD},
        {"loud: source's PATH, not loud", "cd /; PATH=$T/d:$T; source s; echo s=$?", 0,
         "sourced", .hooks = H_ACCESS, .deny = "SOURCE STAT - $T/d/s\n", .reason = "held"},
        {"loud: CDPATH", "CDPATH=$T/x:$T; cd d; echo s=$?", 0, "d: held\ns=1",
         .hooks = H_ACCESS, .deny = "CDPATH STAT - $T/x/d\n", .reason = "held",
         .flags = UB_LOUD},
        {"loud: CDPATH, not loud", "CDPATH=$T/x:$T; cd d >/dev/null; echo s=$?", 0, "s=0",
         .hooks = H_ACCESS, .deny = "CDPATH STAT - $T/x/d\n", .reason = "held"},
        {"deny: redirection", "echo a > $T/w; echo s=$?", 0, "w: no way\ns=1",
         .hooks = H_ACCESS, .deny = "OPEN wct $T/w", .reason = "no way"},
        // -UB_ENOENT with a reason is still a missing file: 127, as bash
        {"deny: ENOENT with a reason, script", "$T/ns; echo s=$?", 0, "ns: gone\ns=127",
         .hooks = H_ACCESS, .deny = "SCRIPT OPEN r $T/ns", .denyret = -UB_ENOENT,
         .reason = "gone"},
        // A TMPDIR the run can't write: the next directory
        {"here-document: TMPDIR unwritable", "mkdir -m 500 $TMPDIR; x=$(printf %070000d 0);"
         " cat <<E | wc -c\n$x\nE\nrmdir $TMPDIR", 0, "70001", .hooks = H_ACCESS,
         .baseenv = 1, .envx = "TMPDIR=$T/ro", .log = "HEREDOC TEMPFILE rwcx ",
         .nolog = "/ro\n"},
        {"deny: unknown value", "echo a > $T/w", 1, "w: Permission denied",
         .hooks = H_ACCESS, .deny = "OPEN wct $T/w", .denyret = 77},
        {"deny: ENOENT", "echo a > $T/w", 1, "w: No such file or directory",
         .hooks = H_ACCESS, .deny = "OPEN wct $T/w", .denyret = -UB_ENOENT},
        {"deny: long reason", "echo a > $T/w", 1, longout, .notout = "\xc3",
         .hooks = H_ACCESS, .deny = "OPEN wct $T/w", .reason = longreason},
        {"deny: $(<f)", "x=$(<$T/f); echo \"x=$x\"", 0, "f: no\nx=\n",
         .hooks = H_ACCESS, .deny = "OPEN r $T/f", .reason = "no"},
        {"deny: source", "source $T/s; echo s=$?", 0, "s: no\ns=1", .notout = "sourced",
         .hooks = H_ACCESS, .deny = "OPEN r $T/s", .reason = "no"},
        {"deny: cd", "cd $T/d; echo s=$?", 0, "d: no\ns=1", .hooks = H_ACCESS,
         .deny = "STAT - $T/d", .reason = "no"},
        {"deny: test", "test -e $T/f && echo yes || echo no", 0, "no", .notout = "yes",
         .hooks = H_ACCESS, .deny = "STAT - $T/f", .reason = "no"},
        {"deny: glob", "cd $T; echo *", 0, "*\n", .hooks = H_ACCESS, .deny = "LIST",
         .reason = "no"},
        {"deny: PATH search", "ls; echo s=$?", 0, "ls: command not found\ns=127",
         .hooks = H_ACCESS, .deny = "/ls\n", .reason = "no"},
        {"deny: script read", "$T/ns; echo s=$?", 0, "ns: no\ns=126", .notout = "ns\n",
         .hooks = H_ACCESS, .deny = "OPEN r $T/ns", .reason = "no"},
        {"deny: script read, ENOENT", "$T/ns; echo s=$?", 0,
         "ns: No such file or directory\ns=127", .hooks = H_ACCESS,
         .deny = "OPEN r $T/ns", .denyret = -UB_ENOENT},
        {"deny: here-document file",
         "x=$(printf %070000d 0); cat <<E | wc -c\n$x\nE\necho s=${PIPESTATUS[0]}", 0,
         "cannot create temp file for here-document: no", .hooks = H_ACCESS,
         .deny = "TEMPFILE", .reason = "no"},
        {"deny: 40 reasons", "for i in {1..40}; do echo > $T/w$i; done", 1,
         "w40: denied 40\n", .hooks = H_ACCESS, .deny = "OPEN wct $T/w",
         .reason = "denied %d"},
        {"spawn: wrapped", "/bin/echo hi", 0, "wrapped /bin/echo\nhi\n", .hooks = H_SPAWN,
         .log = "P0 echo\n", .wrap = 1},
        {"spawn: wrapped pipeline", "echo a | tr a b | cat", 0, "b\n", .hooks = H_SPAWN,
         .log = "P0 tr\n", .log2 = "P0 cat\n", .wrap = 1},
        {"spawn: wrapped &", "sleep 0 & wait $!; echo s=$?", 0, "s=0", .hooks = H_SPAWN,
         .log = "P0 sleep\n", .wrap = 1},
        {"spawn: wrapped exec", "exec /bin/echo hi; echo no", 0, "wrapped /bin/echo\nhi\n",
         .notout = "no", .hooks = H_SPAWN, .wrap = 1},
        {"spawn: script without #!", "$T/ns", 0, "ns\n", .notout = "wrapped",
         .hooks = H_SPAWN, .nolog = "P0 ns", .wrap = 1},
        {"spawn: stage without #!", "$T/ns | cat", 0, "ns\n", .hooks = H_SPAWN,
         .log = "P0 cat\n", .nolog = "P0 ns", .wrap = 1},
        {"spawn: #! script", "$T/sh1", 0, "sh1\n", .hooks = H_SPAWN, .log = "P0 sh1\n",
         .wrap = 1},
        {"spawn: bad interpreter", "$T/bi; echo s=$?", 0, "s=126", .hooks = H_SPAWN,
         .wrap = 1},
        {"spawn: relative wrapper", "/bin/echo hi; echo s=$?", 0,
         "/bin/echo: Invalid argument\ns=126", .hooks = H_SPAWN, .wrap = 2},
        {"spawn refused: reason", "/bin/echo hi; echo s=$?", 0,
         "/bin/echo: not allowed\ns=126", .notout = "hi\n", .hooks = H_SPAWN,
         .deny = "P0 echo", .reason = "not allowed"},
        {"spawn refused: errno", "/bin/echo hi; echo s=$?", 0,
         "/bin/echo: Operation not permitted\ns=126", .hooks = H_SPAWN, .deny = "P0 echo",
         .denyret = -UB_EPERM},
        {"spawn refused: ENOENT", "/bin/echo hi; echo s=$?", 0,
         "/bin/echo: No such file or directory\ns=127", .hooks = H_SPAWN, .deny = "P0 echo",
         .denyret = -UB_ENOENT},
        {"spawn refused: PIPESTATUS", "/bin/echo hi | cat; echo ${PIPESTATUS[@]}", 0,
         "/bin/echo: no\n126 0", .hooks = H_SPAWN, .deny = "P0 echo", .reason = "no"},
        {"spawn refused: &", "/bin/echo hi & wait $!; echo s=$?", 0, "s=126",
         .hooks = H_SPAWN, .deny = "P0 echo", .reason = "no"},
        {"spawn refused: exec", "exec /bin/echo hi; echo after", 126, "/bin/echo: no",
         .notout = "after", .hooks = H_SPAWN, .deny = "P0 echo", .reason = "no"},
        {"spawn refused: #! script", "$T/sh1; echo s=$?", 0, "sh1: no\ns=126",
         .notout = "interpreter", .hooks = H_SPAWN, .deny = "P0 sh1", .reason = "no"},
        {"trace: builtin", "echo hi", 0, "hi", .hooks = H_TRACE, .log = "S1 b echo hi\nE1 0\n"},
        {"trace: function", "f() { true; false; }; f", 1, .hooks = H_TRACE,
         .log = "S1 f f\nS2 b true\nE2 0\nS3 b false\nE3 1\nE1 1\n"},
        {"trace: program", "/bin/echo hi", 0, "hi", .hooks = H_TRACE,
         .log = "S1 p /bin/echo hi\nE1 0 p\n"},
        {"trace: pipeline", "seq 3 | tr 1 x | cat", 0, "x\n2\n3\n", .hooks = H_TRACE,
         .log = "S1+ p seq 3\n", .log2 = "S3+ p cat\n", .nolog = "S4"},
        {"trace: &", "sleep 0 & wait $!", 0, .hooks = H_TRACE,
         .log = "S1+ p sleep 0\n", .log2 = "S2 b wait ", .nolog = "S3"},
        {"trace: redirection failure", "echo hi > /nonexistent/x", 1, .hooks = H_TRACE,
         .log = "S1 b echo hi\nE1 1\n"},
        {"trace: exit in a function", "f() { exit 3; }; f", 3, .hooks = H_TRACE,
         .log = "S1 f f\nS2 b exit 3\n", .nolog = "E"},
        {"trace: set -e", "set -e; false; echo no", 1, .notout = "no", .hooks = H_TRACE,
         .log = "S1 b set -e\nE1 0\nS2 b false\nE2 1\n", .nolog = "S3"},
        {"trace: exec", "exec /bin/echo hi; echo no", 0, "hi", .notout = "no",
         .hooks = H_TRACE, .log = "S1 b exec /bin/echo hi\nE1 0 p\n"},
        {"trace: killed at the end", "sleep 100 & exit 4", 4, .hooks = H_TRACE|H_EXIT,
         .log = "S1+ p sleep 100\n", .log2 = "E1 393 p\n"},
        // An exited program stays a zombie until the run ends, so that
        // the id of its group, which may outlive it, stays the run's;
        // past 64, the oldest are reaped. macOS reaps at once one that
        // was alone in its group.
        {"held: group outlives its leader", "sh -c 'sleep 100 & exit 3'; echo s=$?", 0,
         "s=3", .hooks = H_TRACE|H_EXIT|H_HELD, .log = "held 1\n"},
        {"held: at most 64", "for i in $(seq 100); do /bin/sh -c :; done", 0,
         .hooks = H_TRACE|H_EXIT|H_HELD,
#if __APPLE__
         .log = "held 0\n"},
#else
         .log = "held 64\n"},
#endif
        {"trace: stage without #!", "$T/ns | cat", 0, "ns\n", .hooks = H_TRACE,
         .log = "$T/ns\n", .logn = 1, .log2 = "S2+ b echo ns\nE2 0\n"},
        {"trace: spawn's id", "/bin/echo hi", 0, "hi", .hooks = H_TRACE|H_SPAWN,
         .log = "S1 p /bin/echo hi\nP1 echo\nE1 0 p\n"},
        {"trace: refused stage", "/bin/echo hi | cat", 0, .hooks = H_TRACE|H_SPAWN,
         .deny = "echo", .reason = "no", .log = "S1+ p /bin/echo hi\nP1 echo\n", .log2 = "E1 126\n"},
        {"descriptor budget", "for i in $(seq 40); do exec {fd}</dev/null || break; done; echo n=$i",
         0, "n=", 0, 0, 0, 0, 24},
    };
    int fails = 0;
    for (size_t i = 0; i < sizeof(cases)/sizeof(*cases); i++) {
        Case const *c = cases + i;
        fails += !checkcase(c, c->stopms || c->maxsec>=1 ? 1 : reps);
        if (c->pty) continue;
        // UB_TERMINAL with no terminal changes nothing
        Case t = *c;
        char name[64];
        snprintf(name, sizeof(name), "flag: %s", c->name);
        t.name     = name;
        extraflags = UB_TERMINAL;
        fails += !checkcase(&t, 1);
        extraflags = 0;
        if (c->script==procsub || c->script==tee) {
            // what the procsub wrote must be there whole
            char buf[8192] = "";
            int fd = open(f, O_RDONLY);
            ssize_t n = fd<0 ? 0 : read(fd, buf, sizeof(buf)-1);
            if (fd >= 0) close(fd);
            buf[n<0 ? 0 : n] = 0;
            int lines = 0;
            for (char *p = buf; *p; p++) lines += *p == '\n';
            int good = c->script==procsub ? lines==1000 && !strncmp(buf, "1000\n", 5)
                                          : !strcmp(buf, "hi\n");
            if (!good) {
                printf("FAIL %-28s wrote %d lines\n", c->name, lines);
                fails++;
            }
            unlink(f);
        }
    }

    // An out-of-memory sweep: aborts land everywhere, and the host is
    // as it was
    Case sweep = {"memlimit sweep",
        "for i in 1 2 3; do x=$(seq 2000 | sort -n | tail -1); y=$(cat <<E\n$x$x\nE\n);"
        " : $(echo $y) | cat > >(cat >/dev/null); z=$z$y$x; done; w=a;"
        " while :; do w=$w$w; done",
        -UB_ENOMEM};
    for (int h = 0; h < 2; h++) {
        // and again with every hook, which aborts never call
        sweep.hooks = h ? H_ALL : 0;
        for (ptrdiff_t m = 1<<20; m <= 24<<20; m += quick ? 4<<20 : 1<<20) {
            sweep.memlimit = m;
            char name[64];
            snprintf(name, sizeof(name), "memlimit %ld KiB%s", (long)(m>>10), h ? ", hooks" : "");
            sweep.name = name;
            fails += !checkcase(&sweep, 1);
        }
    }
    Case after = {"a run after the sweep", "echo ok", 0, "ok"};
    fails += !checkcase(&after, 1);

    // Under confinement, what the system refuses fails as it does, and
    // what the library makes itself works
    static char envhome[600];
    snprintf(envhome, sizeof(envhome), "TMPDIR=%s", getenv("HOME") ? getenv("HOME") : "/");
    Case ccases[] = {
        {"confined: hidden", "cat $H/f 2>/dev/null; echo s=$?; read x 2>/dev/null <$H/f;"
         " echo \"r=$? $x\"", 0, "s=1\nr=1 \n", .notout = "secret"},
        {"confined: hidden, asked", "read x 2>/dev/null <$H/f; echo r=$?", 0, "r=1",
         .hooks = H_ACCESS, .log = "REDIRECT OPEN r /var/tmp/ubcheck.h."},
        {"confined: writes refused", "f=$HOME/.ubcheck.$$; echo x 2>/dev/null >$f; echo s=$?;"
         " sh -c \": >$f\" 2>/dev/null || echo refused; rm -f $f", 0, "s=1\nrefused\n"},
        {"confined: here-document", "x=$(head -c 204800 /dev/zero | tr '\\0' a);"
         " cat <<E | wc -c\n$x\nE", 0, "204801", .hooks = H_ACCESS,
         .log = "HEREDOC TEMPFILE rwcx $TMP\n"},
        {"confined: TMPDIR refused, the next", "x=$(printf %070000d 0); cat <<E | wc -c\n$x\nE",
         0, "70001", .hooks = H_ACCESS, .baseenv = 1, .envx = envhome},
        {"confined: programs", "sleep 1 & p=$!; kill $p; wait $p; echo w=$?;"
         " sleep 0.1 & wait; echo a | tr a b; cat <(echo c); echo d > >(cat); wait; jobs;"
         " echo end", 0, "w=143\nb\nc\nd\nend"},
        {"confined: procsub by name", "diff <(seq 3) <(seq 3) && echo same", 0, "same"},
        #if __linux__
        {"confined: a host thread", "kill -CONT $HT 2>/dev/null; echo s=$?", 0, "s=1"},
        #endif
    };
    if (confined) {
        for (size_t i = 0; i < sizeof(ccases)/sizeof(*ccases); i++) {
            fails += !checkcase(ccases+i, reps);
        }
    }

    fails += !checkconcurrent(8, quick ? 10 : 50);
    fails += checkterms(quick);

    // The sentinels
    struct pollfd pf = {sentinel[0], POLLIN, 0};
    if (poll(&pf, 1, 0) != 0) {
        printf("FAIL host pipe was written or closed\n");
        fails++;
    }
    int other = open(lockpath, O_RDWR|O_CLOEXEC);
    if (!flock(other, LOCK_EX|LOCK_NB)) {
        printf("FAIL host flock was released\n");
        fails++;
    }
    close(other);
    unlink(lockpath);
    unlink(outpath);
    if (confined) unsetenv("TMPDIR");
    char rm[300];
    snprintf(rm, sizeof(rm), "rm -rf %s", tdir);
    if (system(rm)) printf("cannot remove %s\n", tdir);
    printf("%d failed\n", fails);
    return fails != 0;
}
