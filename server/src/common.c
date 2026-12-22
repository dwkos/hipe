/*  Copyright (c) 2015-2026 Daniel Kos, General Development Systems

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of this Software library.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
    THE SOFTWARE.
*/

/*BEWARE: the same file is symlinked to the HIPElib source directory. Do not delete the original!
 */

#include "common.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#if defined(__has_include)
#if __has_include(<sys/random.h>)
#include <sys/random.h>
#define HIPE_HAVE_GETRANDOM 1
#endif
#endif

int default_runtime_dir(char path_ret[], size_t buffer_size)
{
    char* xdg_path;
    size_t length;
    if(!getuid()) { //if root.
        strncpy(path_ret, "/run/", buffer_size);
    } else if((xdg_path = getenv("XDG_RUNTIME_DIR"))) { //this will be a path like "/run/user/1000", if set.
        if(strlen(xdg_path) >= buffer_size-1) return -1;
        strncpy(path_ret, xdg_path, buffer_size);
    } else { //fallback if XDG_RUNTIME_DIR isn't set. /tmp/ is writable by everyone.
        strncpy(path_ret, "/tmp/", buffer_size);
    }
    length = strlen(path_ret);
    if(length < buffer_size-1) {
        if(path_ret[length-1] != '/')
            path_ret[length++] = '/'; //ensure trailing slash in path name.
        path_ret[length++] = '\0';
        return length;
    } else
        return -1;
}

void instruction_decoder_init(instruction_decoder* obj)
{
    hipe_instruction_init(&obj->output);
    obj->instruction_chars_read = 0;
}


void instruction_decoder_clear(instruction_decoder* obj)
{
    obj->instruction_chars_read = 0;
    hipe_instruction_clear(&obj->output);
}


size_t instruction_decoder_feed(instruction_decoder* obj, char* buffer, size_t bufferLen)
{
    size_t charsNeeded; //number of chars needed to fill an element of the instruction
    size_t charsConsumed=1; //number of chars consumed from the buffer.

    int i;
    size_t cumulativeLength = PREAMBLE_LENGTH;

    if(obj->instruction_chars_read < PREAMBLE_LENGTH) {
        charsNeeded = PREAMBLE_LENGTH - obj->instruction_chars_read;
        if(charsNeeded > bufferLen) 
            charsConsumed = bufferLen;
        else 
            charsConsumed = charsNeeded;

        //copy as many characters as are available/will fill the preamble out of the buffer.
        memcpy(obj->preamble + obj->instruction_chars_read, buffer, charsConsumed);
        obj->instruction_chars_read += charsConsumed;

        //obj->preamble[obj->instruction_chars_read++] = c; //OLD!!

        if(obj->instruction_chars_read == PREAMBLE_LENGTH) { /*Preamble complete.*/
            decodeInstructionPreamble(obj->preamble, &obj->output.opcode, &obj->output.requestor,
                                      &obj->output.location, obj->output.arg_length);
            hipe_instruction_alloc(&(obj->output));
            /* allocate memory in the instruction based on lengths read. */

            /*now ready to read args.*/
        }
    } else {
        for(i=0; i<HIPE_NARGS; i++) {
            if(obj->instruction_chars_read < cumulativeLength + obj->output.arg_length[i]) {
            //currently filling this arg in the resultant instruction...
                charsNeeded = (cumulativeLength + obj->output.arg_length[i])
                                        - obj->instruction_chars_read;

                if(charsNeeded > bufferLen)
                    charsConsumed = bufferLen; //eat them all
                else
                    charsConsumed = charsNeeded; //eat until arg is filled.

                //copy as many chars as we want to eat from the buffer to the arg.
                memcpy(obj->output.arg[i] + obj->instruction_chars_read - cumulativeLength, 
                        buffer, charsConsumed);
                obj->instruction_chars_read += charsConsumed;

                //obj->output.arg[i][obj->instruction_chars_read++ - cumulativeLength] = c;
                break;
            } else {
            //this arg has already been filled; account for its length
                cumulativeLength += obj->output.arg_length[i];
            }
        }
    }
    return charsConsumed;
}


short instruction_decoder_iscomplete(instruction_decoder* obj)
{
    size_t totalLength = PREAMBLE_LENGTH;
    int i=0;
    while(i<HIPE_NARGS) totalLength += obj->output.arg_length[i++];
    return (obj->instruction_chars_read >= totalLength);
}

void decodeInstructionPreamble(const char* preamble, char* opcode, uint64_t* requestor, hipe_loc* location, uint64_t arglen[])
/*preamble is an array of characters of length PREAMBLE_LENGTH that have been
 *read into the array.
 *They are the initial fixed-length preamble of the instruction.
 *Returns everything except the two variable-length arguments, but returns
 *their lengths so they can be read in separately.
 *PRECONDITION: preamble is an array of 17 characters, forming the start of an instruction, that have been read over a connection.
 *POSTCONDITION: reference arguments opcode, location, arg1len and arg2len will be populated
 *with values extracted from preamble.
 *AFTER RETURN: please read the two arguments separately using the returned
 *lengths arg1len and arg2len. The instruction is terminated
 *by reading the full lengths of the arguments.*/
{
    *requestor=0; *location=0;
    int i=0;
    while(i<HIPE_NARGS) arglen[i++]=0; //initialise argument lengths to zero

    *opcode = (unsigned char) preamble[0];

    unsigned int pos=1;
    unsigned short p;
    for(p=0; p<8; p++) {
        *requestor |= ((uint64_t)(unsigned char)preamble[pos++]) << (8*p);
    }
    for(p=0; p<8; p++) {
        *location |= ((uint64_t)(unsigned char)preamble[pos++]) << (8*p);
    }

    for(i=0; i<HIPE_NARGS; i++)
        for(p=0; p<_HIPE_ARG_WIDTH; p++) {
            arglen[i] |= ((uint64_t)(unsigned char)preamble[pos++]) << (8*p);
        }
}



void instruction_encoder_init(instruction_encoder* obj)
{
    obj->encoded_output = 0;
    obj->encoded_length = 0;
}


void instruction_encoder_clear(instruction_encoder* obj)
{
    if(obj->encoded_output) free(obj->encoded_output);
    obj->encoded_output = 0;
    obj->encoded_length = 0;
}


void instruction_encoder_encodeinstruction(instruction_encoder* obj, hipe_instruction instruction)
{
    /**
     * ENCODING SCHEME: (all integers are encoded little-endian)
     * 1 byte opcode
     * 8 bytes requestor -- client's reference (an unsigned integer that may correspond to a pointer or other reference value relevant to the client)
     * 8 bytes location -- server's reference (this is an unsigned integer representing an array position and 0 means not-applicable).
     * 8 bytes arg[0] length (number of bytes in string)
     * 8 bytes arg[1] length (number of bytes in string)
     * 8 bytes arg[...] (up to HIPE_NARGS - 1)
     * Variable bytes arg[0] (utf8 string or arbitrary non-null-terminated character array)
     * Variable bytes arg[1] (utf8 string or arbitrary non-null-terminated character array)
     * ... up to arg[HIPE_NARGS-1]
     **/

    unsigned short argWidth=8;
    uint64_t arglen[HIPE_NARGS];

    int i=0;
    for(; i<HIPE_NARGS; i++) //make temporary copies of argument lengths to work with.
        arglen[i] = instruction.arg_length[i];

    instruction_encoder_clear(obj);

    size_t encoding_length = PREAMBLE_LENGTH;
    for(i=0; i<HIPE_NARGS; i++) encoding_length += arglen[i];
    obj->encoded_output = (unsigned char*) malloc(encoding_length);
    obj->encoded_output[0] = instruction.opcode;
    size_t pos=1;
    size_t p;
    for(p=0; p<8; p++) {
        obj->encoded_output[pos++] = instruction.requestor & 255;
        instruction.requestor >>= 8;
    }
    for(p=0; p<8; p++) {
        obj->encoded_output[pos++] = instruction.location & 255;
        instruction.location >>= 8;
    }

    for(i=0; i<HIPE_NARGS; i++) {
        for(p=0; p<argWidth; p++) {
            //encode the least significant 8 bits of the length.
            obj->encoded_output[pos++] = arglen[i] & 255;
            //bit-shift along to the next least-significant byte of the length integer.
            arglen[i] >>= 8;
        }
    }

    for(i=0; i<HIPE_NARGS; i++) {
        for(p=0; p<instruction.arg_length[i]; p++) {
            obj->encoded_output[pos++] = instruction.arg[i][p];
        }
    }
    obj->encoded_length = pos;
}






//Location number pools (one per client session). Bit n-1 of bits is set when number n is in use.

void hipe_loc_pool_init(hipe_loc_pool* pool) {
    pool->bits = 0;
    pool->size = 0;
    pool->firstVacantByte = 0;
}

void hipe_loc_pool_clear(hipe_loc_pool* pool) {
    free(pool->bits);
    hipe_loc_pool_init(pool);
}

static int poolInUse(const hipe_loc_pool* pool, hipe_loc n) { //n counts from 1
    size_t i = (size_t)((n-1) >> 3);
    return i < pool->size && (pool->bits[i] & (1 << ((n-1) & 7)));
}

static void poolMark(hipe_loc_pool* pool, hipe_loc n) {
    size_t i = (size_t)((n-1) >> 3);
    if(i >= pool->size) { //grow, at least doubling
        size_t newSize = pool->size ? pool->size*2 : 16;
        while(newSize <= i) newSize *= 2;
        pool->bits = realloc(pool->bits, newSize);
        memset(pool->bits + pool->size, 0, newSize - pool->size);
        pool->size = newSize;
    }
    pool->bits[i] |= 1 << ((n-1) & 7);
}

hipe_loc hipe_loc_pool_allocate(hipe_loc_pool* pool) {
    while(pool->firstVacantByte < pool->size && pool->bits[pool->firstVacantByte] == 255)
        pool->firstVacantByte++;
    hipe_loc n = ((hipe_loc)pool->firstVacantByte << 3) + 1;
    while(poolInUse(pool, n)) n++;
    poolMark(pool, n);
    return n;
}

hipe_loc hipe_loc_pool_allocate_run(hipe_loc_pool* pool, size_t count) {
    if(count == 0) return 0;
    if(count == 1) return hipe_loc_pool_allocate(pool);
    //first fit: the lowest run of count free numbers.
    hipe_loc start = ((hipe_loc)pool->firstVacantByte << 3) + 1;
    size_t found = 0;
    for(hipe_loc n = start; found < count; n++) {
        if(poolInUse(pool, n)) { found = 0; start = n+1; }
        else found++;
    }
    for(size_t k = 0; k < count; k++) poolMark(pool, start + k);
    return start;
}

void hipe_loc_pool_free(hipe_loc_pool* pool, hipe_loc n) {
    if(n < 1 || !poolInUse(pool, n)) return;
    size_t i = (size_t)((n-1) >> 3);
    pool->bits[i] &= ~(1 << ((n-1) & 7));
    if(i < pool->firstVacantByte) pool->firstVacantByte = i;
}


#define HIPE_FIFO_NAME_ATTEMPTS 8
/*hipe_fifo_create() tries this many random names before giving up with EEXIST. With 128 random bits a
 *collision should never happen, so running out means something is wrong (e.g. no randomness).*/

static int fill_random(unsigned char* buf, size_t length) {
    /*fills buf with random bytes from getrandom(), or /dev/urandom where that's unavailable. 0 or -1.*/
    size_t got = 0;
#ifdef HIPE_HAVE_GETRANDOM
    while(got < length) {
        ssize_t n = getrandom(buf + got, length - got, 0);
        if(n > 0) got += n;
        else if(n < 0 && errno == EINTR) continue;
        else if(n < 0 && errno == ENOSYS) break; /*kernel without getrandom: use /dev/urandom*/
        else return -1;
    }
    if(got == length) return 0;
#endif
    int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if(fd < 0) return -1;
    while(got < length) {
        ssize_t n = read(fd, buf + got, length - got);
        if(n > 0) got += n;
        else if(n < 0 && errno == EINTR) continue;
        else { int e = n < 0 ? errno : EIO; close(fd); errno = e; return -1; }
    }
    close(fd);
    return 0;
}

const char* hipe_fifo_dir(void) {
    const char* dir = getenv("HIPE_FIFO_DIR");
    if(!dir || !dir[0]) dir = getenv("XDG_RUNTIME_DIR");
    if(!dir || !dir[0]) dir = "/tmp";
    return dir;
}

int hipe_fifo_suffix_ok(const char* suffix) {
    size_t length = strlen(suffix);
    if(length > HIPE_FIFO_SUFFIX_MAX) return 0;
    for(size_t i = 0; i < length; i++) {
        unsigned char c = (unsigned char) suffix[i];
        if(c == '/' || c < 0x20 || c == 0x7f) return 0;
    }
    return 1;
}

int hipe_fifo_create(const char* dir, const char* suffix, char* path_out, size_t path_size) {
    if(!path_out || !path_size) { errno = EINVAL; return -1; }
    path_out[0] = '\0';
    if(!suffix) suffix = "";
    if(!hipe_fifo_suffix_ok(suffix)) { errno = EINVAL; return -1; } /*the FIFO must be in the folder itself*/

    size_t dirLength = strlen(dir);
    while(dirLength > 1 && dir[dirLength-1] == '/') dirLength--; /*"/run/x/" is "/run/x"*/
    int slash = !(dirLength == 1 && dir[0] == '/');
    size_t needed = dirLength + slash + strlen(HIPE_FIFO_NAME_PREFIX) + 32 + strlen(suffix) + 1;
    if(needed > path_size) { errno = ENAMETOOLONG; return -1; }

    for(int attempt = 0; attempt < HIPE_FIFO_NAME_ATTEMPTS; attempt++) {
        unsigned char bits[16];
        if(fill_random(bits, sizeof bits) < 0) return -1;
        char* p = path_out;
        memcpy(p, dir, dirLength); p += dirLength;
        if(slash) *p++ = '/';
        p += sprintf(p, "%s", HIPE_FIFO_NAME_PREFIX);
        for(int i = 0; i < 16; i++) p += sprintf(p, "%02x", bits[i]);
        strcpy(p, suffix);

        if(mkfifo(path_out, 0660) < 0) {
            if(errno == EEXIST) continue; /*never remove what's there: try another name*/
            int e = errno; path_out[0] = '\0'; errno = e; return -1;
        }
        /*mkfifo's mode is narrowed by the umask: set 0660 itself. Through a descriptor, so it is
         *this FIFO that gets the mode even if the name were swapped for something else meanwhile.
         *(A non-blocking read open of a FIFO succeeds without a writer, and wakes nobody.)*/
        int fd = open(path_out, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
        struct stat st;
        int e = 0;
        if(fd < 0) e = errno;
        else if(fstat(fd, &st) < 0) e = errno;
        else if(!S_ISFIFO(st.st_mode) || st.st_uid != geteuid()) e = EEXIST; /*not the one made here*/
        else if(fchmod(fd, 0660) < 0) e = errno;
        if(fd >= 0) close(fd);
        if(!e) return 0;
        if(fd >= 0 && e != EEXIST) unlink(path_out); /*ours, but unusable*/
        path_out[0] = '\0';
        errno = e;
        return -1;
    }
    path_out[0] = '\0';
    errno = EEXIST;
    return -1;
}

