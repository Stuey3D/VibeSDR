#import <React/RCTBridgeModule.h>
#import <React/RCTEventEmitter.h>

@interface RCT_EXTERN_MODULE(VibePowerModule, RCTEventEmitter)
RCT_EXTERN_METHOD(startAudioEngine:(NSString *)baseUrl frequency:(NSInteger)frequency mode:(NSString *)mode uuid:(NSString *)uuid password:(NSString *)password)
// ★ The owner's admin credential for the AUDIO socket — see VibePowerModule.swift. Without this
//   the phone was the only client that could not take a busy receiver back: its spectrum socket
//   evicted the occupant and its audio socket was refused for having no credential.
RCT_EXTERN_METHOD(setAdminAuth:(NSString *)q)
// ★ Hold the app awake while a watch-driven connect completes — see keepAliveForConnect.
RCT_EXTERN_METHOD(keepAliveForConnect:(BOOL)on)
RCT_EXTERN_METHOD(stopAudioEngine)
RCT_EXTERN_METHOD(setLevelHistory:(BOOL)on)   // ★★ 12-22 the native SNR / MER history card
RCT_EXTERN_METHOD(setLevelHistoryMer:(nonnull NSNumber *)v)
// ★ A game controller's back while a field has the cursor: leave the field (VibeGamepad / hardwareKeys).
RCT_EXTERN_METHOD(leaveTextField)
RCT_EXTERN_METHOD(startExternalAudio:(nonnull NSNumber *)sampleRate pauseMode:(NSString *)pauseMode)
RCT_EXTERN_METHOD(setAudioBurstDepth:(nonnull NSNumber *)seconds)
RCT_EXTERN_METHOD(pushExternalPcm:(NSString *)base64 sampleRate:(nonnull NSNumber *)sampleRate channels:(nonnull NSNumber *)channels)
// VibeServer compressed audio — one Opus packet per call. See pushExternalOpus.
RCT_EXTERN_METHOD(pushExternalOpus:(NSString *)base64 sampleRate:(nonnull NSNumber *)sampleRate channels:(nonnull NSNumber *)channels)
RCT_EXTERN_METHOD(stopExternalAudio)
// ★ The LOCAL audio pump — iOS reads /ws/audio natively now, as Android always has, so no
//   packet crosses the bridge and nothing is base64-encoded on the JS thread.
//   Names match the Android module exactly, so LocalAudioPlayer's native branch works unchanged.
RCT_EXTERN_METHOD(startLocalAudio:(NSString *)host port:(nonnull NSNumber *)port initialTune:(NSString *)initialTune authSuffix:(NSString *)authSuffix wsBase:(NSString *)wsBase)
RCT_EXTERN_METHOD(refreshLocalAudioAuth:(NSString *)authSuffix)
RCT_EXTERN_METHOD(sendLocalTune:(NSString *)json)
RCT_EXTERN_METHOD(noteLocalTune:(NSString *)json)
RCT_EXTERN_METHOD(sendLocalText:(NSString *)json)
RCT_EXTERN_METHOD(stopLocalAudio)
// ★★ Is the local pump's socket still delivering? Reopens it if not — see reviveLocalAudio. Exported
//    here or JS cannot see it: the Swift @objc alone is invisible.
RCT_EXTERN_METHOD(reviveLocalAudio)
RCT_EXTERN_METHOD(startFmdxAudio:(NSString *)baseUrl)
RCT_EXTERN_METHOD(stopFmdxAudio)
RCT_EXTERN_METHOD(revive)
// ★★ The DAB hold on the native self-heal. Exported here or JS cannot see it (see noteServerFreq).
RCT_EXTERN_METHOD(holdHealing:(nonnull NSNumber *)ms)
// ★★ V12: ADS-B / ISM release the audio output (AirPods followed silence) — VibePowerModule.setQuiet.
RCT_EXTERN_METHOD(setQuiet:(BOOL)on)
// ★★ V12 held session — the "VibeSDR paused" note (VibePowerModule.swift; src/services/sessionHoldNotice.ts).
RCT_EXTERN_METHOD(scheduleHoldNotice:(NSString *)title body:(NSString *)body delayS:(nonnull NSNumber *)delayS link:(NSString *)link)
RCT_EXTERN_METHOD(cancelHoldNotice)
RCT_EXTERN_METHOD(holdNoticeStatus:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(requestHoldNotice:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(takeHoldNoticeLink:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(audioStaleness:(RCTPromiseResolveBlock)resolve reject:(RCTPromiseRejectBlock)reject)
// ★ B19 perf overlay (src/constants/perfOverlay.ts)
RCT_EXTERN_METHOD(perfStats:(RCTPromiseResolveBlock)resolve reject:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(setSystemVolume:(nonnull NSNumber *)v)
RCT_EXTERN_METHOD(getSystemVolume:(RCTPromiseResolveBlock)resolve reject:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(sendTuneCommand:(NSInteger)frequency mode:(NSString *)mode)
// ★★★ Adopt the server's dial — a cache update, never a control action. Exported here or it does
//     not exist to JS: the Swift @objc alone is invisible, which is how a fix ships doing nothing.
RCT_EXTERN_METHOD(noteServerFreq:(NSInteger)frequency mode:(NSString *)mode)
RCT_EXTERN_METHOD(sendBandwidth:(NSInteger)low high:(NSInteger)high)
RCT_EXTERN_METHOD(setStep:(NSInteger)hz)
RCT_EXTERN_METHOD(setInstanceName:(NSString *)name)
RCT_EXTERN_METHOD(setMuted:(BOOL)muted)
RCT_EXTERN_METHOD(setVolume:(double)volume)
// ★ The Mac VOLUME / MUTE — the main mixer's gain, 0..1, forced to unity off a Mac. See
//   setMacOutputGain in VibePowerModule.swift and src/services/macAudio.ts. Exported here or JS
//   cannot see it: the Swift @objc alone is invisible.
RCT_EXTERN_METHOD(setMacOutputGain:(nonnull NSNumber *)gain)
RCT_EXTERN_METHOD(setAudioShaping:(NSDictionary *)cfg)   // ★★★ 12-24 AUDIO SHAPING: bands[15], preamp, trim, comp
RCT_EXTERN_METHOD(getShapingMeters:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(getAudioShaping:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(setPageOpen:(BOOL)open)
RCT_EXTERN_METHOD(startRecording:(nonnull NSNumber *)frequency mode:(NSString *)mode resolver:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(stopRecording:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(setRecordBuffer:(nonnull NSNumber *)seconds)
// ★★★ V12 per-VFO recording (VibeVfoTrack)
RCT_EXTERN_METHOD(startVfoRecording:(nonnull NSNumber *)vfo frequency:(nonnull NSNumber *)frequency mode:(NSString *)mode resolver:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(stopVfoRecording:(nonnull NSNumber *)vfo resolver:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(setVfoRecordBuffer:(nonnull NSNumber *)seconds)
RCT_EXTERN_METHOD(clearVfoRecordBuffer:(nonnull NSNumber *)vfo)
RCT_EXTERN_METHOD(clearRecordBuffer)
RCT_EXTERN_METHOD(shareRecording:(NSString *)path)
RCT_EXTERN_METHOD(recPlay:(NSString *)path)
RCT_EXTERN_METHOD(recInfo:(NSString *)title artist:(NSString *)artist)
RCT_EXTERN_METHOD(recPause)
RCT_EXTERN_METHOD(recResume)
RCT_EXTERN_METHOD(recSeek:(double)sec)
RCT_EXTERN_METHOD(recStop)
RCT_EXTERN_METHOD(recSetVolume:(double)v)
RCT_EXTERN_METHOD(recStatus:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(getNativeCrash:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(clearNativeCrash)
RCT_EXTERN_METHOD(getDeviceInfo:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(setNrMode:(NSString *)mode)
RCT_EXTERN_METHOD(setNrContext:(nonnull NSNumber *)hz mode:(NSString *)mode lat:(nonnull NSNumber *)lat lon:(nonnull NSNumber *)lon havePos:(BOOL)havePos)
RCT_EXTERN_METHOD(setNoiseBlanker:(BOOL)on)
RCT_EXTERN_METHOD(setNotch:(BOOL)on)
// ★★★ b101 client NR on a VibeServer shared tuner (src/services/clientNrMode.ts)
RCT_EXTERN_METHOD(setVibeClientNr:(BOOL)enabled nrOn:(BOOL)nrOn strength:(nonnull NSNumber *)strength adaptive:(BOOL)adaptive notchOn:(BOOL)notchOn)
RCT_EXTERN_METHOD(setVibeClientMains:(BOOL)on hz:(nonnull NSNumber *)hz)   // ★★★ b103 EN on a TEF's plain audio
RCT_EXTERN_METHOD(setVibeClientWfm:(BOOL)on)   // ★★★ 12-12 an SDR's broadcast FM: G on its two ears (the web's ClientNrWant.wfm)
RCT_EXTERN_METHOD(setVibeClientHiss:(BOOL)on)
RCT_EXTERN_METHOD(setFmdxNr:(BOOL)on strength:(nonnull NSNumber *)strength adaptive:(BOOL)adaptive)   // ★★ 12-10 NR on FM-DX audio, on the phone
RCT_EXTERN_METHOD(setFmdxNrSnr:(nonnull NSNumber *)db)
RCT_EXTERN_METHOD(setStereoMeter:(BOOL)on)   // ★★ 12-12 the TEF screen's measured stereo (VibeAudioSide)
RCT_EXTERN_METHOD(setAudioAnalyser:(BOOL)on)   // ★★ 12-10 the TEF / FM-DX screen's hi-fi analyser   // ★★ b101 AGC New / Old (the hiss ease) on a shared tuner
RCT_EXTERN_METHOD(setBinaural:(BOOL)on)
RCT_EXTERN_METHOD(setBinauralSource:(nonnull NSNumber *)source deadHz:(nonnull NSNumber *)deadHz fullHz:(nonnull NSNumber *)fullHz)
RCT_EXTERN_METHOD(setBinauralOffset:(nonnull NSNumber *)hz valid:(BOOL)valid)
RCT_EXTERN_METHOD(setBinauralStereo:(nonnull NSNumber *)hint)
RCT_EXTERN_METHOD(setBinauralDial:(nonnull NSNumber *)hz)
RCT_EXTERN_METHOD(setBinauralSsbHint:(nonnull NSNumber *)carrierHz valid:(BOOL)valid)
RCT_EXTERN_METHOD(setBinauralSsbHint2:(nonnull NSNumber *)carrierHz valid:(BOOL)valid)
RCT_EXTERN_METHOD(setBinauralSpread:(nonnull NSNumber *)kind edgeLoHz:(nonnull NSNumber *)edgeLoHz edgeHiHz:(nonnull NSNumber *)edgeHiHz)
RCT_EXTERN_METHOD(setSquelchOpen:(BOOL)open)
RCT_EXTERN_METHOD(sendAudioCommand:(NSString *)json)
RCT_EXTERN_METHOD(setNowPlaying:(NSString *)title artist:(NSString *)artist)
RCT_EXTERN_METHOD(setMediaSkipMode:(NSString *)mode)
RCT_EXTERN_METHOD(setMediaSkipEnabled:(BOOL)enabled)
RCT_EXTERN_METHOD(setBrowseItems:(NSString *)json)
RCT_EXTERN_METHOD(setReconnectFailed:(BOOL)failed)
RCT_EXTERN_METHOD(setDefaultInstance:(NSString *)name)
RCT_EXTERN_METHOD(setVoiceConnected:(BOOL)connected)
RCT_EXTERN_METHOD(getPendingVoiceQuery:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(getLocation:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(setArtwork:(NSString *)serverType)
RCT_EXTERN_METHOD(setArtColour:(NSString *)colour)
RCT_EXTERN_METHOD(appIconSupported:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(setAppIcon:(NSString *)colour resolver:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(setStationLogo:(NSString *)url)
RCT_EXTERN__BLOCKING_SYNCHRONOUS_METHOD(getDebugInfoSync)
RCT_EXTERN__BLOCKING_SYNCHRONOUS_METHOD(ssbProbeSync)
RCT_EXTERN_METHOD(setSsbProbe:(nonnull NSNumber *)sideband dialHz:(nonnull NSNumber *)dialHz)
// ★★ V12 2026-10-30: the audio's playout delay, ms (−1 = none) — the waterfall waits for the sound (src/assets/wfAvSync.ts).
RCT_EXTERN__BLOCKING_SYNCHRONOUS_METHOD(audioPlayoutMs)
// ★★★ BOOT BREADCRUMBS. Exported here as well as declared in Swift — a Swift @objc func that is
//     not listed in this file is simply NOT THERE as far as JS is concerned, and calling it gets
//     `undefined`, silently. That has cost us twice.
RCT_EXTERN_METHOD(breadcrumb:(NSString *)line)
RCT_EXTERN_METHOD(getCrumbs:(RCTPromiseResolveBlock)resolve rejecter:(RCTPromiseRejectBlock)reject)
RCT_EXTERN_METHOD(clearCrumbs)
RCT_EXTERN_METHOD(startDiscovery)
RCT_EXTERN_METHOD(stopDiscovery)
@end

// ★★★ 12-22 the native audio cards (VibePowerModule.swift VibeAudioCardView) — JS mounts them, nothing per frame
#import <React/RCTViewManager.h>
@interface RCT_EXTERN_MODULE(VibeAudioCardManager, RCTViewManager)
RCT_EXPORT_VIEW_PROPERTY(kind, NSString)
RCT_EXPORT_VIEW_PROPERTY(colour, NSString)
RCT_EXPORT_VIEW_PROPERTY(topHz, double)
RCT_EXPORT_VIEW_PROPERTY(lut, NSArray)
@end
@interface RCT_EXTERN_MODULE(VibeHistoryCardManager, RCTViewManager)
@end

// ★★★ 12-22 the TEF screen's hi-fi analyser, native (VibePowerModule.swift VibeHifiView) — JS mounts it, nothing per frame
// ★★★ 12-24 the AUDIO SHAPING card's EQ view (VibePowerModule.swift VibeShapingView): the analyser's columns + a slider under each
@interface RCT_EXTERN_MODULE(VibeShapingManager, RCTViewManager)
RCT_EXPORT_VIEW_PROPERTY(bands, NSArray)
RCT_EXPORT_VIEW_PROPERTY(lut, NSArray)
RCT_EXPORT_VIEW_PROPERTY(ink, NSString)
RCT_EXPORT_VIEW_PROPERTY(calm, BOOL)
RCT_EXPORT_VIEW_PROPERTY(onBandChange, RCTDirectEventBlock)
@end
@interface RCT_EXTERN_MODULE(VibeHifiManager, RCTViewManager)
RCT_EXPORT_VIEW_PROPERTY(lut, NSArray)
RCT_EXPORT_VIEW_PROPERTY(ink, NSString)
RCT_EXPORT_VIEW_PROPERTY(calm, BOOL)
@end
