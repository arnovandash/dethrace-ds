#include "smackw32/smackw32.h"
#include <stddef.h>

Smack* SMACK_CALL SmackOpen(const char* name, unsigned int flags, unsigned int extrabuf) {
    (void)name;
    (void)flags;
    (void)extrabuf;
    return NULL;
}

int SMACK_CALL SmackSoundUseDirectSound(void* dd) {
    (void)dd;
    return 0;
}

void SMACK_CALL SmackToBuffer(Smack* smack, unsigned int left, unsigned int top, unsigned int pitch, unsigned int destheight, void* buf, unsigned int flags) {
    (void)smack;
    (void)left;
    (void)top;
    (void)pitch;
    (void)destheight;
    (void)buf;
    (void)flags;
}

int SMACK_CALL SmackDoFrame(Smack* smack) {
    (void)smack;
    return 0;
}

void SMACK_CALL SmackNextFrame(Smack* smack) {
    (void)smack;
}

int SMACK_CALL SmackWait(Smack* smack) {
    (void)smack;
    return 0;
}

void SMACK_CALL SmackClose(Smack* smack) {
    (void)smack;
}
