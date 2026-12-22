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

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Header for functions common to both the Hipe server and API code.
 * The same version of this file must be used for both processes.
 * This means functions used for encoding and decoding instructions intended for
 * transmission across the GUI bridge, for example.
 *
 * BEWARE: the same file is symlinked to the libhipe source directory. Do not
 * delete the original!
 **/

#ifndef COMMON_H
#define COMMON_H

#define _HIPE_ARG_WIDTH 8 
/*number of bytes needed to encode the length of an argument*/

#define PREAMBLE_LENGTH (1+8+8+(_HIPE_ARG_WIDTH * HIPE_NARGS)) 
/*number of bytes you need to read before you can determine the total instruction length.*/

#include <stdint.h>
#include <sys/types.h>

#include "hipe_instruction.h"


int default_runtime_dir(char path_ret[], size_t buffer_size);
/* Determines a suitable default runtime path for storing files shared between
the server and clients, copies the path (including trailing slash) into passed
array pathRet (with maximum array size given), and returns the character length
of the path (not counting the final null-terminator).
Returns -1 if bufferSize is too small to fit the path.
 */


#define HIPE_FIFO_SUFFIX_MAX 32 /*longest suffix a FIFO's name may have, in bytes*/
#define HIPE_FIFO_NAME_PREFIX "hipe-" /*starts every FIFO's name, so a user can tell where files in e.g. /tmp came from*/

const char* hipe_fifo_dir(void);
/* The folder FIFOs are made in: $HIPE_FIFO_DIR if set and not empty, else $XDG_RUNTIME_DIR, else /tmp. */

int hipe_fifo_suffix_ok(const char* suffix);
/* 1 if suffix may end a FIFO's name: at most HIPE_FIFO_SUFFIX_MAX bytes, no '/' and no control characters. */

int hipe_fifo_create(const char* dir, const char* suffix, char* path_out, size_t path_size);
/* Makes a FIFO in dir named HIPE_FIFO_NAME_PREFIX, 128 random bits as 32 lowercase hex digits, then suffix (NULL or "" for none), with
 * mode 0660 whatever the umask. A taken name is retried with a new one a few times; nothing is ever removed first.
 * Returns 0 with the path in path_out, or -1 with errno: ENAMETOOLONG (path_size too small), EINVAL (bad suffix),
 * EEXIST (no free name found), or mkfifo()'s. Used by hiped for HIPE_OP_REQUEST_FIFO; hipe_fifo_suffix_ok() also by libhipe. */


/**
 * instruction_decoder struct-based class.
 * - To instantiate: allocate an instruction_decoder instance and call
 *   instruction_decoder_init() on it.
 * - To re-use: call instruction_decoder_clear on the instance to reset it to a
 *   clean state.
 * - To destroy: call instruction_decoder_clear then free the struct instance
 *   from memory.
 * - To use: call instruction_decoder_feed() to feed characters into the
 *   decoder until instruction_decoder_iscomplete() returns true. Then read
 *   the decoded instruction in the output variable.
 **/

struct _instruction_decoder {
    char preamble[PREAMBLE_LENGTH];

    unsigned int instruction_chars_read;
    /* number of characters of the instruction that have been read in so far.
     * Once this reaches the predefined preamble length, we have collected enough information to
     * determine the total instruction length and allocate a full-sized array accordingly.*/

    hipe_instruction output;
};
typedef struct _instruction_decoder instruction_decoder;

void instruction_decoder_init(instruction_decoder*);
/*analogous to an object constructor. Must be called on any new
  instruction_decoder instance before first use.*/

void instruction_decoder_clear(instruction_decoder*);
/*must be called before freeing memory associated with an instruction_decoder
  instance, or to reset an instance to a clean state for reuse.*/

size_t instruction_decoder_feed(instruction_decoder*, char* buffer, size_t bufferLen);
/*feed the next character(s) into the decoder.
  Always returns a value >=1 indicating the number of incoming characters in buffer
  that were consumed before the function returned. The starting position of the buffer
  should then be incremented by this offset before calling the function again.
*/

short instruction_decoder_iscomplete(instruction_decoder*);
/*use this to check if the complete instruction has been read and decoded.
  If it returns true, the completed instruction may be read from the output
  member variable.*/



void decodeInstructionPreamble(const char* preamble, char* opcode, uint64_t* requestor, hipe_loc* location, uint64_t arglen[]);




/**
 * instruction_encoder struct-based class.
 * - To instantiate: allocate an instruction_encoder instance and call
 *   instruction_encoder_init()
 * - To destroy: call instruction_encoder_clear() and then de-allocate the
 *   instruction_encoder struct.
 * - To use: call instruction_encoder_encodeinstruction() on the struct
 *   instance. The struct is populated with encoded output for transmission
 *   over a socket or network connection.
 * - To re-use: call instruction_encoder_clear() on the struct instance.
 **/

struct _instruction_encoder {
    unsigned char* encoded_output;
    size_t encoded_length;
};
typedef struct _instruction_encoder instruction_encoder;

void instruction_encoder_init(instruction_encoder*);
/*equivalent to a constructor for an instruction_encoder object.
  Must be called in initialise the struct.*/

void instruction_encoder_clear(instruction_encoder*);
/*clears the contents of an instruction_encoder struct for re-use,
  or to free memory prior to destruction.*/

void instruction_encoder_encodeinstruction(instruction_encoder*, hipe_instruction);





/**
 * location number allocation (client side; see doc/design/location-numbering.md)
 * - Location numbers are allocated by the client library, per session. The server never makes one up.
 * - 0 is the body element. Numbers never have the top bit set (reserved).
 * - The server accepts any free number; the lowest free numbers are used first to keep its table compact.
 **/

typedef struct {
    unsigned char* bits; //bit n-1 is set when location number n is in use
    size_t size;         //bytes in bits
    size_t firstVacantByte; //no byte before this one has a free bit
} hipe_loc_pool;
//A client session's pool of location numbers. Numbers count from 1 (0 is the body), and the lowest free ones are
//used first. Freeing a number here only makes it reusable on the client side: the server must be told too.

void hipe_loc_pool_init(hipe_loc_pool* pool);
void hipe_loc_pool_clear(hipe_loc_pool* pool); //releases the pool's memory
hipe_loc hipe_loc_pool_allocate(hipe_loc_pool* pool); //the lowest free number
hipe_loc hipe_loc_pool_allocate_run(hipe_loc_pool* pool, size_t count); //the first of the lowest run of count free numbers
void hipe_loc_pool_free(hipe_loc_pool* pool, hipe_loc n);




#endif
#ifdef __cplusplus
}
#endif
