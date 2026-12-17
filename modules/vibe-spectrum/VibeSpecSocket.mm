// VibeSpecSocket — THE SPECTRUM SOCKET, NATIVE, on iOS / iPad / Mac (docs/NATIVE-SPECTRUM-ENGINE.md stage 2).
//
// ★★★ WHY (Stuart 12-13, build 639 on the M1 Pro at full span on the Air's RX888 0–32.4 MHz): "performance is shit" —
//     audio crackling, the waterfall stuttering and frozen, the MacBook very hot; the app's JS thread was busy in 96 % of
//     samples. React Native's WebSocket delivers every message ON the JS thread, and on iOS every spectrum frame then went
//     through the JS waterfall path. Android has received this socket natively since 10-12 (VibeSpecSocketModule.kt);
//     "it was decided at the time that iOS ran well enough, so now iOS needs a full native build like android".
//
// The mirror of VibeSpecSocketModule.kt, piece for piece:
//   · the socket is SocketRocket — React Native's own iOS socket — opened EXACTLY as RCTWebSocketModule opens it
//     (cookies from the shared store with wss→https, the caller's headers, no sub-protocols) and, for a host:port with a
//     certificate pin, the SAME pinned socket RN gets (VibeTlsMakeWebSocket, GitHub #52). Receivers that are not ours
//     see the same handshake as before.
//   · every message lands in the shared C++ sink (spectrum/spec_socket.cpp, via spectrum_jsi.cpp's vibeSpecSink*) on
//     SocketRocket's delegate queue — a SERIAL queue of its own, never the JS thread: a spectrum frame is decoded and
//     pushed into the waterfall engine AT ONCE; every message is also queued, in order, for JS to drain
//     (src/services/nativeSpecSocket.ts) — the client logic is unchanged.
//   · events: "vibeSpecSocket" {id, type: open | pending | closed | failed}, the Kotlin module's names and order.
//   · installSpectrumEngine: the engine's and the sinks' JSI functions into this runtime (Android: VibePowerModule's).
#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#import <React/RCTBridgeModule.h>
#import <React/RCTEventEmitter.h>
#import <React/RCTBridge.h>
#import <React/RCTConvert.h>
#import <SocketRocket/SRWebSocket.h>
#import "VibeTlsSocket.h"

extern "C" void vibeSpecSinkCreate(int id, bool vibeServer);
extern "C" void vibeSpecSinkDestroy(int id);
extern "C" bool vibeSpecSinkText(int id, const char *utf8, size_t n);
extern "C" bool vibeSpecSinkBinary(int id, const uint8_t *data, size_t n);
extern "C" bool vibeSpectrumInstallRuntime(void *runtimePtr);
#include "av_playout_hook.h"   // ★ 12-17 vibe_spectrum_set_ui_notifier
extern "C" void vibe_autosql_set_notifier(void (*fn)(void));   // ★ 12-17 auto_squelch_hook.h: auto squelch's sends are waiting

/// ★ RCTBridgeProxy (bridgeless) and RCTCxxBridge both answer -runtime; neither declares it publicly.
@protocol VibeHasRuntime
- (void *)runtime;
@end

@interface VibeSpecSocket : RCTEventEmitter <RCTBridgeModule, SRWebSocketDelegate>
- (void)emitUi:(int)bits;
- (void)emitSqlSend;
@end

/// ★ 12-17 native-everything: the engine says "look again" (texReady / stamps / dB window) — one event, at most 5 a second,
///   instead of WaterfallView's 200 + 250 ms polls. Weak, so a reloaded module is never messaged after it has gone.
static __weak id gVibeSpecSocketUi;
static void vibeSpecSocketUiNotify(int bits) {
  id m = gVibeSpecSocketUi;
  if (m) [m emitUi:bits];
}

/// ★ 12-17 native auto squelch: its sends (A's threshold / open, B's watch squelch) queue natively; JS drains them with
///   __vibeSqlSendsDrain() on this event. Called with the meter's lock held: it only posts the event.
static void vibeSpecSocketSqlNotify(void) {
  id m = gVibeSpecSocketUi;
  if (m) [m emitSqlSend];
}

@implementation VibeSpecSocket {
  NSMutableDictionary<NSNumber *, SRWebSocket *> *_sockets;   // guarded by @synchronized(self)
  dispatch_queue_t _queue;                                      // ★ SocketRocket's delegate queue: serial, off the JS thread
  BOOL _listening;
}

RCT_EXPORT_MODULE(VibeSpecSocket);

+ (BOOL)requiresMainQueueSetup { return NO; }

- (instancetype)init {
  if ((self = [super init])) {
    _sockets = [NSMutableDictionary new];
    // ★ USER_INTERACTIVE, as the frames feed what is on screen — below audio (its own realtime thread), above decoders.
    gVibeSpecSocketUi = self;   // ★ 12-17 the engine's "look again" (WaterfallView listens on this module's event)
    vibe_spectrum_set_ui_notifier(vibeSpecSocketUiNotify);
    vibe_autosql_set_notifier(vibeSpecSocketSqlNotify);
    _queue = dispatch_queue_create("net.vibesdr.specsocket",
                                   dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0));
  }
  return self;
}

- (NSArray<NSString *> *)supportedEvents { return @[ @"vibeSpecSocket" ]; }
- (void)startObserving { _listening = YES; }
- (void)emitUi:(int)bits { [self emit:-1 type:@"engineUi" extra:@{ @"bits" : @(bits) }]; }
- (void)emitSqlSend { [self emit:-1 type:@"sqlSend" extra:nil]; }
- (void)stopObserving { _listening = NO; }

- (void)emit:(NSInteger)sid type:(NSString *)type extra:(NSDictionary *)extra {
  if (!_listening) return;   // JS gone (reload / teardown) — as the Kotlin module's try/catch
  NSMutableDictionary *m = [NSMutableDictionary dictionaryWithDictionary:extra ?: @{}];
  m[@"id"] = @(sid);
  m[@"type"] = type;
  [self sendEventWithName:@"vibeSpecSocket" body:m];
}

static char kVibeSpecSocketId;

/// ★ The socket carries its own id (as OkHttp's listener closes over it), so a socket JS already closed — gone from
///   _sockets — still reports its close handshake as "closed".
- (NSInteger)idOf:(SRWebSocket *)ws {
  NSNumber *n = objc_getAssociatedObject(ws, &kVibeSpecSocketId);
  return n ? n.integerValue : NSNotFound;
}

/// ★ The engine and the sinks into THIS runtime. Synchronous, so it runs on the JS thread — the only thread that may
///   touch the runtime — exactly as Android's VibePowerModule.installSpectrumEngine.
///   ★★★ 641 (12-14): `respondsToSelector:` on the bridgeless RCTBridgeProxy — an NSProxy — is FORWARDED, and the proxy
///   answers "unsupported" → NO → the engine never installed and the app ran the JS path (waterfall freezing, audio
///   crackling, as 639). Ask the CLASS (class_respondsToSelector: no forwarding); both RCTBridgeProxy and RCTCxxBridge
///   implement -runtime.
RCT_EXPORT_BLOCKING_SYNCHRONOUS_METHOD(installSpectrumEngine) {
  id bridge = self.bridge;
  if (bridge == nil || !class_respondsToSelector(object_getClass(bridge), @selector(runtime))) {
    NSLog(@"[VibeSpecSocket] engine NOT installed: bridge %@ has no -runtime", bridge ? NSStringFromClass(object_getClass(bridge)) : @"nil");
    return @NO;
  }
  void *rt = [(id<VibeHasRuntime>)bridge runtime];
  const bool ok = rt != nullptr && vibeSpectrumInstallRuntime(rt);
  NSLog(@"[VibeSpecSocket] native spectrum engine %@ (%@)", ok ? @"INSTALLED" : @"NOT installed (no runtime)", NSStringFromClass(object_getClass(bridge)));
  return @(ok);
}

RCT_EXPORT_METHOD(connect:(double)idD url:(NSString *)urlString headers:(NSDictionary *)headers vibeServer:(BOOL)vibeServer) {
  const int sid = (int)idD;
  NSURL *url = [NSURL URLWithString:urlString];
  if (url == nil || urlString.length == 0) {
    [self emit:sid type:@"failed" extra:@{ @"message" : @"Invalid WebSocket URL" }];
    return;
  }
  vibeSpecSinkCreate(sid, vibeServer);
  NSLog(@"[VibeSpecSocket] #%d native spectrum socket (%@)", sid, vibeServer ? @"VibeServer" : @"UberSDR");

  // ── RCTWebSocketModule's request, line for line ──
  NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:url];
  NSURLComponents *components = [NSURLComponents componentsWithURL:url resolvingAgainstBaseURL:true];
  if ([components.scheme.lowercaseString isEqualToString:@"wss"]) components.scheme = @"https";
  if (components != nil && components.URL != nil) {
    NSArray<NSHTTPCookie *> *cookies = [[NSHTTPCookieStorage sharedHTTPCookieStorage] cookiesForURL:components.URL];
    request.allHTTPHeaderFields = [NSHTTPCookie requestHeaderFieldsWithCookies:cookies];
  }
  if ([headers isKindOfClass:NSDictionary.class]) {
    [headers enumerateKeysAndObjectsUsingBlock:^(id key, id value, BOOL *stop) {
      NSString *k = [RCTConvert NSString:key], *v = [RCTConvert NSString:value];
      if (k == nil) return;
      [request addValue:v == nil ? @"" : v forHTTPHeaderField:k];
    }];
  }
  SRWebSocket *ws = VibeTlsMakeWebSocket(request);   // ★ a pinned host:port → the pinned socket RN would get
  if (ws == nil) ws = [[SRWebSocket alloc] initWithURLRequest:request protocols:nil];
  objc_setAssociatedObject(ws, &kVibeSpecSocketId, @(sid), OBJC_ASSOCIATION_RETAIN_NONATOMIC);
  [ws setDelegateDispatchQueue:_queue];
  ws.delegate = self;
  // ★ Registered at once (as RN does), so a close() while still connecting cancels the handshake.
  @synchronized(self) { _sockets[@(sid)] = ws; }
  [ws open];
}

RCT_EXPORT_METHOD(send:(double)idD text:(NSString *)text) {
  const int sid = (int)idD;
  SRWebSocket *ws;
  @synchronized(self) { ws = _sockets[@(sid)]; }
  if (ws == nil) { [self emit:sid type:@"failed" extra:@{ @"message" : @"client is null" }]; return; }
  NSError *err = nil;
  if (![ws sendString:text error:&err] && err) [self emit:sid type:@"failed" extra:@{ @"message" : err.localizedDescription ?: @"" }];
}

RCT_EXPORT_METHOD(close:(double)idD code:(double)code reason:(NSString *)reason) {
  const int sid = (int)idD;
  SRWebSocket *ws;
  @synchronized(self) { ws = _sockets[@(sid)]; [_sockets removeObjectForKey:@(sid)]; }
  // ★ Still the delegate: the close handshake's didClose reaches JS as "closed" (OkHttp's onClosed on Android).
  [ws closeWithCode:(NSInteger)code reason:reason];
}

/// JS is done with this socket (after its close and the last drain): free the native sink.
RCT_EXPORT_METHOD(destroy:(double)idD) {
  const int sid = (int)idD;
  SRWebSocket *ws;
  @synchronized(self) { ws = _sockets[@(sid)]; [_sockets removeObjectForKey:@(sid)]; }
  if (ws) { ws.delegate = nil; [ws close]; }
  dispatch_async(_queue, ^{ vibeSpecSinkDestroy(sid); });   // ★ after any message already queued for this sink
}

- (void)invalidate {
  NSArray<SRWebSocket *> *all;
  @synchronized(self) { all = _sockets.allValues; [_sockets removeAllObjects]; }
  for (SRWebSocket *ws in all) { ws.delegate = nil; [ws close]; }
  [super invalidate];
}

#pragma mark - SRWebSocketDelegate (on _queue)

- (void)webSocketDidOpen:(SRWebSocket *)ws {
  const NSInteger sid = [self idOf:ws];
  if (sid == NSNotFound) return;
  [self emit:sid type:@"open" extra:@{ @"protocol" : ws.protocol ?: @"" }];
}

- (void)webSocket:(SRWebSocket *)ws didReceiveMessageWithString:(NSString *)string {
  const NSInteger sid = [self idOf:ws];
  if (sid == NSNotFound || string == nil) return;
  NSData *u8 = [string dataUsingEncoding:NSUTF8StringEncoding];   // ★ real UTF-8 bytes (emoji in a chat line intact)
  if (vibeSpecSinkText((int)sid, (const char *)u8.bytes, u8.length)) [self emit:sid type:@"pending" extra:nil];
}

- (void)webSocket:(SRWebSocket *)ws didReceiveMessageWithData:(NSData *)data {
  const NSInteger sid = [self idOf:ws];
  if (sid == NSNotFound || data == nil) return;
  if (vibeSpecSinkBinary((int)sid, (const uint8_t *)data.bytes, data.length)) [self emit:sid type:@"pending" extra:nil];
}

- (void)webSocket:(SRWebSocket *)ws didFailWithError:(NSError *)error {
  const NSInteger sid = [self idOf:ws];
  if (sid == NSNotFound) return;
  @synchronized(self) { [_sockets removeObjectForKey:@(sid)]; }
  [self emit:sid type:@"failed" extra:@{ @"message" : error.localizedDescription ?: @"" }];
}

- (void)webSocket:(SRWebSocket *)ws didCloseWithCode:(NSInteger)code reason:(NSString *)reason wasClean:(BOOL)wasClean {
  const NSInteger sid = [self idOf:ws];   // ★ also for a socket JS closed: "closed" for the close it asked for
  if (sid == NSNotFound) return;
  @synchronized(self) { [_sockets removeObjectForKey:@(sid)]; }
  [self emit:sid type:@"closed" extra:@{ @"code" : @(code), @"reason" : reason ?: @"" }];
}

@end
