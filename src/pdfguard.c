/* Loaded by the dedicated Tcl worker after libraries have been resolved and
 * before reading document bytes. No Tcl API calls or application callbacks. */
#define _GNU_SOURCE
#ifndef __has_include
#define __has_include(file) 0
#endif
#if defined(__linux__) && (defined(__aarch64__) || defined(__x86_64__)) && __has_include(<linux/landlock.h>)
#include <sys/syscall.h>
#if defined(SYS_landlock_restrict_self) && defined(SYS_close_range)
#define TPDF_LINUX_GUARD
#endif
#endif
#ifdef TPDF_LINUX_GUARD
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <time.h>
#include <sys/wait.h>
#include <unistd.h>

static int limit(int resource, rlim_t maximum) {
    struct rlimit r;
    if (getrlimit(resource, &r)) return -1;
    if (r.rlim_max > maximum) r.rlim_max = maximum;
    if (r.rlim_cur > r.rlim_max) r.rlim_cur = r.rlim_max;
    return setrlimit(resource, &r);
}

/* Use the base Landlock filesystem rights. The syscall filter also denies
 * truncate and O_TRUNC on kernels predating the separate truncate right. */
static int restrict_files(void) {
    struct landlock_ruleset_attr rules = {
        .handled_access_fs = (LANDLOCK_ACCESS_FS_MAKE_SYM << 1) - 1
    };
    int fd = syscall(SYS_landlock_create_ruleset, &rules, sizeof(rules), 0);
    if (fd < 0) return -1;
    struct landlock_path_beneath_attr path = {
        .allowed_access = LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_WRITE_FILE |
            LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_DIR |
            LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE,
        .parent_fd = open(".", O_PATH | O_DIRECTORY | O_CLOEXEC)
    };
    if (path.parent_fd < 0 ||
        syscall(SYS_landlock_add_rule, fd, LANDLOCK_RULE_PATH_BENEATH, &path, 0) ||
        syscall(SYS_landlock_restrict_self, fd, 0)) return -1;
    close(path.parent_fd);
    return close(fd);
}

/* No sockets, process creation, signals to other processes or execution. */
#define ALLOW(call) BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K, SYS_##call, 0, 1), \
                    BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_ALLOW)
static int restrict_calls(void) {
    struct sock_filter allow[] = {
        BPF_STMT(BPF_LD|BPF_W|BPF_ABS, offsetof(struct seccomp_data, arch)),
#ifdef __aarch64__
        BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K, AUDIT_ARCH_AARCH64, 1, 0),
#else
        BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K, AUDIT_ARCH_X86_64, 1, 0),
#endif
        BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_KILL_PROCESS),
        BPF_STMT(BPF_LD|BPF_W|BPF_ABS, offsetof(struct seccomp_data, nr)),
        ALLOW(read), ALLOW(write), ALLOW(readv), ALLOW(writev), ALLOW(close),
        BPF_JUMP(BPF_JMP|BPF_JEQ|BPF_K, SYS_openat, 0, 4),
        BPF_STMT(BPF_LD|BPF_W|BPF_ABS, offsetof(struct seccomp_data, args[2])),
        BPF_JUMP(BPF_JMP|BPF_JSET|BPF_K, O_TRUNC, 0, 1),
        BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_ERRNO | EPERM),
        BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_ALLOW),
        ALLOW(fstat), ALLOW(newfstatat), ALLOW(statx), ALLOW(lseek),
        ALLOW(pread64), ALLOW(fcntl), ALLOW(mkdirat), ALLOW(unlinkat),
#ifdef __x86_64__
        ALLOW(mkdir), ALLOW(unlink), ALLOW(rmdir), ALLOW(access),
#endif
        ALLOW(faccessat), ALLOW(faccessat2), ALLOW(brk), ALLOW(mmap), ALLOW(mremap), ALLOW(munmap), ALLOW(madvise),
        ALLOW(mprotect), ALLOW(getrandom), ALLOW(clock_gettime), ALLOW(gettimeofday),
        ALLOW(getpid), ALLOW(gettid), ALLOW(futex), ALLOW(rt_sigreturn),
        ALLOW(rt_sigaction), ALLOW(rt_sigprocmask), ALLOW(exit), ALLOW(exit_group),
        BPF_STMT(BPF_RET|BPF_K, SECCOMP_RET_ERRNO | EPERM)
    };
    struct sock_fprog program = {sizeof(allow) / sizeof(*allow), allow};
    return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program);
}

static int cleanup(const char *path, const struct stat *st, int type, struct FTW *info) {
    (void)st; (void)info;
    return type == FTW_DP ? rmdir(path) : unlink(path);
}

/* Hold an advisory byte lock until the worker has been reaped. This bounds
 * parallel parsers across handlers without persisting any request data. */
static void reserve_slot(void) {
    char name[80];
    struct stat status;
    snprintf(name, sizeof(name), "/tmp/.pdf-workers-%lu", (unsigned long)getuid());
    int fd = open(name, O_CREAT | O_WRONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0 || fstat(fd, &status) || !S_ISREG(status.st_mode) ||
        status.st_uid != getuid() || status.st_nlink != 1) _exit(1);
    struct flock slot = {.l_type = F_WRLCK, .l_whence = SEEK_SET, .l_len = 1};
    for (slot.l_start = 0; slot.l_start < 4; slot.l_start++) {
        if (!fcntl(fd, F_SETLK, &slot)) return;
        if (errno != EACCES && errno != EAGAIN) _exit(1);
    }
    if (write(STDOUT_FILENO, "B", 1) != 1) _exit(1);
    _exit(0);
}

static long long milliseconds(void) {
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) _exit(1);
    return (long long)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* The supervisor holds no document data. It survives the calling handler
 * long enough to terminate the parser and remove any interrupted scratch. */
int tpdf_guard(void) {
    char dir[] = "/tmp/pdf-worker-XXXXXX";
    pid_t caller = getppid();
    long long deadline = milliseconds() + 3000;
    reserve_slot();
    if (limit(RLIMIT_CORE, 0) ||
        limit(RLIMIT_AS, 128 * 1024 * 1024) || limit(RLIMIT_CPU, 2) ||
        limit(RLIMIT_FSIZE, 4 * 1024 * 1024) || !mkdtemp(dir)) _exit(1);

    pid_t supervisor = getpid();
    pid_t child = fork();
    if (child == 0) {
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != supervisor ||
            prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) || chdir(dir) ||
            syscall(SYS_close_range, 2U, ~0U, 0) ||
            /* Keep Tcl's registered stderr descriptor separate from scratch files. */
            open("/dev/null", O_WRONLY | O_CLOEXEC) != STDERR_FILENO ||
            limit(RLIMIT_NOFILE, 16) || restrict_files() || restrict_calls()) _exit(1);
        return 0;
    }
    int ok = 0;
    if (child > 0) {
        int status;
        for (;;) {
            pid_t done = waitpid(child, &status, WNOHANG);
            if (done == child) {
                ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
                break;
            }
            if (done < 0 && errno != EINTR) break;
            if (getppid() != caller || milliseconds() >= deadline) {
                kill(child, SIGKILL);
                while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
                break;
            }
            usleep(2000);
        }
    }
    if (nftw(dir, cleanup, 8, FTW_DEPTH | FTW_PHYS)) ok = 0;
    _exit(ok ? 0 : 1);
}
#else
int tpdf_guard(void) { return 1; }
#endif
