/* DirectSound in software (dsound_hle.c): the replacements of the XDK
 * DSOUND functions, called by recomp_manual.c (section dsound-hle) when
 * fz_dsound_on(). */
#ifndef FZ_DSOUND_HLE_H
#define FZ_DSOUND_HLE_H

#include <stdint.h>
#include "recomp_types.h"

/* FZ_DSOUND=1 (the launcher's "Sound: DirectSound"): the software mixer
 * replaces the emulated APU. Read once. */
int fz_dsound_on(void);
/* FZ_DSOUND_FX was set again while the title runs. */
void fz_dsound_fx_again(void);
/* The host functions behind the XMediaObject vtable of a stream: guest code
 * addresses from 0xFFFE0000; 0 for any other address. */
recomp_func_t dsound_hle_lookup(uint32_t va);

void dsh_DirectSoundCreate(void);
void dsh_IDirectSound_Release(void);
void dsh_IDirectSound_SynchPlayback(void);
void dsh_IDirectSound_CommitDeferredSettings(void);
void dsh_IDirectSound_SetDopplerFactor(void);
void dsh_IDirectSound_SetI3DL2Listener(void);
void dsh_IDirectSound_SetMixBinHeadroom(void);
void dsh_IDirectSound_SetEffectData(void);
void dsh_IDirectSound_GetEffectData(void);
void dsh_IDirectSound_GetOutputLevels(void);
void dsh_IDirectSound_DownloadEffectsImage(void);
void dsh_XAudioSetEffectData(void);
void dsh_DirectSoundUseFullHRTF(void);
void dsh_IDirectSound_CreateSoundBuffer(void);
void dsh_DirectSoundCreateBuffer(void);
void dsh_IDirectSoundBuffer_Play(void);
void dsh_IDirectSoundBuffer_PlayEx(void);
void dsh_IDirectSoundBuffer_Stop(void);
void dsh_IDirectSoundBuffer_StopEx(void);
void dsh_IDirectSoundBuffer_GetStatus(void);
void dsh_IDirectSoundBuffer_GetCurrentPosition(void);
void dsh_IDirectSoundBuffer_SetCurrentPosition(void);
void dsh_IDirectSoundBuffer_SetBufferData(void);
void dsh_IDirectSoundBuffer_SetFormat(void);
void dsh_IDirectSoundBuffer_Lock(void);
void dsh_IDirectSoundBuffer_Unlock(void);
void dsh_IDirectSoundBuffer_Release(void);
void dsh_IDirectSoundBuffer_GetVoiceProperties(void);
void dsh_IDirectSoundStream_GetVoiceProperties(void);
void dsh_DirectSoundDoWork(void);
void dsh_IDirectSound_CreateSoundStream(void);
void dsh_DirectSoundCreateStream(void);
void dsh_IDirectSoundStream_FlushEx(void);
void dsh_IDirectSoundBuffer_SetVolume(void);
void dsh_IDirectSoundBuffer_SetPitch(void);
void dsh_IDirectSoundBuffer_SetFrequency(void);
void dsh_IDirectSoundBuffer_SetMixBins(void);
void dsh_IDirectSoundBuffer_SetMixBinVolumes_8(void);
void dsh_IDirectSoundBuffer_SetOutputBuffer(void);
void dsh_IDirectSoundBuffer_SetFilter(void);
void dsh_IDirectSoundBuffer_SetEG(void);
void dsh_IDirectSoundBuffer_SetLFO(void);
void dsh_IDirectSoundBuffer_SetHeadroom(void);
void dsh_IDirectSoundBuffer_SetLoopRegion(void);
void dsh_IDirectSoundBuffer_SetPlayRegion(void);
void dsh_IDirectSoundBuffer_SetMode(void);
void dsh_IDirectSoundBuffer_SetMaxDistance(void);
void dsh_IDirectSoundBuffer_SetMinDistance(void);
void dsh_IDirectSoundBuffer_SetDopplerFactor(void);
void dsh_IDirectSoundBuffer_SetI3DL2Source(void);
void dsh_IDirectSoundBuffer_SetConeOutsideVolume(void);
void dsh_IDirectSoundBuffer_SetConeAngles(void);
void dsh_IDirectSoundBuffer_SetRolloffCurve(void);
void dsh_IDirectSoundBuffer_SetConeOrientation(void);
void dsh_IDirectSoundBuffer_SetPosition(void);
void dsh_IDirectSoundBuffer_SetVelocity(void);
void dsh_IDirectSoundBuffer_Set3DVoiceData(void);
void dsh_IDirectSoundBuffer_Use3DVoiceData(void);
void dsh_IDirectSoundStream_SetVolume(void);
void dsh_IDirectSoundStream_SetPitch(void);
void dsh_IDirectSoundStream_SetMixBins(void);
void dsh_IDirectSoundStream_SetMixBinVolumes_8(void);
void dsh_IDirectSoundStream_SetOutputBuffer(void);
void dsh_IDirectSoundStream_SetFilter(void);
void dsh_IDirectSoundStream_SetEG(void);
void dsh_IDirectSoundStream_SetLFO(void);
void dsh_IDirectSoundStream_SetHeadroom(void);
void dsh_IDirectSoundStream_SetFormat(void);
void dsh_IDirectSoundStream_Set3DVoiceData(void);
void dsh_IDirectSoundStream_Use3DVoiceData(void);
void dsh_IDirectSoundStream_Pause(void);


#endif
