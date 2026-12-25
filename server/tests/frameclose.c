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


/* Deleting an <iframe> while a client is connecting to it: the frame's key stops working, and neither hiped nor its
 * other clients are disturbed. Nor does a client leaving hold up the others. Run by run.sh against a private hiped as the top-level client. Prints PASS/FAIL lines
 * and exits non-zero if anything failed. */

#include <hipe.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static hipe_session s;
static int fails = 0;
#define CHECK(name, cond) do { int ok_ = (cond); if(!ok_) fails++; \
    printf("%s %s\n", ok_ ? "PASS" : "FAIL", name); fflush(stdout); } while(0)

static hipe_loc newFrame(char key[256]) {
    hipe_send(s, HIPE_OP_APPEND_TAG, 0, 0, 4, "iframe", "", "", "");
    hipe_loc fr = hipe_newest_location();
    hipe_instruction r; hipe_instruction_init(&r);
    hipe_send(s, HIPE_OP_GET_FRAME_KEY, 0, fr, 0);
    key[0] = 0;
    if(hipe_await_instruction(s, &r, HIPE_OP_KEY_RETURN) > 0)
        snprintf(key, 256, "%.*s", (int)r.arg_length[0], r.arg[0]);
    hipe_instruction_clear(&r);
    return fr;
}

/* true if hiped answers us, so everything sent before this has been done */
static int alive() {
    hipe_instruction r; hipe_instruction_init(&r);
    hipe_send(s, HIPE_OP_GET_GEOMETRY, 0, 0, 0);
    int ok = hipe_await_instruction(s, &r, HIPE_OP_GEOMETRY_RETURN) > 0;
    hipe_instruction_clear(&r);
    return ok;
}

/* true if the client in the frame answers a message */
static int answers(hipe_loc fr) {
    hipe_instruction r; hipe_instruction_init(&r);
    hipe_send(s, HIPE_OP_MESSAGE, 0, fr, 2, "ping", "");
    for(int tries = 0; tries < 200; tries++) {
        int got = hipe_next_instruction(s, &r, 0);
        if(got < 0) return 0;
        int ok = got > 0 && r.opcode == HIPE_OP_MESSAGE && r.location == fr;
        if(got > 0) hipe_instruction_clear(&r);
        if(ok) return 1;
        if(!got) usleep(10000);
    }
    return 0;
}

static double msNow() {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

/* a client that answers every message, until it's disconnected */
static void childMain(const char* key) {
    hipe_session cs = hipe_open_session(key, 0, 0, "close-child");
    if(!cs) _exit(1);
    hipe_send(cs, HIPE_OP_APPEND_TAG, 0, 0, 4, "div", "", "", "child");
    hipe_instruction r; hipe_instruction_init(&r);
    while(hipe_next_instruction(cs, &r, 1) > 0) {
        if(r.opcode == HIPE_OP_MESSAGE) hipe_send(cs, HIPE_OP_MESSAGE, 0, 0, 2, "pong", "");
        hipe_instruction_clear(&r);
    }
    _exit(0);
}
static pid_t startChild(const char* key) {
    pid_t p = fork();
    if(!p) { if(!freopen("/dev/null", "w", stderr)) _exit(1); childMain(key); }
    return p;
}

int main() {
    char key[256], key2[256];
    alarm(60); /* a lost reply is a failure, not a hang */
    s = hipe_open_session(0, 0, 0, "close-test");
    if(!s) { fprintf(stderr, "no session: %s\n", hipe_last_error(0)); return 2; }

    /* a bystander, connected throughout */
    hipe_loc by = newFrame(key);
    pid_t bystander = startChild(key);
    usleep(500000);
    CHECK("X1 a framed client answers", answers(by));

    hipe_loc fr = newFrame(key);
    hipe_send(s, HIPE_OP_DELETE, 0, fr, 0);
    alive();
    hipe_session cs = hipe_open_session(key, 0, 0, "late");
    CHECK("X2 a deleted frame's key is refused", !cs);
    if(cs) hipe_close_session(cs);
    CHECK("X3 hiped carries on", alive());

    fr = newFrame(key);
    hipe_send(s, HIPE_OP_DELETE, 0, fr, 0);
    fr = newFrame(key2);
    cs = hipe_open_session(key, 0, 0, "late");
    CHECK("X4 the old key is refused when a new frame has taken the old one's place", !cs);
    if(cs) hipe_close_session(cs);
    cs = hipe_open_session(key2, 0, 0, "new");
    CHECK("X5 the new frame's key works", cs != 0);
    if(cs) hipe_close_session(cs);

    int ok = 1, kept = 1;
    for(int i = 0; i < 60 && ok && kept; i++) { /* deleted at various points of the client's start */
        fr = newFrame(key);
        pid_t p = startChild(key);
        usleep(i % 20 * 500);
        hipe_send(s, HIPE_OP_DELETE, 0, fr, 0);
        ok = alive();
        kept = ok && answers(by);
        waitpid(p, 0, 0); /* it was refused or disconnected; if neither, alarm() ends the test */
    }
    CHECK("X6 hiped survives frames deleted while their clients start", ok);
    CHECK("X7 the other framed client was left alone", kept);

    int slow = 0;
    for(int i = 0; i < 20; i++) {
        fr = newFrame(key);
        cs = hipe_open_session(key, 0, 0, "leaving");
        usleep(150000); /* let hiped go idle */
        if(cs) hipe_close_session(cs);
        usleep(3000);
        double t = msNow();
        if(!alive() || msNow() - t > 30) slow++;
        hipe_send(s, HIPE_OP_DELETE, 0, fr, 0);
    }
    printf("     (%d of 20 replies were slow)\n", slow);
    CHECK("X8 a client leaving doesn't hold up another's replies", slow <= 5); /* (some may be, on a busy machine) */

    kill(bystander, SIGTERM);
    hipe_close_session(s);
    printf("%s: %d failed\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
