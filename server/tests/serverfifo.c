/*  Copyright (c) 2026 General Development Systems

    SPDX-License-Identifier: 0BSD

    Permission to use, copy, modify, and/or distribute this software for any
    purpose with or without fee is hereby granted.

    THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
    WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
    MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
    ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
    WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
    ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
    OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
*/

/* FIFOs made by hiped: hipe_request_fifo() and hipe_release_fifo(). Run by run.sh against a private hiped started
 * with umask 077 and HIPE_FIFO_DIR set (the same HIPE_FIFO_DIR is in this test's environment). Other connections are
 * framed clients in <iframe>s; one is a forked process that is killed. Last, a fake server that grants a container
 * the way hiped did before HIPE_OP_REQUEST_FIFO checks that hipe_request_fifo() fails with ENOSYS without asking.
 * Prints PASS/FAIL lines and exits non-zero if anything failed. */

#include <hipe.h>
#include "common.h"
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static int fails = 0;
#define CHECK(name, cond) do { int ok_ = (cond); if(!ok_) fails++; \
    printf("%s %s\n", ok_ ? "PASS" : "FAIL", name); fflush(stdout); } while(0)

static hipe_session s;

static int exists(const char* path) { struct stat st; return lstat(path, &st) == 0; }

static int waitGone(const char* path) { /*up to 5 s*/
    for(int i = 0; i < 100; i++) { if(!exists(path)) return 1; usleep(50000); }
    return 0;
}

static void frameKey(char* key, size_t size) { /*a new <iframe> in s, and its key*/
    hipe_send(s, HIPE_OP_APPEND_TAG, 0, 0, 2, "iframe", "");
    hipe_loc fr = hipe_newest_location();
    hipe_instruction r; hipe_instruction_init(&r);
    hipe_send(s, HIPE_OP_GET_FRAME_KEY, 0, fr, 0);
    hipe_await_instruction(s, &r, HIPE_OP_KEY_RETURN);
    snprintf(key, size, "%.*s", (int)r.arg_length[0], r.arg[0]);
    hipe_instruction_clear(&r);
}

static int rawRequest(hipe_session session, const char* suffix, size_t length, char* errnoText) {
    /*sends HIPE_OP_REQUEST_FIFO with any suffix, bypassing libhipe's check; 1 if a FIFO was made*/
    hipe_instruction q; hipe_instruction_init(&q);
    q.opcode = HIPE_OP_REQUEST_FIFO;
    q.arg[0] = (char*) suffix; q.arg_length[0] = length;
    hipe_send_instruction(session, q);
    hipe_instruction r; hipe_instruction_init(&r);
    hipe_await_instruction(session, &r, HIPE_OP_FIFO_RETURN);
    int made = r.arg_length[0] > 0;
    if(made) { char p[4096]; snprintf(p, sizeof p, "%.*s", (int)r.arg_length[0], r.arg[0]); hipe_release_fifo(session, p); }
    snprintf(errnoText, 16, "%.*s", (int)r.arg_length[1], r.arg_length[1] ? r.arg[1] : "");
    hipe_instruction_clear(&r);
    return made;
}

/* ---- a server that grants a container as hiped did before HIPE_SERVER_FEATURES, and records what it is sent ---- */
static int fakeListen, sawRequestFifo = 0;

static void* fakeServer(void* arg) {
    (void)arg;
    int fd = accept(fakeListen, 0, 0);
    if(fd < 0) return 0;
    instruction_decoder d; instruction_decoder_init(&d);
    char buf[4096];
    ssize_t n;
    while((n = read(fd, buf, sizeof buf)) > 0) {
        for(ssize_t p = 0; p < n; ) {
            p += instruction_decoder_feed(&d, buf + p, n - p);
            if(!instruction_decoder_iscomplete(&d)) continue;
            if(d.output.opcode == HIPE_OP_REQUEST_FIFO) sawRequestFifo = 1;
            if(d.output.opcode == HIPE_OP_REQUEST_CONTAINER) {
                hipe_instruction g; hipe_instruction_init(&g);
                g.opcode = HIPE_OP_CONTAINER_GRANT;
                g.arg[0] = "1"; g.arg_length[0] = 1;
                g.arg[1] = "0"; g.arg_length[1] = 1;
                instruction_encoder e; instruction_encoder_init(&e);
                instruction_encoder_encodeinstruction(&e, g);
                if(write(fd, e.encoded_output, e.encoded_length)) {}
                instruction_encoder_clear(&e);
            }
            instruction_decoder_clear(&d);
        }
    }
    close(fd);
    return 0;
}

static void timedOut(int sig) {
    (void)sig;
    static const char msg[] = "FAIL timed out\n";
    fflush(stdout);
    if(write(1, msg, sizeof msg - 1)) {}
    _exit(1);
}

int main() {
    signal(SIGALRM, timedOut);
    alarm(60);
    const char* dir = getenv("HIPE_FIFO_DIR");
    if(!dir || !dir[0]) { fprintf(stderr, "set HIPE_FIFO_DIR (to hiped's)\n"); return 2; }
    s = hipe_open_session(0, 0, 0, "serverfifo-test");
    if(!s) { fprintf(stderr, "no session: %s\n", hipe_last_error(0)); return 2; }

    char path[4096], path2[4096], errnoText[16];
    struct stat st;

    /*a request and its answer*/
    int r = hipe_request_fifo(s, NULL, path, sizeof path);
    CHECK("hiped makes a FIFO", r == 0);
    size_t plain = strlen(path); /*the length of a name without suffix*/
    CHECK("  in its HIPE_FIFO_DIR", strncmp(path, dir, strlen(dir)) == 0 && path[strlen(dir)] == '/');
    CHECK("  its name starts with hipe-", strncmp(path + strlen(dir) + 1, "hipe-", 5) == 0 && plain > strlen(dir) + 6);
    CHECK("  a FIFO with mode 0660 (hiped runs with umask 077)",
          stat(path, &st) == 0 && S_ISFIFO(st.st_mode) && (st.st_mode & 07777) == 0660);
    hipe_request_fifo(s, "", path2, sizeof path2);
    CHECK("  a second one has another name", strcmp(path, path2) != 0);

    /*release*/
    CHECK("hipe_release_fifo() returns 0", hipe_release_fifo(s, path) == 0);
    hipe_release_fifo(s, path2);
    CHECK("  and hiped removes the FIFO", waitGone(path) && waitGone(path2));

    /*suffixes*/
    r = hipe_request_fifo(s, ".pdf", path, sizeof path);
    CHECK("a suffix ends the name", r == 0 && strlen(path) == plain + 4 && !strcmp(path + strlen(path) - 4, ".pdf"));
    hipe_release_fifo(s, path);
    errno = 0;
    CHECK("libhipe refuses a suffix with '/' (EINVAL)", hipe_request_fifo(s, "/../x", path, sizeof path) == -1 && errno == EINVAL);
    CHECK("hiped refuses a suffix with '/' itself", !rawRequest(s, "/../x", 5, errnoText) && atoi(errnoText) == EINVAL);
    CHECK("hiped refuses a suffix of 33 bytes", !rawRequest(s, "123456789012345678901234567890123", 33, errnoText)
          && atoi(errnoText) == EINVAL);
    CHECK("hiped accepts a suffix of 32 bytes", rawRequest(s, "12345678901234567890123456789012", 32, errnoText));
    CHECK("hiped refuses a suffix with a control character", !rawRequest(s, ".a\nb", 4, errnoText));
    CHECK("hiped refuses a suffix with a '\\0' in it", !rawRequest(s, ".a\0/b", 5, errnoText));

    /*path buffer too small: ENAMETOOLONG, and the FIFO is given back*/
    size_t exact = plain + 1;
    errno = 0;
    r = hipe_request_fifo(s, NULL, path, exact - 1);
    CHECK("a path buffer one byte short gives ENAMETOOLONG", r == -1 && errno == ENAMETOOLONG);
    CHECK("a path buffer of exactly the right size works", hipe_request_fifo(s, NULL, path, exact) == 0);
    hipe_release_fifo(s, path);

    /*the per-connection limit*/
    static char held[300][4096];
    int got = 0;
    while(got < 300 && hipe_request_fifo(s, NULL, held[got], sizeof held[got]) == 0) got++;
    int e = errno;
    CHECK("a connection gets 256 FIFOs at most", got == 256);
    CHECK("  then EDQUOT", e == EDQUOT);
    hipe_release_fifo(s, held[0]);
    CHECK("  and another after releasing one", hipe_request_fifo(s, NULL, held[0], sizeof held[0]) == 0);
    for(int i = 0; i < got; i++) hipe_release_fifo(s, held[i]);
    CHECK("  all released and removed", waitGone(held[0]) && waitGone(held[255]));

    /*another connection can't release this one's FIFO*/
    char key[256];
    frameKey(key, sizeof key);
    hipe_session b = hipe_open_session(key, 0, 0, "serverfifo-b");
    CHECK("a second (framed) connection opens", b != 0);
    hipe_request_fifo(s, NULL, path, sizeof path);
    hipe_release_fifo(b, path);
    hipe_request_fifo(b, NULL, path2, sizeof path2); /*a round trip on b: its release has been handled*/
    CHECK("another connection can't release a FIFO (hiped reports it to that client)", exists(path));
    hipe_release_fifo(s, path);

    /*the second connection's FIFO goes when it closes*/
    hipe_close_session(b);
    CHECK("a closed connection's FIFOs are removed", waitGone(path2));

    /*and when a client is killed*/
    frameKey(key, sizeof key);
    int pipeFds[2];
    if(pipe(pipeFds)) return 2;
    pid_t child = fork();
    if(!child) {
        hipe_session c = hipe_open_session(key, 0, 0, "serverfifo-killed");
        char p[4096] = "";
        if(c) hipe_request_fifo(c, NULL, p, sizeof p);
        if(write(pipeFds[1], p, sizeof p)) {}
        pause();
        _exit(0);
    }
    char killedPath[4096] = "";
    if(read(pipeFds[0], killedPath, sizeof killedPath) <= 0) killedPath[0] = '\0';
    CHECK("a framed child gets a FIFO", killedPath[0] && exists(killedPath));
    kill(child, SIGKILL);
    waitpid(child, 0, 0);
    CHECK("  which is removed when the child is killed", killedPath[0] && waitGone(killedPath));

    hipe_close_session(s);

    /*a server from before HIPE_OP_REQUEST_FIFO*/
    char fakeDir[] = "/tmp/hipe-fakeserver-XXXXXX";
    if(!mkdtemp(fakeDir)) return 2;
    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s/sock", fakeDir);
    fakeListen = socket(AF_UNIX, SOCK_STREAM, 0);
    if(bind(fakeListen, (struct sockaddr*)&addr, sizeof addr) || listen(fakeListen, 1)) return 2;
    pthread_t t;
    pthread_create(&t, 0, fakeServer, 0);
    hipe_session old = hipe_open_session("anykey", addr.sun_path, 0, "serverfifo-old");
    CHECK("an old-style server grants a container", old != 0);
    errno = 0;
    r = hipe_request_fifo(old, NULL, path, sizeof path);
    CHECK("  hipe_request_fifo() fails with ENOSYS", r == -1 && errno == ENOSYS);
    errno = 0;
    CHECK("  hipe_release_fifo() too", hipe_release_fifo(old, "/x") == -1 && errno == ENOSYS);
    hipe_close_session(old);
    pthread_join(t, 0);
    CHECK("  without sending HIPE_OP_REQUEST_FIFO", !sawRequestFifo);
    unlink(addr.sun_path);
    rmdir(fakeDir);

    printf("%s\n", fails ? "serverfifo: FAILED" : "serverfifo: all passed");
    return fails ? 1 : 0;
}
