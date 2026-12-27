/* vibe_rade_tx2.c — the RADE V2 TRANSMITTER, for VibeSDR's tests and nothing else (see vibe_rade.h). In librade_vibe_tx.a
 * beside V1's; the streamed callsign bits come from the receiver's archive (vrade_text2_tx_symbols), where FreeDV's V2
 * reliable text lives once. V12, 2026-12-25.
 *
 * Copyright (c) 2026 VibeSDR. Licensed as VibeServer (GPL-3.0); the upstream code it calls keeps its own BSD licence.
 */
#include "vibe_rade.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "rade_tx_v2.h"
#include "rade_v2_ofdm.h"
#include "lpcnet.h"

#define V2_SYMS 4096   /* the callsign's looping bitstream, precomputed: longer than any one cycle */

struct vrade_tx2 {
    rade_tx_v2_state tx;
    LPCNetEncState* net;
    float feat[RADE_V2_FRAMES_PER_STEP * RADE_V2_NB_TOTAL_FEATURES];
    int nfeat;
    short frame[LPCNET_FRAME_SIZE];
    int nframe;
    float sym[V2_SYMS];
    int nsym, isym;
    RADE_COMP iq[RADE_V2_NEOO];
};

vrade_tx2* vrade_tx2_open(void) {
    struct vrade_tx2* t = (struct vrade_tx2*)calloc(1, sizeof(struct vrade_tx2));
    if (!t) return NULL;
    /* the transmit band-pass filter ON — rade_open()'s V2 default, what FreeDV 3 sends */
    if (rade_tx_v2_init(&t->tx, 1) != 0) { free(t); return NULL; }
    t->net = lpcnet_encoder_create();
    if (!t->net) { vrade_tx2_close(t); return NULL; }
    return t;
}

void vrade_tx2_close(vrade_tx2* t) {
    if (!t) return;
    if (t->net) lpcnet_encoder_destroy(t->net);
    free(t);
}

int vrade_tx2_frame_samples(void) { return RADE_V2_NMF; }
int vrade_tx2_eoo_samples(void) { return RADE_V2_NEOO; }

void vrade_tx2_callsign(vrade_tx2* t, const char* callsign) {
    if (!callsign || !*callsign) { t->nsym = 0; t->isym = 0; return; }
    t->nsym = vrade_text2_tx_symbols(callsign, t->sym, V2_SYMS);
    t->isym = 0;
}

int vrade_tx2_speech(vrade_tx2* t, const float* sp, int n, float* out, float* im) {
    int w = 0;
    for (int i = 0; i < n; i++) {
        float v = sp[i] * 32768.f;
        v = v > 32767.f ? 32767.f : v < -32767.f ? -32767.f : v;
        t->frame[t->nframe++] = (short)lrintf(v);
        if (t->nframe < LPCNET_FRAME_SIZE) continue;
        t->nframe = 0;
        lpcnet_compute_single_frame_features(t->net, t->frame, &t->feat[t->nfeat * RADE_V2_NB_TOTAL_FEATURES], 0);
        if (++t->nfeat < RADE_V2_FRAMES_PER_STEP) continue;
        t->nfeat = 0;
        rade_tx_v2_set_data_symbol(&t->tx, t->nsym > 0 ? t->sym[t->isym++ % t->nsym] : 1.f);
        const int no = rade_tx_v2_process(&t->tx, t->iq, t->feat);
        for (int k = 0; k < no; k++, w++) { out[w] = t->iq[k].real; if (im) im[w] = t->iq[k].imag; }
    }
    return w;
}

int vrade_tx2_eoo(vrade_tx2* t, float* out, float* im) {
    const int no = rade_tx_v2_eoo(&t->tx, t->iq);
    for (int k = 0; k < no; k++) { out[k] = t->iq[k].real; if (im) im[k] = t->iq[k].imag; }
    return no;
}
