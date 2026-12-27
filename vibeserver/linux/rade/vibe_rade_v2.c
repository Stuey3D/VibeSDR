/* vibe_rade_v2.c — VibeSDR's wrapper round FreeDV's RADE V2 receiver (rade_c 2.0), FARGAN (Opus) and FreeDV's V2
 * reliable text (freedv-backend 2.0). See vibe_rade.h. Built only by vibeserver/linux/build-rade.sh, together with the
 * pinned upstream sources it names. V12, 2026-12-25 (GitHub #95: "FreeDV 3.0 is now out with RADE V2 implemented").
 *
 * ★★ TWO COPIES OF FreeDV's RELIABLE TEXT, ON PURPOSE. freedv-backend 2.0 rewrote rade_text for V2 (a streamed BPSK bit
 *    per frame, combining repeated copies, 32 characters) and dropped V1's end-of-over decoder. V1 stations are still on
 *    the air, so V1 keeps the 1.x copy (vibe_rade.c) and V2 gets the 2.0 copy, its API renamed vrade_t2_* at compile time
 *    and the whole of it linked first into ONE object whose only globals are those names (build-rade.sh "text2"): its C++
 *    internals can never meet the 1.x copy's.
 *
 * Copyright (c) 2026 VibeSDR. Licensed as VibeServer (GPL-3.0); the upstream code it calls keeps its own BSD licence.
 */
#include "vibe_rade.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "rade_rx_v2.h"
#include "rade_dec_v2.h"
#include "rade_sync.h"
#include "fargan.h"
#include "lpcnet.h"

/* freedv-backend 2.0's rade_text.h, as build-rade.sh renames it (-Drade_text_create=vrade_t2_create, …) */
typedef void* vrade_t2_t;
typedef void (*vrade_t2_cb)(vrade_t2_t rt, const char* txt, int len, void* state);
vrade_t2_t vrade_t2_create(void);
void vrade_t2_destroy(vrade_t2_t p);
void vrade_t2_generate_tx_string(vrade_t2_t p, const char* str, int len);
float vrade_t2_tx_next_symbol(vrade_t2_t p);
void vrade_t2_set_rx_callback(vrade_t2_t p, vrade_t2_cb fn, void* state);
void vrade_t2_rx_symbol(vrade_t2_t p, float sym);
void vrade_t2_enable_stats_output(vrade_t2_t p, int enable);
void vrade_t2_rx_reset(vrade_t2_t p);

#define V2_PCM_MAX (RADE_V2_FRAMES_PER_STEP * LPCNET_FRAME_SIZE)   /* 640: one modem frame's four 10 ms frames */
#define V2_CALL_MAX 32

struct vrade_rx2 {
    rade_rx_v2_state rx;
    FARGANState fargan;
    int fargan_ready, cont_frames;
    float cont[5 * NB_TOTAL_FEATURES];
    float feat[RADE_V2_FEATURES_OUT];
    RADE_COMP iq[RADE_V2_SYM_LEN + RADE_V2_SYM_LEN];
    vrade_t2_t text;
    int wasSync;
    char call[V2_CALL_MAX + 1];
    int call_new;
};

static void on_text2(vrade_t2_t rt, const char* txt, int len, void* state) {
    (void)rt;
    struct vrade_rx2* r = (struct vrade_rx2*)state;
    if (len < 0) len = 0;
    if (len > V2_CALL_MAX) len = V2_CALL_MAX;
    memcpy(r->call, txt, (size_t)len);
    r->call[len] = 0;
    r->call_new = 1;
}

static int rx2_init(struct vrade_rx2* r) {
    /* the receive band-pass filter on, as rade_open() sets V2 up; its input AGC is on by default */
    if (rade_rx_v2_init(&r->rx, 1) != 0) return -1;
    r->rx.verbose = 0;
    /* ★ the DNN path: rade_c 2.0 asks opus_select_arch() itself, which cannot see the tests' VIBE_RADE_ARCH — every
     *   network (decoder, frame sync, FARGAN) on the one path vibe_rade_arch.c names, as V1's */
    r->rx.arch = vrade_rx_arch();
    fargan_init(&r->fargan);
    r->fargan.arch = vrade_rx_arch();
    r->fargan_ready = 0;
    r->cont_frames = 0;
    r->wasSync = 0;
    return 0;
}

vrade_rx2* vrade_rx2_open(void) {
    struct vrade_rx2* r = (struct vrade_rx2*)calloc(1, sizeof(struct vrade_rx2));
    if (!r) return NULL;
    if (rx2_init(r) != 0) { free(r); return NULL; }
    r->text = vrade_t2_create();
    if (r->text) {
        vrade_t2_enable_stats_output(r->text, 0);
        vrade_t2_set_rx_callback(r->text, on_text2, r);
    }
    return r;
}

void vrade_rx2_close(vrade_rx2* r) {
    if (!r) return;
    if (r->text) vrade_t2_destroy(r->text);
    free(r);
}

void vrade_rx2_reset(vrade_rx2* r) {
    if (!r) return;
    rx2_init(r);
    if (r->text) vrade_t2_rx_reset(r->text);
    r->call[0] = 0;
    r->call_new = 0;
}

int vrade_rx2_nin(const vrade_rx2* r) { return rade_rx_v2_nin(&r->rx); }
int vrade_rx2_nin_max(void) { return rade_rx_v2_nin_max(); }
int vrade_rx2_pcm_max(void) { return V2_PCM_MAX; }
int vrade_rx2_sync(const vrade_rx2* r) { return r->rx.state == RADE_RX_V2_SYNC; }
float vrade_rx2_snr_db(const vrade_rx2* r) { return r->rx.snr_est_dB; }
float vrade_rx2_freq_offset(const vrade_rx2* r) { return r->rx.freq_offset; }
int vrade_rx2_mistune(const vrade_rx2* r) { return rade_rx_v2_mistune(&r->rx); }
const char* vrade_rx2_callsign(const vrade_rx2* r) { return r->call; }

/* FARGAN exactly as V1's (vibe_rade.c synth): the first five feature frames prime it, then 10 ms of speech each. */
static int synth2(struct vrade_rx2* r, const float* feat, float* pcm) {
    if (!r->fargan_ready) {
        memcpy(&r->cont[r->cont_frames * NB_TOTAL_FEATURES], feat, sizeof(float) * NB_TOTAL_FEATURES);
        if (++r->cont_frames >= 5) {
            float packed[5 * NB_FEATURES];
            float zeros[FARGAN_CONT_SAMPLES];
            for (int i = 0; i < 5; i++)
                memcpy(&packed[i * NB_FEATURES], &r->cont[i * NB_TOTAL_FEATURES], sizeof(float) * NB_FEATURES);
            memset(zeros, 0, sizeof(zeros));
            fargan_cont(&r->fargan, zeros, packed);
            r->fargan_ready = 1;
        }
        return 0;
    }
    fargan_synthesize(&r->fargan, pcm, feat);
    for (int i = 0; i < LPCNET_FRAME_SIZE; i++) {
        float v = pcm[i];
        pcm[i] = v > 1.f ? 1.f : v < -1.f ? -1.f : v;
    }
    return LPCNET_FRAME_SIZE;
}

int vrade_rx2_process(vrade_rx2* r, const float* in, float* pcm, int* info) {
    const int nin = rade_rx_v2_nin(&r->rx);
    int flags = 0, npcm = 0;
    /* ★ real input, imaginary part zero — what rade_rx_wav --v2 does with a radio's audio: the negative-frequency mirror
     *   falls outside the band-pass filter (carriers centred on 1500 Hz). Its AGC takes the level. */
    for (int i = 0; i < nin; i++) { r->iq[i].real = in[i]; r->iq[i].imag = 0.f; }
    const int ret = rade_rx_v2_process(&r->rx, r->feat, r->iq);
    const int sync = r->rx.state == RADE_RX_V2_SYNC;
    /* ★ the text decoder's place in the transmitter's cycle goes with the sync (freedv-backend RADEReceiveStep) */
    if (r->wasSync && !sync && r->text) vrade_t2_rx_reset(r->text);
    r->wasSync = sync;
    if (ret & 0x1) {
        flags |= VRADE_INFO_FRAME;
        if (r->text) {
            r->call_new = 0;
            vrade_t2_rx_symbol(r->text, rade_rx_v2_get_data_symbol(&r->rx));
            if (r->call_new) flags |= VRADE_INFO_CALL;
        }
        if (!(ret & 0x2))
            for (int f = 0; f < RADE_V2_FRAMES_PER_STEP; f++)
                npcm += synth2(r, &r->feat[f * RADE_V2_NB_TOTAL_FEATURES], pcm + npcm);
    }
    if (ret & 0x2) flags |= VRADE_INFO_EOO;
    if (info) *info = flags;
    return npcm;
}

int vrade_text2_tx_symbols(const char* callsign, float* symbols, int n) {
    vrade_t2_t t = vrade_t2_create();
    if (!t) return 0;
    vrade_t2_enable_stats_output(t, 0);
    const char* cs = callsign ? callsign : "";
    vrade_t2_generate_tx_string(t, cs, (int)strlen(cs));
    for (int i = 0; i < n; i++) symbols[i] = vrade_t2_tx_next_symbol(t);
    vrade_t2_destroy(t);
    return n;
}

long vrade_bench_decode2(int frames) {
    struct vrade_rx2* r = vrade_rx2_open();
    if (!r) return -1;
    float z[RADE_V2_LATENT_DIM];
    float dec[RADE_V2_FRAMES_PER_STEP * RADE_V2_NUM_FEATURES];
    float feat[NB_TOTAL_FEATURES];
    float pcm[LPCNET_FRAME_SIZE];
    unsigned s = 12345u;
    long made = 0;
    for (int m = 0; m < frames; m++) {
        for (int i = 0; i < RADE_V2_LATENT_DIM; i++) { s = s * 1103515245u + 12345u; z[i] = ((float)((s >> 9) & 0xffff) / 32768.f - 1.f) * 0.7f; }
        /* ★ in sync, every 20 ms symbol runs the frame-sync network, and every 40 ms frame the decoder (rade_rx_v2.c
         *   update_frame_sync_decode) — so the sync net twice per frame */
        const float m1 = rade_frame_sync(&r->rx.sync_model, z, vrade_rx_arch());
        const float m2 = rade_frame_sync(&r->rx.sync_model, z, vrade_rx_arch());
        made += (m1 != m1) + (m2 != m2);
        rade_core_decoder_v2(&r->rx.dec_state, &r->rx.dec_model, dec, z, vrade_rx_arch());
        for (int k = 0; k < RADE_V2_FRAMES_PER_STEP; k++) {
            memset(feat, 0, sizeof(feat));
            for (int j = 0; j < RADE_V2_NUM_USED_FEATURES; j++) feat[j] = dec[k * RADE_V2_NUM_FEATURES + j];
            made += synth2(r, feat, pcm);
            made += pcm[0] != pcm[0];
        }
    }
    vrade_rx2_close(r);
    return made;
}
