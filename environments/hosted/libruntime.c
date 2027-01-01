/*
 * libruntime.c: the C half of the runtime for the `hosted` environment.
 *
 * Compiled by the toolchain for the target's triple, together with the
 * program's generated code. Serves every target of this environment.
 *
 * The toolchain must define XENON_ENTRY_ARGUMENTS (1 or 0, from the target's
 * `entry_arguments`). Link with the system math library (-lm on Linux),
 * because the math hooks below call it.
 */
#include "libruntime.h"

#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef XENON_ENTRY_ARGUMENTS
#error "XENON_ENTRY_ARGUMENTS must be defined by the toolchain (0 or 1)"
#endif

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

/* Panic exit status. The spec only requires it to be non-zero. */
#define XENON_PANIC_STATUS 1

void xenon__print(const uint8_t *bytes, size_t length) {
    fwrite(bytes, 1, length, stdout);
}

_Noreturn void xenon__exit(int32_t code) {
    exit((int)code);
}

_Noreturn void xenon__panic(const uint8_t *bytes, size_t length) {
    fprintf(stderr, "\n--- XENON RUNTIME PANIC ---\n");
    fprintf(stderr, "The application encountered an unrecoverable error and aborted.\n\n");
    fprintf(stderr, "Reason: ");
    
    if (bytes && length > 0) {
        // Write the message safely (may contain embedded nulls)
        fwrite(bytes, 1, length, stderr);
    } else {
        fprintf(stderr, "[No panic message provided]");
    }
    
    fprintf(stderr, "\n---------------------------\n");
    exit(101);
}

/* ---- Math hooks ---- */

double xenon__sqrt(double x)  { return sqrt(x); }
float  xenon__sqrtf(float x)  { return sqrtf(x); }
double xenon__exp(double x)   { return exp(x); }
float  xenon__expf(float x)   { return expf(x); }
double xenon__pow(double base, double exponent) { return pow(base, exponent); }
float  xenon__powf(float base, float exponent)  { return powf(base, exponent); }

/* ---- String support functions ---- */

/* Panics with a message that is a C string literal. */
#define XENON_PANIC_LITERAL(text) \
    xenon__panic((const uint8_t *)(text), sizeof(text) - 1)

_Bool xenon__str_eq(const uint8_t *a, size_t a_length,
                    const uint8_t *b, size_t b_length) {
    if (a_length != b_length) return 0;
    /* memcmp must not see a NULL pointer, even for a length of 0. */
    if (a_length == 0) return 1;
    return memcmp(a, b, a_length) == 0;
}

/* Position `p` (at most `length`) starts a character: it is the end of the
 * string, or the byte there is not a UTF-8 continuation byte (10xxxxxx). */
static _Bool xenon__str_boundary(const uint8_t *bytes, size_t length, size_t p) {
    return p == length || (bytes[p] & 0xC0u) != 0x80u;
}

const uint8_t *xenon__str_substr(const uint8_t *bytes, size_t length,
                                 size_t start, size_t count) {
    /* Written to avoid overflow in start + count. */
    if (start > length || count > length - start) {
        XENON_PANIC_LITERAL("str.substr: range out of bounds");
    }
    if (!xenon__str_boundary(bytes, length, start) ||
        !xenon__str_boundary(bytes, length, start + count)) {
        XENON_PANIC_LITERAL("str.substr: range splits a multi-byte character");
    }
    return start == 0 ? bytes : bytes + start; /* no arithmetic on NULL */
}

int main(int argc, char **argv) {
#ifdef _WIN32
    /* The spec promises the same bytes on every target: "\n" stays "\n". */
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
#endif

    int32_t status;

#if XENON_ENTRY_ARGUMENTS
    status = xenon__entry((size_t)argc, (uint8_t **)argv);

#else
    (void)argc;
    (void)argv;
    status = xenon__entry(0, NULL);
#endif

    if (status < 0 || status > 255) {
        XENON_PANIC_LITERAL("main: exit status out of range 0 to 255");
    }

    return (int)status;
}

