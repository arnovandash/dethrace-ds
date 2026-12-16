#include <nds.h>
#include <fat.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "dethrace_scancodes.h"
#include "f3d_backend.h"
#include "harness/config.h"
#include "harness/hooks.h"
#include "harness/trace.h"

static volatile br_uint_32 nds_vblank_ms = 0;
static int bg_main = -1;
static u16* bg_main_gfx = NULL;
static u16 nds_pal_mirror[256] = { 0 };
static void (*gKeyHandler_func)(void) = NULL;
static br_uint_32 key_state[8] = { 0 };
static br_uint_32 prev_keys = 0;
static br_pixelmap* last_screen_src = NULL;

static void nds_on_vblank(void) {
    nds_vblank_ms += 17;
}

static void nds_debug_log(const char* s) {
    volatile u8* out = (volatile u8*)0x04FFFA1C;
    while (*s) {
        *out = (u8)*s++;
    }
    *out = '\n';
}

static void set_scancode(int scancode, int pressed) {
    if (pressed) {
        key_state[scancode >> 5] |= (1u << (scancode & 31));
    }
}

static void NDS_ProcessWindowMessages(void) {
    scanKeys();
    br_uint_32 held = keysHeld();
    memset(key_state, 0, sizeof(key_state));

    set_scancode(SCANCODE_UP, (held & (KEY_UP | KEY_A)) != 0);
    set_scancode(SCANCODE_DOWN, (held & (KEY_DOWN | KEY_B)) != 0);
    set_scancode(SCANCODE_LEFT, (held & KEY_LEFT) != 0);
    set_scancode(SCANCODE_RIGHT, (held & KEY_RIGHT) != 0);
    set_scancode(SCANCODE_SPACE, (held & KEY_Y) != 0);
    set_scancode(SCANCODE_RETURN, (held & KEY_START) != 0);
    set_scancode(SCANCODE_BACK, (held & KEY_SELECT) != 0);
    set_scancode(SCANCODE_ESCAPE, (held & KEY_X) != 0);
    set_scancode(SCANCODE_C, (held & (KEY_L | KEY_R)) != 0);

    if (held != prev_keys && gKeyHandler_func != NULL) {
        gKeyHandler_func();
    }
    prev_keys = held;
}

static void NDS_Sleep(br_uint_32 dwMilliseconds) {
    br_uint_32 target = nds_vblank_ms + dwMilliseconds;
    while ((int32_t)(nds_vblank_ms - target) < 0) {
        swiWaitForVBlank();
    }
}

static br_uint_32 NDS_GetTicks(void) {
    return nds_vblank_ms;
}

static int NDS_ShowCursor(int show) {
    (void)show;
    return 0;
}

static int NDS_SetWindowPos(void* hWnd, int x, int y, int nWidth, int nHeight) {
    (void)hWnd;
    (void)x;
    (void)y;
    (void)nWidth;
    (void)nHeight;
    return 1;
}

static void NDS_DestroyWindow(void) {
}

static void NDS_SetKeyHandler(void (*handler_func)(void)) {
    gKeyHandler_func = handler_func;
}

static void NDS_GetKeyboardState(br_uint_32* buffer) {
    memcpy(buffer, key_state, sizeof(key_state));
}

static int NDS_GetMouseButtons(int* pButton1, int* pButton2) {
    if (keysHeld() & KEY_TOUCH) {
        *pButton1 = 1;
        *pButton2 = 0;
    } else {
        *pButton1 = 0;
        *pButton2 = 0;
    }
    return 0;
}

static int NDS_GetMousePosition(int* pX, int* pY) {
    if (keysHeld() & KEY_TOUCH) {
        touchPosition touch;
        touchRead(&touch);
        *pX = (int)((touch.px * 320) / 256);
        *pY = (int)((touch.py * 200) / 192);
    } else {
        *pX = 0;
        *pY = 0;
    }
    return 0;
}

static int NDS_ShowErrorMessage(char* title, char* message) {
    char buf[192];
    snprintf(buf, sizeof(buf), "DRDS|ERR|%s: %s", title ? title : "", message ? message : "");
    nds_debug_log(buf);
    printf("\nERR [%s]: %s\n", title ? title : "", message ? message : "");
    printf("Press START to exit...\n");
    while (1) {
        swiWaitForVBlank();
        scanKeys();
        if (keysDown() & KEY_START) {
            break;
        }
    }
    return 0;
}

static void NDS_CreateWindow(const char* title, int nWidth, int nHeight, tHarness_window_type window_type) {
    (void)title;
    (void)nWidth;
    (void)nHeight;
    (void)window_type;
    videoSetMode(MODE_5_3D);
    vramSetBankD(VRAM_D_MAIN_BG_0x06000000);
    bg_main = bgInit(2, BgType_Bmp8, BgSize_B8_256x256, 0, 0);
    bg_main_gfx = bgGetGfxPtr(bg_main);
    memset(bg_main_gfx, 0, 256 * 256);
    bgSetPriority(2, 0);
    bgSetPriority(0, 1);
}

static void NDS_Swap(br_pixelmap* back_buffer) {
    last_screen_src = back_buffer;
    if (bg_main_gfx == NULL || back_buffer == NULL || back_buffer->pixels == NULL) {
        return;
    }
    const u8* src = (const u8*)back_buffer->pixels;
    int sw = back_buffer->width;
    int sh = back_buffer->height;
    int row_bytes = back_buffer->row_bytes;
    // Scale/blit onto 256x192 8bpp bitmap (stride 256 bytes = 128 u16s)
    for (int y = 0; y < 192; y++) {
        int sy = (y * sh) / 192;
        const u8* srow = src + sy * row_bytes;
        u16* drow = bg_main_gfx + (y * 128);
        for (int x = 0; x < 256; x += 2) {
            int sx0 = (x * sw) / 256;
            int sx1 = ((x + 1) * sw) / 256;
            drow[x >> 1] = (u16)srow[sx0] | ((u16)srow[sx1] << 8);
        }
    }
}

static void NDS_Renderer_Present(br_pixelmap* src) {
    NDS_Swap(src);
}

static void NDS_PaletteChanged(br_colour entries[256]) {
    for (int i = 0; i < 256; i++) {
        u8 r = BR_RED(entries[i]) >> 3;
        u8 g = BR_GRN(entries[i]) >> 3;
        u8 b = BR_BLU(entries[i]) >> 3;
        u16 c = RGB15(r, g, b);
        nds_pal_mirror[i] = c;
        BG_PALETTE[i] = c;
    }
    if (last_screen_src != NULL) {
        NDS_Swap(last_screen_src);
    }
}

const u16* NDS_GetPaletteBGR555(void) {
    return nds_pal_mirror;
}

static void* NDS_GL_GetProcAddress(const char* name) {
    (void)name;
    return NULL;
}

static void NDS_GetViewport(int* x, int* y, float* width_multiplier, float* height_multiplier) {
    *x = 0;
    *y = 0;
    *width_multiplier = 1.0f;
    *height_multiplier = 1.0f;
}

static int NDS_Platform_Init(tHarness_platform* platform) {
    f3d_backend_init();
    f3d_backend_set_vram_banks(F3D_VRAM_A | F3D_VRAM_C, F3D_VRAM_E | F3D_VRAM_F | F3D_VRAM_G);
    {
        f3d_render_config cfg = {
            .clear_color = RGB15(10, 14, 22),
            .clear_transparent = false,
            .w_buffer = true,
            .skip_hw_counts = false,
        };
        f3d_backend_configure(&cfg);
    }

    videoSetModeSub(MODE_0_2D);
    vramSetBankH(VRAM_H_SUB_BG);
    consoleInit(NULL, 0, BgType_Text4bpp, BgSize_T_256x256, 15, 0, false, true);

    irqSet(IRQ_VBLANK, nds_on_vblank);
    irqEnable(IRQ_VBLANK);

    fatInitDefault();
    if (access("fat:/CARMA/DATA/GENERAL.TXT", F_OK) == 0) {
        chdir("fat:/CARMA");
    }

    printf("DETHRACE-NDS (Real Engine) Boot\n");
    nds_debug_log("DRDS|NDS_Platform_Init|ok");

    platform->ProcessWindowMessages = NDS_ProcessWindowMessages;
    platform->Sleep = NDS_Sleep;
    platform->GetTicks = NDS_GetTicks;
    platform->ShowCursor = NDS_ShowCursor;
    platform->SetWindowPos = NDS_SetWindowPos;
    platform->DestroyWindow = NDS_DestroyWindow;
    platform->SetKeyHandler = NDS_SetKeyHandler;
    platform->GetKeyboardState = NDS_GetKeyboardState;
    platform->GetMousePosition = NDS_GetMousePosition;
    platform->GetMouseButtons = NDS_GetMouseButtons;
    platform->ShowErrorMessage = NDS_ShowErrorMessage;
    platform->CreateWindow_ = NDS_CreateWindow;
    platform->Swap = NDS_Swap;
    platform->Renderer_Present = NDS_Renderer_Present;
    platform->PaletteChanged = NDS_PaletteChanged;
    platform->GL_GetProcAddress = NDS_GL_GetProcAddress;
    platform->GetViewport = NDS_GetViewport;
    return 0;
}

const tPlatform_bootstrap NDS_bootstrap = {
    "nds",
    "Nintendo DS (BlocksDS libnds)",
    ePlatform_cap_software,
    NDS_Platform_Init,
};
