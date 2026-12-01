/*
 * OpenBOR - http://www.chronocrash.com
 * All rights reserved. See LICENSE in OpenBOR root for license details.
 *
 * Damon V. Caskey
 * 2026-12-01
 * Versioned, portable storage for a completed input segment. File operations
 * never select an input source, execute hooks, or restore game-world state.
 */
#ifndef OPENBOR_INPUT_RECORDING_FILE_H
#define OPENBOR_INPUT_RECORDING_FILE_H

#include "input_recording.h"
#include <stdio.h>

enum
{
    INPUT_RECORDING_FILE_VERSION = 1,
    INPUT_RECORDING_FILE_SOURCE_SCHEMA = 1,
    INPUT_RECORDING_FILE_HEADER_SIZE = 64
};

typedef enum e_input_recording_file_status
{
    INPUT_RECORDING_FILE_OK = 0,
    INPUT_RECORDING_FILE_INVALID_ARGUMENT,
    INPUT_RECORDING_FILE_INVALID_STATE,
    INPUT_RECORDING_FILE_UNSUPPORTED_HOST,
    INPUT_RECORDING_FILE_UNSUPPORTED_FORMAT,
    INPUT_RECORDING_FILE_INVALID_DATA,
    INPUT_RECORDING_FILE_TRUNCATED,
    INPUT_RECORDING_FILE_CHECKSUM_MISMATCH,
    INPUT_RECORDING_FILE_TRAILING_DATA,
    INPUT_RECORDING_FILE_IO_ERROR,
    INPUT_RECORDING_FILE_OUT_OF_MEMORY
} e_input_recording_file_status;

/* Both functions borrow an already-open binary stream and never close it.
 * Write requires a stopped, valid segment and fresh/truncated output from
 * the current position. Validation precedes the first output byte. Success
 * includes fflush(), but not fclose(), durable storage, or atomic path
 * replacement. An I/O error can leave partial output owned by the caller.
 *
 * Read requires stable, seekable binary input from the current position to
 * EOF. It verifies the header, payload length, CRCs, and exact EOF before any
 * file-count-driven allocation, then decodes and verifies the payload again.
 * The stream position is unspecified on failure; it is at EOF on success.
 * The initialized destination must be inactive with no staged capture and
 * no attached observer or borrowing replay cursor. Every failure preserves
 * its prior values and allocations. Successful replacement advances its
 * generation without wrapping and publishes a stopped, fully owned segment.
 *
 * Source schema 1 fixes current input enums, flag meanings and key/controller
 * dimensions. Binding integers are opaque values interpreted by a compatible
 * backend; changing their meaning requires a source-schema revision. Valid
 * portable containers still require compatible engine/module configuration
 * and an equivalent world supplied by their caller. They are not world
 * checkpoints or net packets.
 */
e_input_recording_file_status input_recording_file_write(FILE *stream,
    const s_input_recording *recording);
e_input_recording_file_status input_recording_file_read(FILE *stream,
    s_input_recording *recording);
const char *input_recording_file_status_string(e_input_recording_file_status status);

#endif
