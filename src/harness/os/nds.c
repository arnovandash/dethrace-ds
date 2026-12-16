#include "harness/os.h"

#include <dirent.h>
#include <libgen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static DIR* directory_iterator = NULL;
static char name_buf[512];

void OS_InstallSignalHandler(char* program_name) {
    (void)program_name;
}

void OS_RemoveSignalHandler(void) {
}

char* OS_GetFirstFileInDirectory(char* path) {
    if (directory_iterator != NULL) {
        closedir(directory_iterator);
        directory_iterator = NULL;
    }
    directory_iterator = opendir(path);
    if (directory_iterator == NULL) {
        return NULL;
    }
    return OS_GetNextFileInDirectory();
}

char* OS_GetNextFileInDirectory(void) {
    struct dirent* entry;
    if (directory_iterator == NULL) {
        return NULL;
    }
    while ((entry = readdir(directory_iterator)) != NULL) {
        if (entry->d_type == DT_REG || entry->d_type == DT_UNKNOWN) {
            strncpy(name_buf, entry->d_name, sizeof(name_buf) - 1);
            name_buf[sizeof(name_buf) - 1] = '\0';
            return name_buf;
        }
    }
    closedir(directory_iterator);
    directory_iterator = NULL;
    return NULL;
}

FILE* OS_fopen(const char* pathname, const char* mode) {
    FILE* f = fopen(pathname, mode);
    if (f != NULL) {
        return f;
    }
    char dir_buf[512];
    char base_buf[512];
    strncpy(dir_buf, pathname, sizeof(dir_buf) - 1);
    dir_buf[sizeof(dir_buf) - 1] = '\0';
    strncpy(base_buf, pathname, sizeof(base_buf) - 1);
    base_buf[sizeof(base_buf) - 1] = '\0';

    char* pDirName = dirname(dir_buf);
    char* pBaseName = basename(base_buf);
    DIR* pDir = opendir(pDirName);
    if (pDir == NULL) {
        return NULL;
    }
    for (struct dirent* pDirent = readdir(pDir); pDirent != NULL; pDirent = readdir(pDir)) {
        if (strcasecmp(pBaseName, pDirent->d_name) == 0) {
            char resolved[512];
            snprintf(resolved, sizeof(resolved), "%s/%s", pDirName, pDirent->d_name);
            f = fopen(resolved, mode);
            break;
        }
    }
    closedir(pDir);
    return f;
}

size_t OS_ConsoleReadPassword(char* pBuffer, size_t pBufferLen) {
    (void)pBuffer;
    (void)pBufferLen;
    return 0;
}

char* OS_Dirname(const char* path) {
    strncpy(name_buf, path, sizeof(name_buf) - 1);
    name_buf[sizeof(name_buf) - 1] = '\0';
    return dirname(name_buf);
}

char* OS_Basename(const char* path) {
    strncpy(name_buf, path, sizeof(name_buf) - 1);
    name_buf[sizeof(name_buf) - 1] = '\0';
    return basename(name_buf);
}

char* OS_GetWorkingDirectory(char* argv0) {
    (void)argv0;
    if (access("fat:/CARMA/DATA/RACES/CITYA1.TXT", F_OK) == 0) {
        return "fat:/CARMA";
    }
    return ".";
}

int OS_GetPrefPath(char* dest, char* name) {
    (void)name;
    strcpy(dest, ".");
    return 0;
}

int OS_GetAdapterAddress(char* name, void* pSockaddr_in) {
    (void)name;
    (void)pSockaddr_in;
    return 0;
}

int OS_InitSockets(void) {
    return 0;
}

void OS_CleanupSockets(void) {
}

int OS_GetLastSocketError(void) {
    return 0;
}

int OS_SetSocketNonBlocking(int socket) {
    (void)socket;
    return 0;
}

int OS_CloseSocket(int socket) {
    (void)socket;
    return 0;
}
