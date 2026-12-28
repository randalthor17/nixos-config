/*
 * fmpw: PipeWire client around fmhost. Captures a 4-channel source (default: the internal mic array, raw),
 * runs Fortemedia's FMAPO capture APO on it in 10 ms blocks at 16 kHz, and publishes the mono result
 * as an Audio/Source.
 *
 * Echo: before FMAPO, a linear multi-channel echo canceller (speexdsp, no residual-echo suppressor) subtracts the
 * estimated speaker echo from each of the 4 mics, with the speakers' monitor (post-Dolby) as the reference. Being
 * linear it leaves the talker's voice and the inter-mic phase intact for FMAPO's beamformer; FMAPO's noise
 * suppression then works on what's left. Measured here: about 10 dB of echo removed with the speakers loud (they
 * distort, which no linear filter can model; the echo arrives ~47 ms after the reference).
 * After FMAPO, a mild residual-echo suppressor on the mono output (a second, mono linear filter for the residual
 * estimate, then speexdsp's echo suppression only: no denoise, AGC or dereverb) turns down what FMAPO's noise
 * suppressor would otherwise leave as warbling "musical noise", at most -12 dB (-6 dB while the talker speaks). Both streams share a link group and the capture side is passive, as with PipeWire's own
 * filter-chain/loopback modules: the mic only runs while something records from the output.
 *
 * Environment: FMHOST_ROOT  folder with windows/system32/fmapo64.dll and the Lenovo data files (read into RAM)
 *              FMPW_SOURCE  node.name of the 4-channel capture source (default: the internal DMIC array)
 *              FMPW_NAME / FMPW_DESC  node.name / node.description of the output (default x1_mic / X1 Microphone)
 *              FMPW_PRIORITY  priority.session of the output (default 2500)
 *              FMPW_AEC=0   no echo cancellation
 *              FMPW_REF     node.name of the sink whose monitor is the echo reference (default: the internal speakers)
 *              FMPW_REF_DELAY_MS / FMPW_AEC_TAPS  reference delay and echo filter length (default 44 ms / 512)
 *              FMPW_RES=0   no residual-echo suppression after FMAPO
 *              FMPW_RES_SUPPRESS / FMPW_RES_SUPPRESS_ACTIVE  its maximum attenuation in dB while only the speakers
 *                           play / while the talker is also active (default -12 / -6; speexdsp's own are -40 / -15)
 *              FMMODE       APO processing mode GUID (default COMMUNICATIONS)
 *              FMLOG=1      verbose host log
 */
#define FMHOST_NO_MAIN
#include "fmhost.c"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <signal.h>
#include <speex/speex_echo.h>
#include <speex/speex_preprocess.h>

#define RATE 16000
#define ICH 4
#define BLOCK (RATE / 100)
#define FIFO (RATE * 2)

static struct pw_main_loop *g_loop;
static struct pw_stream *g_cap, *g_play, *g_refst;
static SpeexEchoState *g_aec, *g_aec2;
static SpeexPreprocessState *g_pp;
static spx_int16_t g_r16[BLOCK]; /* this block's (delayed) reference, shared by both echo stages */
static float g_ref[FIFO]; static size_t g_reflen, g_refdelay;
static float g_in[FIFO * ICH]; static size_t g_inlen;
static float g_out[FIFO]; static size_t g_outlen;
static __thread int t_teb;
static long g_blocks, g_underruns;

static void on_cap_process(void *d) {
    (void)d;
    if (!t_teb) { setup_teb(); t_teb = 1; }
    struct pw_buffer *b = pw_stream_dequeue_buffer(g_cap);
    if (!b) return;
    struct spa_data *sd = &b->buffer->datas[0];
    if (sd->data && sd->chunk->size) {
        size_t n = sd->chunk->size / (sizeof(float) * ICH);
        const float *src = (const float *)((uint8_t *)sd->data + sd->chunk->offset);
        if (g_inlen + n > FIFO) n = FIFO - g_inlen;
        memcpy(g_in + g_inlen * ICH, src, n * ICH * sizeof(float)); g_inlen += n;
        while (g_inlen >= BLOCK) {
            if (g_aec) {
                /* keep the reference queue near its target delay: resync if it ran far ahead, pad if short */
                if (g_reflen > g_refdelay + 8 * BLOCK) { size_t drop = g_reflen - g_refdelay - BLOCK; memmove(g_ref, g_ref + drop, (g_reflen - drop) * sizeof(float)); g_reflen -= drop; }
                float r[BLOCK] = { 0 };
                size_t take = g_reflen < BLOCK ? g_reflen : BLOCK;
                memcpy(r, g_ref, take * sizeof(float)); memmove(g_ref, g_ref + take, (g_reflen - take) * sizeof(float)); g_reflen -= take;
                spx_int16_t m16[BLOCK * ICH], r16[BLOCK], o16[BLOCK * ICH];
                for (int i = 0; i < BLOCK * ICH; i++) { float v = g_in[i] * 32767.f; m16[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (spx_int16_t)v; }
                for (int i = 0; i < BLOCK; i++) { float v = r[i] * 32767.f; r16[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (spx_int16_t)v; }
                memcpy(g_r16, r16, sizeof g_r16);
                speex_echo_cancellation(g_aec, m16, r16, o16);
                for (int i = 0; i < BLOCK * ICH; i++) g_ibuf[i] = o16[i] / 32768.f;
            } else memcpy(g_ibuf, g_in, BLOCK * ICH * sizeof(float));
            fm_block(); g_blocks++;
            memmove(g_in, g_in + BLOCK * ICH, (g_inlen - BLOCK) * ICH * sizeof(float)); g_inlen -= BLOCK;
            if (g_outlen + BLOCK <= FIFO) {
                if (g_pp) {
                    spx_int16_t f16[BLOCK], e16[BLOCK];
                    for (int i = 0; i < BLOCK; i++) { float v = g_obuf[i * g_och] * 32767.f; f16[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (spx_int16_t)v; }
                    speex_echo_cancellation(g_aec2, f16, g_r16, e16);
                    speex_preprocess_run(g_pp, e16);
                    for (int i = 0; i < BLOCK; i++) g_out[g_outlen + i] = e16[i] / 32768.f;
                } else
                    for (int i = 0; i < BLOCK; i++) g_out[g_outlen + i] = g_obuf[i * g_och]; /* channel 0; all are equal */
                g_outlen += BLOCK;
            }
        }
    }
    pw_stream_queue_buffer(g_cap, b);
}

static void on_play_process(void *d) {
    (void)d;
    if (!t_teb) { setup_teb(); t_teb = 1; }
    struct pw_buffer *b = pw_stream_dequeue_buffer(g_play);
    if (!b) return;
    struct spa_data *sd = &b->buffer->datas[0];
    if (!sd->data) { pw_stream_queue_buffer(g_play, b); return; }
    size_t want = b->requested ? b->requested : sd->maxsize / sizeof(float);
    if (want * sizeof(float) > sd->maxsize) want = sd->maxsize / sizeof(float);
    float *dst = sd->data;
    size_t n = want < g_outlen ? want : g_outlen;
    memcpy(dst, g_out, n * sizeof(float));
    if (n < want) { memset(dst + n, 0, (want - n) * sizeof(float)); if (g_blocks) g_underruns++; }
    memmove(g_out, g_out + n, (g_outlen - n) * sizeof(float)); g_outlen -= n;
    sd->chunk->offset = 0; sd->chunk->stride = sizeof(float); sd->chunk->size = want * sizeof(float);
    pw_stream_queue_buffer(g_play, b);
}

static void on_ref_process(void *d) {
    (void)d;
    struct pw_buffer *b = pw_stream_dequeue_buffer(g_refst);
    if (!b) return;
    struct spa_data *sd = &b->buffer->datas[0];
    if (sd->data && sd->chunk->size) {
        size_t n = sd->chunk->size / sizeof(float);
        if (g_reflen + n > FIFO) n = FIFO - g_reflen;
        memcpy(g_ref + g_reflen, (uint8_t *)sd->data + sd->chunk->offset, n * sizeof(float)); g_reflen += n;
    }
    pw_stream_queue_buffer(g_refst, b);
}
static const struct pw_stream_events ref_events = { PW_VERSION_STREAM_EVENTS, .process = on_ref_process };
static const struct pw_stream_events cap_events = { PW_VERSION_STREAM_EVENTS, .process = on_cap_process };
static const struct pw_stream_events play_events = { PW_VERSION_STREAM_EVENTS, .process = on_play_process };

static void on_signal(void *d, int sig) { (void)sig; pw_main_loop_quit(d); }

static const struct spa_pod *audio_format(struct spa_pod_builder *pb, int ch, const uint32_t *pos) {
    struct spa_audio_info_raw info = { .format = SPA_AUDIO_FORMAT_F32, .rate = RATE, .channels = ch };
    for (int i = 0; i < ch; i++) info.position[i] = pos[i];
    return spa_format_audio_raw_build(pb, SPA_PARAM_EnumFormat, &info);
}

int main(int argc, char **argv) {
    g_log = getenv("FMLOG") && atoi(getenv("FMLOG"));
    if (getenv("FMHOST_ROOT")) g_root = getenv("FMHOST_ROOT");
    if (!getenv("FMMODE")) setenv("FMMODE", "{98951333-b9cd-48b1-a0a3-ff40682d73f7}", 1); /* COMMUNICATIONS */
    if (fm_setup(RATE, ICH)) { ERR("FMAPO set-up failed"); return 1; }
    ERR("FMAPO ready: %d ch in, %d ch out, %d-frame blocks at %d Hz", g_ich, g_och, g_frames, RATE);

    pw_init(&argc, &argv);
    g_loop = pw_main_loop_new(NULL);
    pw_loop_add_signal(pw_main_loop_get_loop(g_loop), SIGINT, on_signal, g_loop);
    pw_loop_add_signal(pw_main_loop_get_loop(g_loop), SIGTERM, on_signal, g_loop);

    const char *src = getenv("FMPW_SOURCE") ? getenv("FMPW_SOURCE") : "alsa_input.pci-0000_00_1f.3-platform-skl_hda_dsp_generic.HiFi__Mic1__source";
    const char *name = getenv("FMPW_NAME") ? getenv("FMPW_NAME") : "x1_mic";
    const char *desc = getenv("FMPW_DESC") ? getenv("FMPW_DESC") : "X1 Microphone";
    const char *prio = getenv("FMPW_PRIORITY") ? getenv("FMPW_PRIORITY") : "2500";

    g_cap = pw_stream_new_simple(pw_main_loop_get_loop(g_loop), "x1-fortemedia-in",
        pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Communication",
                          PW_KEY_NODE_NAME, "x1_mic_fm_in", PW_KEY_NODE_DESCRIPTION, "X1 mic Fortemedia input",
                          PW_KEY_TARGET_OBJECT, src, PW_KEY_STREAM_DONT_REMIX, "true", PW_KEY_NODE_PASSIVE, "true",
                          PW_KEY_NODE_LINK_GROUP, "x1-fortemedia", NULL),
        &cap_events, NULL);
    g_play = pw_stream_new_simple(pw_main_loop_get_loop(g_loop), "x1-fortemedia-out",
        pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CLASS, "Audio/Source",
                          PW_KEY_NODE_NAME, name, PW_KEY_NODE_DESCRIPTION, desc, "priority.session", prio,
                          PW_KEY_NODE_LINK_GROUP, "x1-fortemedia", NULL),
        &play_events, NULL);

    uint8_t buf1[1024], buf2[1024];
    struct spa_pod_builder b1 = SPA_POD_BUILDER_INIT(buf1, sizeof buf1), b2 = SPA_POD_BUILDER_INIT(buf2, sizeof buf2);
    const uint32_t pos4[] = { SPA_AUDIO_CHANNEL_FL, SPA_AUDIO_CHANNEL_FR, SPA_AUDIO_CHANNEL_RL, SPA_AUDIO_CHANNEL_RR };
    const uint32_t pos1[] = { SPA_AUDIO_CHANNEL_MONO };
    const struct spa_pod *p1[1] = { audio_format(&b1, ICH, pos4) }, *p2[1] = { audio_format(&b2, 1, pos1) };
    pw_stream_connect(g_cap, PW_DIRECTION_INPUT, PW_ID_ANY,
                      PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS, p1, 1);
    pw_stream_connect(g_play, PW_DIRECTION_OUTPUT, PW_ID_ANY,
                      PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS, p2, 1);

    if (!getenv("FMPW_AEC") || atoi(getenv("FMPW_AEC"))) {
        const char *ref = getenv("FMPW_REF") ? getenv("FMPW_REF") : "alsa_output.pci-0000_00_1f.3-platform-skl_hda_dsp_generic.HiFi__Speaker__sink";
        int taps = getenv("FMPW_AEC_TAPS") ? atoi(getenv("FMPW_AEC_TAPS")) : 512;
        int delay_ms = getenv("FMPW_REF_DELAY_MS") ? atoi(getenv("FMPW_REF_DELAY_MS")) : 44;
        g_aec = speex_echo_state_init_mc(BLOCK, taps, ICH, 1);
        int r = RATE; speex_echo_ctl(g_aec, SPEEX_ECHO_SET_SAMPLING_RATE, &r);
        g_refdelay = (size_t)RATE * delay_ms / 1000; g_reflen = g_refdelay; /* start with the delay as silence */
        /* The reference must be the speakers' real output (after the Dolby smart filter). WirePlumber reroutes
         * streams aimed at the speaker sink into that filter, except members of its link group. */
        g_refst = pw_stream_new_simple(pw_main_loop_get_loop(g_loop), "x1-fortemedia-ref",
            pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY, "Capture",
                              PW_KEY_NODE_NAME, "x1_mic_fm_ref", PW_KEY_NODE_DESCRIPTION, "X1 mic echo reference",
                              PW_KEY_TARGET_OBJECT, ref, PW_KEY_STREAM_CAPTURE_SINK, "true", PW_KEY_NODE_PASSIVE, "true",
                              PW_KEY_NODE_LINK_GROUP, getenv("FMPW_REF_LINK_GROUP") ? getenv("FMPW_REF_LINK_GROUP") : "Dolby_Dynamic_Balanced_smart_filter",
                              NULL),
            &ref_events, NULL);
        uint8_t buf3[1024]; struct spa_pod_builder b3 = SPA_POD_BUILDER_INIT(buf3, sizeof buf3);
        const struct spa_pod *p3[1] = { audio_format(&b3, 1, pos1) };
        pw_stream_connect(g_refst, PW_DIRECTION_INPUT, PW_ID_ANY,
                          PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS, p3, 1);
        ERR("echo canceller: linear, %d taps, reference %s delayed %d ms", taps, ref, delay_ms);
        if (!getenv("FMPW_RES") || atoi(getenv("FMPW_RES"))) {
            int sup = getenv("FMPW_RES_SUPPRESS") ? atoi(getenv("FMPW_RES_SUPPRESS")) : -12;
            int act = getenv("FMPW_RES_SUPPRESS_ACTIVE") ? atoi(getenv("FMPW_RES_SUPPRESS_ACTIVE")) : -6;
            g_aec2 = speex_echo_state_init(BLOCK, 1024); /* also spans FMAPO's own latency */
            speex_echo_ctl(g_aec2, SPEEX_ECHO_SET_SAMPLING_RATE, &r);
            g_pp = speex_preprocess_state_init(BLOCK, RATE);
            int off = 0;
            speex_preprocess_ctl(g_pp, SPEEX_PREPROCESS_SET_DENOISE, &off);
            speex_preprocess_ctl(g_pp, SPEEX_PREPROCESS_SET_AGC, &off);
            speex_preprocess_ctl(g_pp, SPEEX_PREPROCESS_SET_DEREVERB, &off);
            speex_preprocess_ctl(g_pp, SPEEX_PREPROCESS_SET_ECHO_STATE, g_aec2);
            speex_preprocess_ctl(g_pp, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS, &sup);
            speex_preprocess_ctl(g_pp, SPEEX_PREPROCESS_SET_ECHO_SUPPRESS_ACTIVE, &act);
            ERR("residual echo suppression after FMAPO: max %d dB, %d dB while talking", sup, act);
        }
    }

    pw_main_loop_run(g_loop);
    ERR("stopping: %ld blocks processed, %ld output underruns", g_blocks, g_underruns);
    pw_stream_destroy(g_cap); pw_stream_destroy(g_play); if (g_refst) pw_stream_destroy(g_refst);
    if (g_aec) speex_echo_state_destroy(g_aec);
    if (g_aec2) speex_echo_state_destroy(g_aec2);
    if (g_pp) speex_preprocess_state_destroy(g_pp);
    pw_main_loop_destroy(g_loop); pw_deinit();
    return 0;
}
