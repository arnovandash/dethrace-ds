// Host tool: signed 16-bit mono samples on stdin, IMA ADPCM in the DS's own layout on stdout.
//   ima_encode sample   4-byte header (first value, step index), whole 8-sample words, best start index
//   ima_encode stream   no header, starts at 0/0: for music, decoded by nds_audio.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static const int step_table[89] = {
#include "ima_steps.h"
};
static const int index_table[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static int encode(int s, int* pred, int* index) {
    int step = step_table[*index], diff = s - *pred, code = 0, d = step >> 3;
    if (diff < 0) { code = 8; diff = -diff; }
    if (diff >= step) { code |= 4; diff -= step; d += step; }
    if (diff >= step >> 1) { code |= 2; diff -= step >> 1; d += step >> 1; }
    if (diff >= step >> 2) { code |= 1; d += step >> 2; }
    *pred += code & 8 ? -d : d;
    if (*pred > 32767) *pred = 32767;
    if (*pred < -32767) *pred = -32767;
    *index += index_table[code & 7];
    if (*index < 0) *index = 0;
    if (*index > 88) *index = 88;
    return code;
}

int main(int argc, char** argv) {
    int sample = argc > 1 && strcmp(argv[1], "sample") == 0;
    size_t cap = 1 << 20, n = 0, got;
    short* s = malloc(cap * 2);
    while ((got = fread(s + n, 2, cap - n, stdin)) > 0) {
        n += got;
        if (n == cap) s = realloc(s, (cap *= 2) * 2);
    }
    n &= ~(size_t)7;
    int pred = 0, index = 0;
    if (sample && n) {
        double best = 1e30;
        for (int i = 0; i <= 88; i++) {
            int p = s[0], x = i;
            double err = 0;
            for (size_t k = 0; k < n && k < 64; k++) { encode(s[k], &p, &x); err += (double)(s[k] - p) * (s[k] - p); }
            if (err < best) { best = err; index = i; }
        }
        pred = s[0];
        unsigned head = (unsigned)(pred & 0xFFFF) | (unsigned)index << 16;
        fwrite(&head, 4, 1, stdout);
    }
    for (size_t k = 0; k < n; k += 2) {
        int lo = encode(s[k], &pred, &index);
        putchar(lo | encode(s[k + 1], &pred, &index) << 4);
    }
    return 0;
}
