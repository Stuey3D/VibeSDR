//
// Use this file to import your target's public headers that you would like to expose to Swift.
//
#import "opus/include/opus/opus.h"
#import <Accelerate/Accelerate.h>
#import <React/RCTBridgeModule.h>
#import <React/RCTEventEmitter.h>
#import "VibeSsbTune.h"   // V12 TRANSCRIBE: the shared recogniser feed (vibedsp/ssb_offset), C API
#import "VibeBinaural.h"  // V12 BINAURAL TUNING: the shared spatialiser + offset sources (vibedsp/binaural), C API
#import "VibeSpectrumHooks.h"  // ★ 12-17 the spectrum engine reads the audio delay natively (av_playout_hook.h)
#import "VibeVoiceClean.h"  // the client NR + noise blanker on UberSDR audio (vibedsp/voice_clean), C API
#import "VibeShaping.h"  // ★★★ 12-24 AUDIO SHAPING: the listener's EQ / preamp / compressor / limiter (vibedsp/audio_shaping), C API
#import <VibeTlsTrust/VibeTlsCore.h>   // per-server certificate pins (GitHub #52)
#import <React/RCTViewManager.h>
