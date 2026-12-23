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

/* Relaying of the FIFO instructions between a framing client and a framed child. hiped passes them on without
 * reading them: each one sent to the child's frame must arrive at the child from location 0, and each one the child
 * sends to location 0 must arrive here from the frame's location, with requestor and all four arguments unchanged.
 * Run by run.sh against a private hiped, as the top-level client; a forked child client fills an <iframe> and sends
 * back every FIFO instruction it receives. Prints PASS/FAIL lines and exits non-zero if anything failed. */

#include <hipe.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static hipe_session s;
static int fails = 0;
static pid_t child = 0;
#define CHECK(name, cond) do { int ok_ = (cond); if(!ok_) fails++; \
    printf("%s %s\n", ok_ ? "PASS" : "FAIL", name); fflush(stdout); } while(0)

static int isFifo(char op) {
    return op == HIPE_OP_FIFO_ADD_ABILITY || op == HIPE_OP_FIFO_REMOVE_ABILITY || op == HIPE_OP_FIFO_GET_PEER
        || op == HIPE_OP_FIFO_DROP_PEER || op == HIPE_OP_FIFO_OPEN || op == HIPE_OP_FIFO_CLOSE
        || op == HIPE_OP_FIFO_RESPONSE || op == HIPE_OP_FIFO_INFO;
}

/* the framed child: sends every FIFO instruction from its parent back to it, unless it didn't come from location 0 */
static void childMain(const char* key) {
    hipe_session cs = hipe_open_session(key, 0, 0, "fifo-child");
    if(!cs) _exit(1);
    hipe_instruction in; hipe_instruction_init(&in);
    while(hipe_next_instruction(cs, &in, 1) > 0) {
        if(isFifo(in.opcode) && in.location == 0)
            hipe_send(cs, in.opcode, in.requestor, 0, 4, in.arg[0] ? in.arg[0] : "", in.arg[1] ? in.arg[1] : "",
                      in.arg[2] ? in.arg[2] : "", in.arg[3] ? in.arg[3] : "");
        hipe_instruction_clear(&in);
    }
    _exit(0);
}

static int argIs(hipe_instruction* r, int i, const char* want) {
    return r->arg_length[i] == strlen(want) && (!r->arg_length[i] || !memcmp(r->arg[i], want, r->arg_length[i]));
}

static void timedOut(int sig) {
    (void)sig;
    static const char msg[] = "FAIL timed out waiting for a relayed instruction\n";
    fflush(stdout); /* earlier lines first: _exit() doesn't flush, and run.sh's stdout is a pipe */
    if(write(1, msg, sizeof msg - 1)) {}
    if(child > 0) kill(child, SIGTERM); /* else it keeps stdout open */
    _exit(1);
}

int main() {
    signal(SIGALRM, timedOut);
    s = hipe_open_session(0, 0, 0, "fifo-test");
    if(!s) { fprintf(stderr, "no session: %s\n", hipe_last_error(0)); return 2; }

    hipe_send(s, HIPE_OP_APPEND_TAG, 0, 0, 4, "iframe", "", "", "");
    hipe_loc fr = hipe_newest_location();
    hipe_instruction r; hipe_instruction_init(&r);
    hipe_send(s, HIPE_OP_GET_FRAME_KEY, 0, fr, 0);
    hipe_await_instruction(s, &r, HIPE_OP_KEY_RETURN);
    char key[256]; snprintf(key, sizeof key, "%.*s", (int)r.arg_length[0], r.arg[0]);
    hipe_instruction_clear(&r);
    child = fork();
    if(!child) childMain(key);

    /* hiped drops a message sent to a frame no client has connected to yet, so wait until the child is there */
    alarm(10);
    do {
        hipe_instruction_clear(&r);
        hipe_await_instruction(s, &r, HIPE_OP_FRAME_EVENT);
    } while(r.location != fr || r.arg_length[0] != 1 || r.arg[0][0] != HIPE_FRAME_EVENT_CLIENT_CONNECTED);
    alarm(0);
    hipe_instruction_clear(&r);

    /* each instruction goes to the child and comes back; arguments include newlines, '=' and an empty one */
    struct { char op; const char* name; } ops[] = {
        {HIPE_OP_FIFO_INFO, "FIFO_INFO"}, {HIPE_OP_FIFO_RESPONSE, "FIFO_RESPONSE"}, {HIPE_OP_FIFO_OPEN, "FIFO_OPEN"},
        {HIPE_OP_FIFO_CLOSE, "FIFO_CLOSE"}, {HIPE_OP_FIFO_DROP_PEER, "FIFO_DROP_PEER"},
        {HIPE_OP_FIFO_GET_PEER, "FIFO_GET_PEER"}, {HIPE_OP_FIFO_ADD_ABILITY, "FIFO_ADD_ABILITY"},
        {HIPE_OP_FIFO_REMOVE_ABILITY, "FIFO_REMOVE_ABILITY"},
    };
    const char* a0 = "/tmp/fifo-test/pipe";
    const char* a1 = "ability=Edit in Appscape\npeer-title=notes.txt - Appscape";
    const char* a2 = "x-test-key=a=b";
    for(unsigned i = 0; i < sizeof ops / sizeof ops[0]; i++) {
        hipe_send(s, ops[i].op, 1000 + i, fr, 4, a0, a1, a2, "");
        alarm(10);
        hipe_await_instruction(s, &r, ops[i].op);
        alarm(0);
        char name[100]; snprintf(name, sizeof name, "%s relayed to the child and back unchanged", ops[i].name);
        int ok = r.location == fr && r.requestor == 1000 + i
              && argIs(&r, 0, a0) && argIs(&r, 1, a1) && argIs(&r, 2, a2) && argIs(&r, 3, "");
        CHECK(name, ok);
        if(!ok) printf("  got location %llu (frame %llu), requestor %llu, args [%.*s] [%.*s] [%.*s] [%.*s]\n",
            (unsigned long long)r.location, (unsigned long long)fr, (unsigned long long)r.requestor,
            (int)r.arg_length[0], r.arg[0], (int)r.arg_length[1], r.arg[1], (int)r.arg_length[2], r.arg[2],
            (int)r.arg_length[3], r.arg[3]);
        hipe_instruction_clear(&r);
    }

    /* with no path (nor anything else), the requestor alone says what it's about: any value must be kept both ways */
    static const struct { uint64_t rq; const char *arg1, *name; } noPath[] = {
        {7, "", "FIFO_INFO with every argument empty is relayed"},
        {0, "", "FIFO_INFO with every argument empty and requestor 0 is relayed"},
        {UINT64_MAX, "", "FIFO_INFO keeps a requestor of all ones"},
        {0x8000007fdeadbeefULL, "ability=Open\npeer-title=", "FIFO_INFO with only arg[1], and a 64-bit requestor"},
    };
    for(unsigned i = 0; i < sizeof noPath / sizeof noPath[0]; i++) {
        hipe_send(s, HIPE_OP_FIFO_INFO, noPath[i].rq, fr, 4, "", noPath[i].arg1, "", "");
        alarm(10);
        hipe_await_instruction(s, &r, HIPE_OP_FIFO_INFO);
        alarm(0);
        CHECK(noPath[i].name, r.location == fr && r.requestor == noPath[i].rq && argIs(&r, 0, "")
              && argIs(&r, 1, noPath[i].arg1) && argIs(&r, 2, "") && argIs(&r, 3, ""));
        hipe_instruction_clear(&r);
    }

    /* at the top level there is no framing manager: hiped answers a query (arg[1] and arg[2] empty) with no values */
    for(int i = 0; i < 2; i++) {
        const char* path = i ? "" : a0;
        hipe_send(s, HIPE_OP_FIFO_INFO, 70 + i, 0, 4, path, "", "", "");
        alarm(10);
        hipe_await_instruction(s, &r, HIPE_OP_FIFO_INFO);
        alarm(0);
        CHECK(i ? "FIFO_INFO query with no path answered at the top level" : "FIFO_INFO query by path answered at the top level",
              r.location == 0 && r.requestor == 70u + i && argIs(&r, 0, path) && argIs(&r, 1, "ability=\npeer-title=")
              && argIs(&r, 2, "") && argIs(&r, 3, ""));
        hipe_instruction_clear(&r);
    }

    /* anything else in a FIFO_INFO to location 0 goes nowhere there, and the session goes on */
    hipe_send(s, HIPE_OP_FIFO_INFO, 72, 0, 4, a0, "", a2, "");
    hipe_send(s, HIPE_OP_APPEND_TAG, 0, 0, 4, "span", "", "", "still here");
    hipe_send(s, HIPE_OP_GET_CONTENT, 0, hipe_newest_location(), 1, "0");
    alarm(10);
    hipe_await_instruction(s, &r, HIPE_OP_CONTENT_RETURN);
    alarm(0);
    CHECK("FIFO_INFO with properties at the top level is dropped without harm", argIs(&r, 0, "still here"));
    hipe_instruction_clear(&r);
    int more = 0;
    while(hipe_next_instruction(s, &r, 0) > 0) { more += r.opcode == HIPE_OP_FIFO_INFO; hipe_instruction_clear(&r); }
    CHECK("FIFO_INFO with properties at the top level isn't answered", !more);

    kill(child, SIGTERM);
    hipe_close_session(s);
    printf("%s: %d failed\n", fails ? "FAIL" : "PASS", fails);
    return fails ? 1 : 0;
}
