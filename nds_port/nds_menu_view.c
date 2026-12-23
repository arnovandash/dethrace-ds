// The menus are 320x200 and the DS shows 256x192. Squeezing drops every fifth column of the small letters, so
// menus are shown at full size, through a window that follows the selected item.
#include "dr_types.h"

extern tInterface_spec* gSpec;
extern int gCurrent_choice;
extern int gCurrent_mode;

static int menus_open = 0;
static int seen_menu = 0; // since the last race: the pictures between two menus keep the same window
static int last_x = 32, last_y = 4;

extern void NDS_LogMenu(int items, int flic);

int __real_DoInterfaceScreen(tInterface_spec* pSpec, int pOptions, int pCurrent_choice);

int __wrap_DoInterfaceScreen(tInterface_spec* pSpec, int pOptions, int pCurrent_choice) {
    menus_open++;
    seen_menu = 1;
    NDS_LogMenu(pSpec->number_of_mouse_areas, pSpec->first_opening_flic);
    int result = __real_DoInterfaceScreen(pSpec, pOptions, pCurrent_choice);
    menus_open--;
    return result;
}

static int follow(int pos, int from, int to, int view, int full) {
    if (to > pos + view) {
        pos = to - view;
    }
    if (from < pos) {
        pos = from;
    }
    return pos < 0 ? 0 : pos > full - view ? full - view : pos;
}

void NDS_MenuForget(void) {
    seen_menu = 0;
    last_x = 32;
    last_y = 4;
}

// Top left corner of the window, or 0 when there was no menu since the last race.
int NDS_MenuWindow(int* x, int* y) {
    if (menus_open == 0) {
        *x = last_x;
        *y = last_y;
        return seen_menu;
    }
    *x = 32;
    *y = 4;
    if (gSpec != NULL) {
        for (int i = 0; i < gSpec->number_of_mouse_areas; i++) {
            const tMouse_area* a = &gSpec->mouse_areas[i];
            if (a->new_choice == gCurrent_choice && (a->new_mode == gCurrent_mode || a->new_mode < 0)) {
                *x = follow(*x, a->left[0] - 4, a->right[0] + 4, 256, 320);
                *y = follow(*y, a->top[0] - 4, a->bottom[0] + 4, 192, 200);
                break;
            }
        }
    }
    last_x = *x;
    last_y = *y;
    return 1;
}
