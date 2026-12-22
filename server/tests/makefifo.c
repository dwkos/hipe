/* Tests how hiped makes FIFOs for HIPE_OP_REQUEST_FIFO (hipe_fifo_create() and hipe_fifo_dir() in the shared
 * common.c, which libhipe.a also contains): folder choice, name, mode under a narrow umask, suffix, short buffer,
 * retry on an existing name, and the /dev/urandom fallback. Needs no hiped. Prints PASS/FAIL lines; exit status 1 on failure.
 * getrandom() is defined here, so it replaces libc's in common.c: by default it passes through to the kernel,
 * but a test can make it repeat fixed bytes or fail with ENOSYS. */

#define _GNU_SOURCE
#include "hipe.h"
#include "common.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/syscall.h>

static int fixedCalls = 0;   /*this many calls return 0x11 bytes, then real randomness*/
static int failNosys = 0;    /*nonzero: fail with ENOSYS (no getrandom), so libhipe reads /dev/urandom*/
static int calls = 0;

ssize_t getrandom(void* buf, size_t length, unsigned int flags) {
    calls++;
    if(failNosys) { errno = ENOSYS; return -1; }
    if(fixedCalls > 0) { fixedCalls--; memset(buf, 0x11, length); return length; }
    return syscall(SYS_getrandom, buf, length, flags);
}

static int make(const char* suffix, char* path, size_t size) { return hipe_fifo_create(hipe_fifo_dir(), suffix, path, size); }

static int failures = 0;
static void check(int ok, const char* what) {
    printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if(!ok) failures++;
}

static int isHexName(const char* name, const char* suffix) {
    if(strncmp(name, "hipe-", 5)) return 0;
    name += 5;
    if(strlen(name) != 32 + strlen(suffix)) return 0;
    for(int i = 0; i < 32; i++) if(!((name[i] >= '0' && name[i] <= '9') || (name[i] >= 'a' && name[i] <= 'f'))) return 0;
    return strcmp(name + 32, suffix) == 0;
}

int main() {
    char dir[] = "/tmp/hipe-makefifo-XXXXXX";
    if(!mkdtemp(dir)) { perror("mkdtemp"); return 1; }
    char path[512], path2[512], expected[512];
    struct stat st;
    umask(077);

    /*HIPE_FIFO_DIR set: FIFO there, random name, mode 0660 despite umask 077*/
    setenv("HIPE_FIFO_DIR", dir, 1);
    int r = make(NULL, path, sizeof path);
    check(r == 0, "made a FIFO with HIPE_FIFO_DIR set");
    check(strncmp(path, dir, strlen(dir)) == 0 && path[strlen(dir)] == '/', "  it is in HIPE_FIFO_DIR");
    check(isHexName(path + strlen(dir) + 1, ""), "  its name is hipe- and 32 lowercase hex digits");
    check(stat(path, &st) == 0 && S_ISFIFO(st.st_mode), "  it is a FIFO");
    check((st.st_mode & 07777) == 0660, "  its mode is 0660 under umask 077");
    unlink(path);

    /*two calls give different names*/
    make("", path, sizeof path);
    make("", path2, sizeof path2);
    check(strcmp(path, path2) != 0, "two FIFOs get different names");
    unlink(path); unlink(path2);

    /*suffix*/
    r = make(".pdf", path, sizeof path);
    check(r == 0 && isHexName(strrchr(path, '/') + 1, ".pdf"), "suffix .pdf follows the random name");
    unlink(path);
    errno = 0;
    r = make("../x", path, sizeof path);
    check(r == -1 && errno == EINVAL, "a suffix with '/' is refused with EINVAL");

    /*trailing slash on the folder*/
    char slashed[600];
    snprintf(slashed, sizeof slashed, "%s/", dir);
    setenv("HIPE_FIFO_DIR", slashed, 1);
    r = make(NULL, path, sizeof path);
    check(r == 0 && strstr(path, "//") == NULL, "HIPE_FIFO_DIR with a trailing '/' gives no '//'");
    unlink(path);
    setenv("HIPE_FIFO_DIR", dir, 1);

    /*buffer too small, and exactly big enough*/
    size_t exact = strlen(dir) + 1 + 5 + 32 + 4 + 1;
    errno = 0;
    r = make(".pdf", path, exact - 1);
    check(r == -1 && errno == ENAMETOOLONG && path[0] == '\0', "a buffer one byte short gives ENAMETOOLONG");
    r = make(".pdf", path, exact);
    check(r == 0 && strlen(path) == exact - 1, "a buffer of exactly the right size works");
    unlink(path);

    /*EEXIST: the first name is taken, so another is tried and the existing file is left alone*/
    snprintf(expected, sizeof expected, "%s/hipe-11111111111111111111111111111111", dir);
    FILE* f = fopen(expected, "w"); fputs("keep", f); fclose(f);
    fixedCalls = 1;
    r = make(NULL, path, sizeof path);
    check(r == 0 && strcmp(path, expected) != 0, "a taken name is skipped for a new random one");
    check(stat(expected, &st) == 0 && S_ISREG(st.st_mode) && st.st_size == 4, "  the existing file is untouched");
    unlink(path);

    /*every name taken: gives up with EEXIST after a few tries*/
    fixedCalls = 1000; calls = 0;
    errno = 0;
    r = make(NULL, path, sizeof path);
    check(r == -1 && errno == EEXIST && path[0] == '\0', "gives up with EEXIST when every name is taken");
    check(calls > 1 && calls <= 16, "  after a few tries");
    check(stat(expected, &st) == 0 && S_ISREG(st.st_mode), "  still without removing the existing file");
    fixedCalls = 0;
    unlink(expected);

    /*no getrandom(): /dev/urandom*/
    failNosys = 1;
    r = make(NULL, path, sizeof path);
    check(r == 0 && isHexName(strrchr(path, '/') + 1, ""), "falls back to /dev/urandom without getrandom()");
    unlink(path);
    failNosys = 0;

    /*mkfifo's own errors come through*/
    char missing[600];
    snprintf(missing, sizeof missing, "%s/no-such-folder", dir);
    setenv("HIPE_FIFO_DIR", missing, 1);
    errno = 0;
    r = make(NULL, path, sizeof path);
    check(r == -1 && errno == ENOENT, "a missing folder gives mkfifo's ENOENT");

    /*HIPE_FIFO_DIR empty or unset: XDG_RUNTIME_DIR, then /tmp*/
    char xdg[600];
    snprintf(xdg, sizeof xdg, "%s/xdg", dir);
    mkdir(xdg, 0700);
    setenv("HIPE_FIFO_DIR", "", 1);
    setenv("XDG_RUNTIME_DIR", xdg, 1);
    r = make(NULL, path, sizeof path);
    check(r == 0 && strncmp(path, xdg, strlen(xdg)) == 0, "empty HIPE_FIFO_DIR uses XDG_RUNTIME_DIR");
    unlink(path);
    unsetenv("HIPE_FIFO_DIR");
    r = make(NULL, path, sizeof path);
    check(r == 0 && strncmp(path, xdg, strlen(xdg)) == 0, "unset HIPE_FIFO_DIR uses XDG_RUNTIME_DIR");
    unlink(path);
    unsetenv("XDG_RUNTIME_DIR");
    r = make(NULL, path, sizeof path);
    check(r == 0 && strncmp(path, "/tmp/", 5) == 0 && isHexName(path + 5, ""), "neither set uses /tmp");
    check(stat(path, &st) == 0 && (st.st_mode & 07777) == 0660, "  with mode 0660");
    unlink(path);

    rmdir(xdg);
    rmdir(dir);
    printf("%s\n", failures ? "makefifo: FAILED" : "makefifo: all passed");
    return failures ? 1 : 0;
}
