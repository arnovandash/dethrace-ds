#include "brender.h"
#include "host.h"
#include <stddef.h>

void* BR_RESIDENT_ENTRY HostImageLoad(char* name) {
    (void)name;
    return NULL;
}

void BR_RESIDENT_ENTRY HostImageUnload(void* image) {
    (void)image;
}

void* BR_RESIDENT_ENTRY HostImageLookupName(void* img, char* name, br_uint_32 hint) {
    (void)img;
    (void)name;
    (void)hint;
    return NULL;
}

void* BR_RESIDENT_ENTRY HostImageLookupOrdinal(void* img, br_uint_32 ordinal) {
    (void)img;
    (void)ordinal;
    return NULL;
}

void* BR_EXPORT BrDrv1GLBegin(char* arguments) {
    (void)arguments;
    return NULL;
}

void* BR_EXPORT BrDrv1SoftPrimBegin(char* arguments) {
    (void)arguments;
    return NULL;
}

void* BR_EXPORT BrDrv1SoftRendBegin(char* arguments) {
    (void)arguments;
    return NULL;
}
