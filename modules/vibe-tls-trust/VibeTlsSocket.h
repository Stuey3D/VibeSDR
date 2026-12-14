// ★★★ 12-13 ONE RULE FOR EVERY SOCKET THIS APP OPENS: a host:port with a pin gets the pinned SocketRocket socket; any
//     other → nil (the caller builds its own, as React Native does). Used by RN's provider seam (VibeTlsTrust.mm) AND
//     by the native spectrum socket (modules/vibe-spectrum/VibeSpecSocket.mm), so the two can never disagree.
#import <Foundation/Foundation.h>
@class SRWebSocket;
#ifdef __cplusplus
extern "C" {
#endif
SRWebSocket *_Nullable VibeTlsMakeWebSocket(NSURLRequest *_Nonnull request);
#ifdef __cplusplus
}
#endif
