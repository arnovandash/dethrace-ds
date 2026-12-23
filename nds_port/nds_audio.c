// Sound for the DS. Every game sound plays on its own hardware channel (0 to 14), so there is no mixing.
// Samples come from DATA/SOUND/DSSOUND.BIN (make_sounds.py) and stay in a small pool, oldest out first.
// Music streams from MUSIC/DSnn.IMA on channel 15. Without these files the game is silent.
#include <nds.h>
#include <fcntl.h>
#include <stdio.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/S3/resource.h"
#include "../src/S3/s3_defs.h"
#include "brender.h"
#include "harness/audio.h"
#include "nds_audio.h"

extern int PDGetTotalTime(void);
extern unsigned NDS_LargestFree(void);
extern void NDS_DebugLog(const char* s);

typedef struct {
    tS3_sample s; // what the game sees; dataptr points back to this entry
    char name[16];
    u32 offset, bytes, used;
    u8* mem; // in the pool, or NULL
} tSample;

typedef struct {
    int hw; // hardware channel, or -1
    int loop, rate, volume, pan;
    int left; // samples still to play
    int time; // when left was right
    tSample* sample;
} tVoice;

#define MUSIC_CHANNEL 15
#define MAX_LOADED 48

static tSample* samples;
static int sample_count;
static int pack = -1;
static tSample silent = { .s = { 0, 16000, 8, 1, NULL, NULL } };
static u8* pool;
static u32 pool_size;
static tSample* loaded[MAX_LOADED]; // in order of address
static int loaded_count;
static tVoice* voice_on[MUSIC_CHANNEL];
static u32 use_count;

static int voice_playing(tVoice* v) {
    if (v->hw < 0) {
        return 0;
    }
    if (!v->loop) {
        int now = PDGetTotalTime();
        v->left -= (now - v->time) * (v->rate >> 3) / 125;
        v->time = now;
        if (v->left <= 0) {
            voice_on[v->hw] = NULL;
            v->hw = -1;
            return 0;
        }
    }
    return 1;
}

static void voice_stop(tVoice* v) {
    if (v->hw >= 0) {
        soundKill(v->hw);
        voice_on[v->hw] = NULL;
        v->hw = -1;
    }
}

static int sample_busy(tSample* s) {
    for (int i = 0; i < MUSIC_CHANNEL; i++) {
        if (voice_on[i] != NULL && voice_on[i]->sample == s && voice_playing(voice_on[i])) {
            return 1;
        }
    }
    return 0;
}

static int sample_load(tSample* s) {
    s->used = ++use_count;
    if (s->mem != NULL) {
        return 1;
    }
    u32 need = (s->bytes + 31) & ~31;
    if (need == 0 || need > pool_size) {
        return 0;
    }
    int at;
    u8* mem;
    for (;;) {
        mem = pool;
        for (at = 0; at < loaded_count; at++) {
            if (mem + need <= loaded[at]->mem) {
                break;
            }
            mem = loaded[at]->mem + ((loaded[at]->bytes + 31) & ~31);
        }
        if (mem + need <= pool + pool_size && loaded_count < MAX_LOADED) {
            break;
        }
        int oldest = -1;
        for (int i = 0; i < loaded_count; i++) {
            if ((oldest < 0 || loaded[i]->used < loaded[oldest]->used) && !sample_busy(loaded[i])) {
                oldest = i;
            }
        }
        if (oldest < 0) {
            return 0;
        }
        loaded[oldest]->mem = NULL;
        memmove(&loaded[oldest], &loaded[oldest + 1], (--loaded_count - oldest) * sizeof(loaded[0]));
    }
    if (lseek(pack, s->offset, SEEK_SET) < 0 || read(pack, mem, s->bytes) != (int)s->bytes) {
        return 0;
    }
    DC_FlushRange(mem, need);
    memmove(&loaded[at + 1], &loaded[at], (loaded_count++ - at) * sizeof(loaded[0]));
    loaded[at] = s;
    s->mem = mem;
#ifdef NDS_DEV_LOG
    char b[80];
    snprintf(b, sizeof(b), "DRDS|SND|load %s %u loaded=%d", s->name, (unsigned)s->bytes, loaded_count);
    NDS_DebugLog(b);
#endif
    return 1;
}

void NDS_SoundPool(int use) {
    if (samples == NULL) {
        return;
    }
    for (int i = 0; i < MUSIC_CHANNEL; i++) {
        if (voice_on[i] != NULL) {
            voice_stop(voice_on[i]);
        }
    }
    if (pool != NULL) {
        swiWaitForVBlank(); // the ARM7 must have stopped the channels before the memory is used again
        free(pool);
    }
    for (int i = 0; i < loaded_count; i++) {
        loaded[i]->mem = NULL;
    }
    loaded_count = 0;
    pool = NULL;
    pool_size = 0;
    int size = 0;
    if (use == NDS_POOL_MENU) {
        size = 48 * 1024;
    } else if (use == NDS_POOL_RACE) {
        BrScratchFlush(); // loading left a buffer as big as the largest model
        size = ((int)NDS_LargestFree() - 56 * 1024) & ~31; // the pause menu and the race's end need some too
        size = size < 24 * 1024 ? 24 * 1024 : size > 160 * 1024 ? 160 * 1024 : size;
    }
    if (size > 0 && (pool = memalign(32, size)) != NULL) {
        pool_size = size;
    }
    char b[48];
    snprintf(b, sizeof(b), "DRDS|SND|pool=%u in holes=%u", (unsigned)pool_size, (unsigned)mallinfo().fordblks);
    NDS_DebugLog(b);
}

tS3_sample* NDS_SampleInfo(const char* filename) {
    const char* slash = strrchr(filename, '/');
    if (slash != NULL) {
        filename = slash + 1;
    }
    for (int i = 0; i < sample_count; i++) {
        if (strcasecmp(samples[i].name, filename) == 0) {
            return &samples[i].s;
        }
    }
    silent.s.dataptr = (char*)&silent;
    return &silent.s;
}

tAudioBackend_error_code AudioBackend_Init(void) {
    struct { char name[16]; u32 offset, bytes, rate, samples; } e;
    u32 head[2];

    pack = open("DATA/SOUND/DSSOUND.BIN", O_RDONLY);
    if (pack < 0 || read(pack, head, 8) != 8 || memcmp(head, "DSS1", 4) != 0
        || (samples = calloc(head[1], sizeof(tSample))) == NULL) {
        printf("No DSSOUND.BIN: no sound\n");
        return eAB_error;
    }
    for (sample_count = 0; sample_count < (int)head[1] && read(pack, &e, sizeof(e)) == sizeof(e); sample_count++) {
        tSample* s = &samples[sample_count];
        memcpy(s->name, e.name, 15);
        s->offset = e.offset;
        s->bytes = e.bytes;
        s->s.size = e.samples;
        s->s.rate = e.rate;
        s->s.resolution = 8;
        s->s.channels = 1;
        s->s.dataptr = (char*)s;
    }
    soundEnable();
    NDS_SoundPool(NDS_POOL_MENU);
    return eAB_success;
}

void AudioBackend_UnInit(void) {
    NDS_SoundPool(NDS_POOL_NONE);
    soundDisable();
}

void* AudioBackend_AllocateSampleTypeStruct(void) {
    tVoice* v = BrMemAllocate(sizeof(tVoice), kMem_S3_DOS_SOS_channel);
    if (v != NULL) {
        memset(v, 0, sizeof(*v));
        v->hw = -1;
    }
    return v;
}

tAudioBackend_error_code AudioBackend_PlaySample(void* type_struct_sample, int channels, void* data, int size, int rate, int loop) {
    tVoice* v = type_struct_sample;
    tSample* s = data;
    int hw;

    voice_stop(v);
    if (size <= 0 || !sample_load(s)) {
        return eAB_error;
    }
    for (hw = 0; hw < MUSIC_CHANNEL && voice_on[hw] != NULL && voice_playing(voice_on[hw]); hw++) {
    }
    if (hw == MUSIC_CHANNEL) {
        return eAB_error;
    }
    if (v->rate == 0) {
        v->rate = rate;
    }
    v->hw = hw;
    v->sample = s;
    v->loop = loop;
    v->left = size + v->rate / 20; // a little long, so the memory is not reused too early
    v->time = PDGetTotalTime();
    voice_on[hw] = v;
    soundKill(hw); // a channel only starts again after it has stopped
    // The first word holds the decoder's start values. A loop goes back to the word after it, and the length does not count
    // what comes before the loop.
    soundPlaySampleChannel(hw, s->mem, SoundFormat_ADPCM, s->bytes - (loop ? 4 : 0), v->rate, v->volume, v->pan, loop, loop ? 1 : 0);
    return eAB_success;
}

int AudioBackend_SoundIsPlaying(void* type_struct_sample) {
    return voice_playing(type_struct_sample);
}

tAudioBackend_error_code AudioBackend_StopSample(void* type_struct_sample) {
    voice_stop(type_struct_sample);
    return eAB_success;
}

tAudioBackend_error_code AudioBackend_SetVolume(void* type_struct_sample, int volume) {
    return AudioBackend_SetVolumeSeparate(type_struct_sample, volume / 2, volume / 2);
}

tAudioBackend_error_code AudioBackend_SetPan(void* type_struct_sample, int pan) {
    return eAB_success;
}

tAudioBackend_error_code AudioBackend_SetVolumeSeparate(void* type_struct_sample, int left_volume, int right_volume) {
    tVoice* v = type_struct_sample;
    int total = left_volume + right_volume;
    int volume = total >= 510 ? 127 : total * 127 / 510;
    int pan = total <= 0 ? 64 : right_volume * 127 / total;

    if (volume < 0) {
        volume = 0;
    }
    if (v->hw >= 0) {
        if (volume != v->volume) {
            soundSetVolume(v->hw, volume);
        }
        if (pan != v->pan) {
            soundSetPan(v->hw, pan);
        }
    }
    v->volume = volume;
    v->pan = pan;
    return eAB_success;
}

tAudioBackend_error_code AudioBackend_SetFrequency(void* type_struct_sample, int original_rate, int new_rate) {
    tVoice* v = type_struct_sample;
    if (new_rate < 1000) {
        new_rate = 1000;
    }
    if (new_rate > 65535) {
        new_rate = 65535;
    }
    if (new_rate != v->rate && voice_playing(v)) {
        soundSetFreq(v->hw, new_rate);
    }
    v->rate = new_rate;
    return eAB_success;
}

// Music: file -> 16 KB compressed ring in video memory bank I (unused otherwise) -> timer interrupt decodes blocks of
// 1024 samples into a ring that channel 15 repeats for ever. Channel and timer run from the same clock, so they stay in step.
#define RING ((vu16*)0x068A0000)
#define RING_SIZE 16384
#define BLOCK 1024
#define BLOCKS 4
#define MUSIC_TIMER 2 // timer 3 measures the pictures (f3d_brender.c)
#define SAMPLE_CLOCKS (2 * ((16756991 + 11025) / 22050)) // bus clocks per sample, rounded as libnds does for the channel

static const s16 step_table[89] = {
#include "ima_steps.h"
};
static const s8 index_table[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static s16* music_pcm;
static int music_fd = -1;
static int music_file_done;
static volatile int music_on;
static volatile u32 ring_read, ring_write;
static int music_block, music_pred, music_index, music_volume = 90;
static volatile u32 music_gaps;

__attribute__((target("arm"), optimize("O2"))) static void music_decode(void) {
    s16* out = music_pcm + music_block * BLOCK;
    u32 pos = ring_read;
    int pred = music_pred, index = music_index;

    music_block = (music_block + 1) % BLOCKS;
    if (ring_write - pos < BLOCK / 2) { // the card was too slow, or the end of the song
        memset(out, 0, BLOCK * 2);
        if (!music_file_done) {
            music_gaps++;
        }
    } else {
        for (int i = 0; i < BLOCK / 4; i++, pos += 2) {
            u32 codes = RING[(pos & (RING_SIZE - 1)) >> 1];
            for (int k = 0; k < 4; k++, codes >>= 4) {
                int step = step_table[index];
                int d = step >> 3;
                if (codes & 4) d += step;
                if (codes & 2) d += step >> 1;
                if (codes & 1) d += step >> 2;
                pred += codes & 8 ? -d : d;
                if (pred > 32767) pred = 32767;
                if (pred < -32767) pred = -32767;
                index += index_table[codes & 7];
                if (index < 0) index = 0;
                if (index > 88) index = 88;
                *out++ = pred;
            }
        }
        out -= BLOCK;
        ring_read = pos;
        music_pred = pred;
        music_index = index;
    }
    DC_FlushRange(out, BLOCK * 2);
}

void NDS_AudioService(void) {
    static u16 buffer[1024] ALIGN(32);

    if (!music_on || music_file_done) {
        return;
    }
#ifdef NDS_DEV_LOG
    if (ring_write - ring_read < BLOCK / 2) {
        char b[64];
        snprintf(b, sizeof(b), "DRDS|SND|empty, from %p", __builtin_return_address(0));
        NDS_DebugLog(b);
    }
#endif
    // Two reads a call when there is plenty, more when it runs low.
    for (int i = 0; (i < 2 || ring_write - ring_read < RING_SIZE / 2) && RING_SIZE - (ring_write - ring_read) >= sizeof(buffer); i++) {
        int n = read(music_fd, buffer, sizeof(buffer));
        if (n <= 0) {
            music_file_done = 1;
            return;
        }
        n &= ~1;
        for (int k = 0; k < n / 2; k++) {
            RING[((ring_write & (RING_SIZE - 1)) >> 1) + k] = buffer[k];
        }
        ring_write += n;
        if (n < (int)sizeof(buffer)) {
            music_file_done = 1;
            return;
        }
    }
}

// Loading a track reads one file for many seconds: keep the music going meanwhile.
extern int BR_PUBLIC_ENTRY __real_BrFileRead(void* buf, br_size_t size, unsigned int n, void* f);
int BR_PUBLIC_ENTRY __wrap_BrFileRead(void* buf, br_size_t size, unsigned int n, void* f) {
    if (ring_write - ring_read < RING_SIZE / 2) {
        NDS_AudioService();
    }
    return __real_BrFileRead(buf, size, n, f);
}

tAudioBackend_error_code AudioBackend_InitCDA(void) {
    if (access("MUSIC/DS02.IMA", F_OK) != 0 || (music_pcm = memalign(32, BLOCK * BLOCKS * 2)) == NULL) {
        return eAB_error;
    }
    vramSetBankI(VRAM_I_LCD);
    return eAB_success;
}

void AudioBackend_UnInitCDA(void) {
    AudioBackend_StopCDA();
}

tAudioBackend_error_code AudioBackend_PlayCDA(int track) {
    char name[24];

    AudioBackend_StopCDA();
    snprintf(name, sizeof(name), "MUSIC/DS%02d.IMA", track);
    if (music_pcm == NULL || (music_fd = open(name, O_RDONLY)) < 0) {
        return eAB_error;
    }
    ring_read = ring_write = 0;
    music_block = music_pred = music_index = music_file_done = 0;
    music_on = 1;
    NDS_AudioService();
    for (int i = 0; i < BLOCKS; i++) {
        music_decode();
    }
    soundKill(MUSIC_CHANNEL);
    soundPlaySampleChannel(MUSIC_CHANNEL, music_pcm, SoundFormat_16Bit, BLOCK * BLOCKS * 2, 22050, music_volume, 64, true, 0);
    timerStart(MUSIC_TIMER, ClockDivider_64, 65536 - SAMPLE_CLOCKS * BLOCK / 64, music_decode);
    return eAB_success;
}

tAudioBackend_error_code AudioBackend_StopCDA(void) {
    if (music_on) {
        timerStop(MUSIC_TIMER);
        soundKill(MUSIC_CHANNEL);
        close(music_fd);
        music_fd = -1;
        music_on = 0;
    }
    return eAB_success;
}

int AudioBackend_CDAIsPlaying(void) {
    NDS_AudioService();
    return music_on && !(music_file_done && ring_write - ring_read < BLOCK / 2);
}

tAudioBackend_error_code AudioBackend_SetCDAVolume(int volume) {
    music_volume = volume * 127 / 255;
    if (music_on) {
        soundSetVolume(MUSIC_CHANNEL, music_volume);
    }
    return eAB_success;
}

void NDS_AudioLog(void) {
    char b[96];
    int voices = 0;
    for (int i = 0; i < MUSIC_CHANNEL; i++) {
        voices += voice_on[i] != NULL;
    }
    snprintf(b, sizeof(b), "DRDS|SND|voices=%d loaded=%d music=%d ahead=%u gaps=%u", voices, loaded_count, music_on,
        (unsigned)(ring_write - ring_read), (unsigned)music_gaps);
    NDS_DebugLog(b);
}

// Used by smackw32
tAudioBackend_stream* AudioBackend_StreamOpen(int bitdepth, int channels, unsigned int sample_rate) {
    return NULL;
}

tAudioBackend_error_code AudioBackend_StreamWrite(tAudioBackend_stream* stream_handle, const unsigned char* data, unsigned long size) {
    return eAB_error;
}

tAudioBackend_error_code AudioBackend_StreamClose(tAudioBackend_stream* stream_handle) {
    return eAB_error;
}
