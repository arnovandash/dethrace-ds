#ifndef NDS_MENU_BUFFERS_H
#define NDS_MENU_BUFFERS_H
#include <stdio.h>

// Video memory bank B is not used for drawing. Its 128 KB hold the two big buffers of the menus, which
// during a race no longer fit in main memory. Video memory ignores single byte writes: fill these
// buffers only with the two functions below. Reading is normal.
enum {
    NDS_BUFFER_FLIC,
    NDS_BUFFER_SCREEN,
};
#define NDS_FLIC_BUFFER_SIZE 67072 // largest frame of all animations: 65600, plus the 128 byte file header

void* NDS_BufferAlloc(int which, int size); // NULL: in use or too small, take main memory instead
int NDS_BufferFree(void* p);                // 0: not one of these buffers
void NDS_BufferCopy(void* dst, const void* src, int size); // also for overlapping moves to a lower address
void NDS_BufferRead(void* dst, int size, FILE* f);
#endif
