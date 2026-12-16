#include "drmem.h"
#include "brender.h"
#include "errors.h"
#include "harness/trace.h"
#include <stdio.h>
#include <stdlib.h>

#ifdef __NDS__
#include <stdint.h>

static uint32_t nds_mem_bytes[256];
static uint32_t nds_mem_count[256];
static uint32_t nds_mem_total = 0;
static uint32_t nds_mem_peak = 0;

static void nds_mem_log(const char* s) {
    volatile uint8_t* out = (volatile uint8_t*)0x04FFFA1C;
    while (*s) {
        *out = (uint8_t)*s++;
    }
    *out = '\n';
}
#endif

// GLOBAL: CARM95 0x00513600
br_allocator gAllocator = { "Death Race", DRStdlibAllocate, DRStdlibFree, DRStdlibInquire, Claim4ByteAlignment };

// GLOBAL: CARM95 0x00513614
int gNon_fatal_allocation_errors = 0;

// Is 247 in DOS executable, last entry NULL
// GLOBAL: CARM95 0x00513618
char* gMem_names[] = {
    "",
    "BR_MEMORY_SCRATCH",
    "BR_MEMORY_PIXELMAP",
    "BR_MEMORY_PIXELS",
    "BR_MEMORY_VERTICES",
    "BR_MEMORY_FACES",
    "BR_MEMORY_GROUPS",
    "BR_MEMORY_MODEL",
    "BR_MEMORY_MATERIAL",
    "BR_MEMORY_MATERIAL_INDEX",
    "BR_MEMORY_ACTOR",
    "BR_MEMORY_PREPARED_VERTICES",
    "BR_MEMORY_PREPARED_FACES",
    "BR_MEMORY_LIGHT",
    "BR_MEMORY_CAMERA",
    "BR_MEMORY_BOUNDS",
    "BR_MEMORY_CLIP_PLANE",
    "BR_MEMORY_STRING",
    "BR_MEMORY_REGISTRY",
    "BR_MEMORY_TRANSFORM",
    "BR_MEMORY_RESOURCE_CLASS",
    "BR_MEMORY_FILE",
    "BR_MEMORY_ANCHOR",
    "BR_MEMORY_POOL",
    "BR_MEMORY_RENDER_MATERIAL",
    "BR_MEMORY_DATAFILE",
    "BR_MEMORY_IMAGE",
    "BR_MEMORY_IMAGE_ARENA",
    "BR_MEMORY_IMAGE_SECTIONS",
    "BR_MEMORY_IMAGE_NAMES",
    "BR_MEMORY_EXCEPTION_HANDLER",
    "BR_MEMORY_RENDER_DATA",
    "BR_MEMORY_TOKEN",
    "BR_MEMORY_TOKEN_MAP",
    "BR_MEMORY_OBJECT",
    "BR_MEMORY_OBJECT_DATA",
    "BR_MEMORY_DRIVER",
    "BR_MEMORY_LEXER",
    "BR_MEMORY_OBJECT_LIST",
    "BR_MEMORY_OBJECT_LIST_ENTRY",
    "BR_MEMORY_ENABLED_ACTORS",
    "BR_MEMORY_FMT_RESULTS",
    "BR_MEMORY_PREPARED_MODEL",
    "BR_MEMORY_ORDER_TABLE",
    "BR_MEMORY_TOKEN_VALUE",
    "BR_MEMORY_TOKEN_TEMPLATE",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "",
    "kMem_intf_pix_copy",
    "kMem_intf_pal_copy",
    "kMem_nodes_array",
    "kMem_sections_array",
    "kMem_key_names",
    "kMem_columns_z",
    "kMem_columns_x",
    "kMem_non_car_list",
    "kMem_simp_level",
    "kMem_crush_data",
    "kMem_crush_neighbours",
    "kMem_temp_fs",
    "kMem_error_pix_copy",
    "kMem_error_pal_copy",
    "kMem_flic_pal",
    "kMem_flic_data",
    "kMem_flic_data_2",
    "kMem_queued_flic",
    "kFlic_panel_pixels",
    "kMem_translations",
    "kMem_translations_text",
    "kMem_cur_pal_pixels",
    "kMem_render_pal_pixels",
    "kMem_scratch_pal_pixels",
    "kMem_shade_table_copy",
    "kMem_rear_screen_pixels",
    "kMem_rolling_letters",
    "kMem_intf_copy_areas",
    "kMem_strip_image",
    "kMem_strip_image_perm",
    "kMem_damage_clauses",
    "kMem_undamaged_vertices",
    "kMem_race_text_chunk",
    "kMem_race_text_str",
    "kMem_oppo_array",
    "kMem_oppo_text_chunk",
    "kMem_oppo_text_str",
    "kMem_br_font",
    "kMem_br_font_wid",
    "kMem_br_font_enc",
    "kMem_br_font_glyphs",
    "kMem_oppo_car_spec",
    "kMem_misc_string",
    "kMem_mac_host_buffer_1",
    "kMem_mac_host_buffer_2",
    "kMem_mac_net_details",
    "kMem_back_pixels",
    "kMem_quit_vfy_pixels",
    "kMem_quit_vfy_pal",
    "kMem_net_min_messages",
    "kMem_net_mid_messages",
    "kMem_net_max_messages",
    "kMem_net_pid_details",
    "kMem_net_car_spec",
    "kMem_dynamic_message",
    "kMem_player_list_join",
    "kMem_player_list_leave",
    "kMem_oppo_new_nodes",
    "kMem_oppo_new_sections",
    "kMem_cop_car_spec",
    "kMem_oppo_bit_per_node",
    "kMem_ped_action_list",
    "kMem_ped_sequences",
    "kMem_ped_array_stain",
    "kMem_ped_array",
    "kMem_ped_instructions",
    "kMem_ped_new_instruc",
    "kMem_pipe_model_geometry",
    "kMem_powerup_array",
    "kMem_powerup_float_parms",
    "kMem_powerup_int_parms",
    "kMem_drugs_palette",
    "kMem_pratcam_flic_array",
    "kMem_pratcam_flic_data",
    "kMem_pratcam_sequence_array",
    "kMem_pratcam_pixelmap",
    "kMem_video_pixels",
    "kMem_funk_prox_array",
    "kMem_new_mat_id",
    "kMem_new_mat_id_2",
    "kMem_new_mat_id_3",
    "kMem_special_volume",
    "kMem_special_screen",
    "kMem_new_special_vol",
    "kMem_saved_game",
    "kMem_new_save_game",
    "kMem_stor_space_pix",
    "kMem_stor_space_tab",
    "kMem_stor_space_mat",
    "kMem_stor_space_mod",
    "kMem_stor_space_save",
    "kMem_funk_spec",
    "kMem_groove_spec",
    "kMem_non_car_spec",
    "kMem_S3_scan_name",
    "kMem_S3_sound_header",
    "kMem_S3_sample",
    "kMem_S3_mac_channel",
    "kMem_S3_mac_path",
    "kMem_S3_sentinel",
    "kMem_S3_outlet",
    "kMem_S3_channel",
    "kMem_S3_descriptor",
    "kMem_S3_reverse_buffer",
    "kMem_S3_source",
    "kMem_S3_DOS_SOS_channel",
    "kMem_S3_PC_DOS_path",
    "kMem_S3_DOS_SOS_patch",
    "kMem_S3_DOS_SOS_song_structure",
    "kMem_S3_DOS_SOS_song_data",
    "kMem_S3_Windows_95_load_WAV_file",
    "kMem_S3_Windows_95_create_temp_buffer_space_to_reverse_sample",
    "kMem_S3_Windows_95_path",
    "kMem_DOS_HMI_file_open",
    "kMem_abuse_text",
    "kMem_action_replay_buffer",
    "kMem_misc",

#if defined(DETHRACE_3DFX_PATCH) && defined(DETHRACE_FIX_BUGS)
    // An extra resource class was added in the 3dfx patch to hold a scaled pixelmap's original size. This array should have
    // been added to, but wasn't. We dont know what the resource class name was.
    "kMem_pixelmap_scaled_dimensions"
#endif
};

// GLOBAL: CARM95 0x00537960
#ifdef DETHRACE_3DFX_PATCH
br_resource_class gStainless_classes[118];
#else
br_resource_class gStainless_classes[117];
#endif

// IDA: void __cdecl SetNonFatalAllocationErrors()
// FUNCTION: CARM95 0x00463d80
void SetNonFatalAllocationErrors(void) {

    gNon_fatal_allocation_errors = 1;
}

// IDA: void __cdecl ResetNonFatalAllocationErrors()
// FUNCTION: CARM95 0x00463d95
void ResetNonFatalAllocationErrors(void) {

    gNon_fatal_allocation_errors = 0;
}

// IDA: int __cdecl AllocationErrorsAreFatal()
// FUNCTION: CARM95 0x00463daa
int AllocationErrorsAreFatal(void) {
    return gNon_fatal_allocation_errors == 0;
}

// IDA: void __cdecl MAMSInitMem()
// FUNCTION: CARM95 0x00463dd3
void MAMSInitMem(void) {
    int i;
    FILE* f;
    tPath_name the_path;
}

// IDA: void __usercall PrintMemoryDump(int pFlags@<EAX>, char *pTitle@<EDX>)
// FUNCTION: CARM95 0x00463de4
void PrintMemoryDump(int pFlags, char* pTitle) {
#ifdef __NDS__
    (void)pFlags;
    char buf[160];
    snprintf(buf, sizeof(buf), "DRDS|MEM|[%s] total=%u peak=%u",
        pTitle ? pTitle : "", (unsigned)nds_mem_total, (unsigned)nds_mem_peak);
    nds_mem_log(buf);
    printf("%s (%uK)\n", pTitle ? pTitle : "", (unsigned)(nds_mem_total / 1024u));

    int used[256];
    int n = 0;
    for (int i = 0; i < 256; i++) {
        if (nds_mem_bytes[i] > 0) {
            used[n++] = i;
        }
    }
    for (int a = 0; a < n; a++) {
        for (int b = a + 1; b < n; b++) {
            if (nds_mem_bytes[used[b]] > nds_mem_bytes[used[a]]) {
                int tmp = used[a];
                used[a] = used[b];
                used[b] = tmp;
            }
        }
    }
    int limit = n < 20 ? n : 20;
    for (int i = 0; i < limit; i++) {
        int c = used[i];
        const char* name = (c < (int)COUNT_OF(gMem_names) && gMem_names[c][0] != '\0') ? gMem_names[c] : "UNKNOWN";
        snprintf(buf, sizeof(buf), "DRDS|MEM|  %s (%d): %u (%u)",
            name, c, (unsigned)nds_mem_bytes[c], (unsigned)nds_mem_count[c]);
        nds_mem_log(buf);
    printf("%s (%uK)\n", pTitle ? pTitle : "", (unsigned)(nds_mem_total / 1024u));
    }
#endif
}

// IDA: void* __cdecl DRStdlibAllocate(br_size_t size, br_uint_8 type)
// FUNCTION: CARM95 0x00463def
void* DRStdlibAllocate(br_size_t size, br_uint_8 type) {
    void* p;
    int i;
    char s[256];

    if (size == 0) {
        return NULL;
    } else {
#ifdef __NDS__
        uint32_t* hdr = (uint32_t*)malloc(size + 8);
        if (hdr != NULL) {
            hdr[0] = (uint32_t)size;
            hdr[1] = (uint32_t)type;
            nds_mem_bytes[type] += (uint32_t)size;
            nds_mem_count[type]++;
            nds_mem_total += (uint32_t)size;
            if (nds_mem_total > nds_mem_peak) {
                nds_mem_peak = nds_mem_total;
            }
            return (void*)(hdr + 2);
        }
        p = NULL;
#else
        p = malloc(size);
#endif
        if (p != NULL) {
            return p;
        } else {
            if (gNon_fatal_allocation_errors) {
                return NULL;
            } else {
                PrintMemoryDump(0, "AT ERROR TIME");
                sprintf(s, "%s/%d", gMem_names[type], (int)size);
                FatalError(kFatalError_OOMCarmageddon_S, s);
                return NULL;
            }
        }
    }
}

// IDA: void __cdecl DRStdlibFree(void *mem)
// FUNCTION: CARM95 0x00463ea1
void DRStdlibFree(void* mem) {
    int i;
#ifdef __NDS__
    if (mem == NULL) {
        return;
    }
    uint32_t* hdr = ((uint32_t*)mem) - 2;
    uint32_t size = hdr[0];
    uint32_t type = hdr[1] & 0xFFu;
    if (nds_mem_bytes[type] >= size) {
        nds_mem_bytes[type] -= size;
    } else {
        nds_mem_bytes[type] = 0;
    }
    if (nds_mem_count[type] > 0) {
        nds_mem_count[type]--;
    }
    if (nds_mem_total >= size) {
        nds_mem_total -= size;
    } else {
        nds_mem_total = 0;
    }
    free(hdr);
#else
    free(mem);
#endif
}

// IDA: br_size_t __cdecl DRStdlibInquire(br_uint_8 type)
// FUNCTION: CARM95 0x00463ebb
br_size_t DRStdlibInquire(br_uint_8 type) {
    return 0;
}

// IDA: br_uint_32 __cdecl Claim4ByteAlignment(br_uint_8 type)
// FUNCTION: CARM95 0x00463ecd
br_uint_32 Claim4ByteAlignment(br_uint_8 type) {
    return 4;
}

// IDA: void __cdecl InstallDRMemCalls()
// FUNCTION: CARM95 0x00463ee2
void InstallDRMemCalls(void) {
    BrAllocatorSet(&gAllocator);
}

// IDA: void __usercall MAMSUnlock(void **pPtr@<EAX>)
// FUNCTION: CARM95 0x00463efa
void MAMSUnlock(void** pPtr) {
    DRStdlibFree(*pPtr);
    *pPtr = NULL;
}

// IDA: void __usercall MAMSLock(void **pPtr@<EAX>)
// FUNCTION: CARM95 0x00463f1c
void MAMSLock(void** pPtr) {
}

// IDA: void __cdecl CreateStainlessClasses()
// FUNCTION: CARM95 0x00463f27
void CreateStainlessClasses(void) {
    int i;

    for (i = 129; i < COUNT_OF(gStainless_classes) + 129; i++) {
        gStainless_classes[i - 129].res_class = i;
        if (!BrResClassAdd(&gStainless_classes[i - 129])) {
#ifdef DETHRACE_FIX_BUGS
            FatalError(kFatalError_OOMCarmageddon_S, gStainless_classes[i - 129].identifier);
#else
            FatalError(kFatalError_OOMCarmageddon_S);
#endif
        }
    }
}

// IDA: void __cdecl CheckMemory()
// FUNCTION: CARM95 0x00463f97
void CheckMemory(void) {
}
