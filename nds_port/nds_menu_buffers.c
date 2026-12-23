#include "nds_menu_buffers.h"
#include <nds.h>

static u8 in_use[2];

static u8* buffer_start(int which) {
    return (u8*)VRAM_B + (which == NDS_BUFFER_FLIC ? 0 : NDS_FLIC_BUFFER_SIZE);
}

void* NDS_BufferAlloc(int which, int size) {
    int room = which == NDS_BUFFER_FLIC ? NDS_FLIC_BUFFER_SIZE : 0x20000 - NDS_FLIC_BUFFER_SIZE;
    if (in_use[which] || size > room) {
        return NULL;
    }
    vramSetBankB(VRAM_B_LCD);
    in_use[which] = 1;
    return buffer_start(which);
}

int NDS_BufferFree(void* p) {
    for (int i = 0; i < 2; i++) {
        if (p == buffer_start(i)) {
            in_use[i] = 0;
            return 1;
        }
    }
    return 0;
}

void NDS_BufferCopy(void* dst, const void* src, int size) {
    if ((u32)dst < (u32)VRAM_B || (u32)dst >= (u32)VRAM_B + 0x20000 || (((u32)dst | (u32)src) & 1)) {
        memmove(dst, src, size);
        return;
    }
    volatile u16* d = dst;
    const u16* s = src;
    for (int n = size >> 1; n > 0; n--) {
        *d++ = *s++;
    }
    if (size & 1) {
        *d = *(const u8*)s;
    }
}

void NDS_BufferRead(void* dst, int size, FILE* f) {
    static u16 part[1024];
    u8* d = dst;
    while (size > 0) {
        int n = size < (int)sizeof(part) ? size : (int)sizeof(part);
        n = fread(part, 1, n, f);
        if (n <= 0) {
            return;
        }
        NDS_BufferCopy(d, part, n);
        d += n;
        size -= n;
    }
}
