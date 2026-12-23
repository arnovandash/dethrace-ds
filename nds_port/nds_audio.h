#ifndef NDS_AUDIO_H
#define NDS_AUDIO_H
struct tS3_sample* NDS_SampleInfo(const char* filename); // never NULL; a missing sample is silent
void NDS_AudioService(void);                             // reads music ahead; call often
enum { NDS_POOL_NONE, NDS_POOL_MENU, NDS_POOL_RACE };
void NDS_SoundPool(int use);                             // memory for loaded samples
#endif
