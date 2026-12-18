/* paths.c — where the files of Malban's programs are on a tidy card, put in at the link
 * (-Wl,--wrap=__fopen -Wl,--wrap=__chdir: his library's names for fopen and chdir), so his
 * sources stay as they are. His programs open everything at the card's top ("models/tank.obj",
 * "vectrex.ini", "vectrex/BEDLAM.BIN"); on this card:
 *
 *   vectrexInterface.ini   config/                  his library's settings
 *   vectrex/...            roms/vectrex/            the cartridges, the same the SDK's emulator plays
 *   anything else          gamedata/<PATHS_HOME>/   the program's own: models, sounds, settings, states
 *
 * What is to be read and is not there is looked for where he puts it, so a card of his works.
 * HIS fopen GOES INTO EACH FOLDER OF A PATH AND BACK OUT OF IT, from the folder it is in: the
 * paths are given from the top, and only while the program is at the top. His programs leave
 * it for "vectrex" alone, and come back with "..": one step there, two here. */
#include <stdio.h>
#include <string.h>
#include "baremetal/ff.h"

#ifndef PATHS_HOME
#error "PATHS_HOME: the program's folder under gamedata/"
#endif
#define PATHS_MAX 128

extern FILE *__real___fopen(const char *name, const char *mode);
extern int __real___chdir(char *dir);
extern void initFileSystem(void);
static int s_in_cartridges;

static int there(const char *path)
{
    FILINFO info;
    return f_stat(path, &info) == FR_OK;
}

static void make_folders(const char *path)
{
    char dir[PATHS_MAX];
    for (unsigned i = 0; path[i] && i < sizeof dir - 1; i++) {
        if (path[i] == '/' && i > 0) { memcpy(dir, path, i); dir[i] = 0; f_mkdir(dir); }
    }
}

FILE *__wrap___fopen(const char *name, const char *mode)
{
    char to[PATHS_MAX];
    const char *folder = "gamedata/" PATHS_HOME "/", *rest = name;
    if (!name || !name[0] || name[0] == '/' || name[0] == '.' || s_in_cartridges) return __real___fopen(name, mode);
    initFileSystem();
    if (strcmp(name, "vectrexInterface.ini") == 0) folder = "config/";
    else if (strncmp(name, "vectrex/", 8) == 0) folder = "roms/vectrex/", rest = name + 8;
    if (strlen(folder) + strlen(rest) >= sizeof to) return __real___fopen(name, mode);
    strcpy(to, folder);
    strcat(to, rest);
    if (mode[0] == 'r') return __real___fopen(there(to) || !there(name) ? to : name, mode);
    make_folders(to);
    return __real___fopen(to, mode);
}

int __wrap___chdir(char *dir)
{
    if (s_in_cartridges && strcmp(dir, "..") == 0) { s_in_cartridges = 0; return __real___chdir("/"); }
    if (!s_in_cartridges && strcmp(dir, "vectrex") == 0) {
        initFileSystem();
        s_in_cartridges = 1;
        return __real___chdir(there("roms/vectrex") ? "/roms/vectrex" : "/vectrex");
    }
    return __real___chdir(dir);
}
